// SPDX-License-Identifier: GPL-2.0
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>
#include "steps.h"
#include "profile-revision.h"

#ifdef MOCK_DEVICE
#define LED "led/"
#define STATE "state/"
#define DELAY 1
#else
#define LED "/sys/class/leds/asus::kbd_backlight/"
#define STATE "/var/lib/px13-keyboard/"
#define DELAY 10
#endif
#define PROFILE STATE "profile"
#define STEPS LED "px13_steps"
#define LEVEL LED "brightness"

static bool read_value(const char *path, char *out, size_t cap)
{
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return false;
	ssize_t n = read(fd, out, cap);
	close(fd);
	if (n <= 0 || (size_t)n == cap || memchr(out, 0, n))
		return false;
	if (out[n-1] == '\n')
		n--;
	out[n] = 0;
	return n > 0;
}

static bool write_checked(const char *path, const char *value)
{
	char actual[320];
	int fd = open(path, O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_TRUNC);
	if (fd < 0)
		return false;
	ssize_t n = write(fd, value, strlen(value));
	return !close(fd) && n == (ssize_t)strlen(value) &&
	       read_value(path, actual, sizeof(actual)) && !strcmp(actual, value);
}

static int number(const char *s)
{
	if (!*s || strlen(s) > 3 || strspn(s, "0123456789") != strlen(s))
		return -1;
	int n = atoi(s);
	return n <= 255 ? n : -1;
}

static int factory_code(int level)
{
	return level == 33 ? 85 : level == 67 ? 170 : level == 100 ? 255 : -1;
}

static bool valid(const char *csv, const char *selected)
{
	struct px13_steps steps;
	int n = number(selected);
	if (parse_steps(csv, strlen(csv), &steps) || strchr(csv, '\n'))
		return false;
	if (!steps.count)
		return factory_code(n) > 0;
	for (unsigned i = 0; i < steps.count; ++i)
		if (steps.percent[i] == n)
			return true;
	return false;
}

/* Compare the complete profile (including the selected level) under flock.
 * A dash means the file did not exist when the editor opened. */
static bool unchanged(const char *expected)
{
	static const char hex[] = "0123456789abcdef";
	unsigned char bytes[PX13_OVERSIZE];
	int fd = open(PROFILE, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return errno == ENOENT && !strcmp(expected, "-");
	struct stat st;
	bool regular = !fstat(fd, &st) && S_ISREG(st.st_mode);
	if (regular && st.st_size >= PX13_OVERSIZE) {
		char stamp[PX13_STAMP_LENGTH];
		bool same = px13_profile_stamp(fd, stamp) && !strcmp(stamp, expected);
		close(fd);
		return same;
	}
	ssize_t n = regular ? read(fd, bytes, sizeof(bytes)) : -1;
	close(fd);
	if (n < 0 || n >= (ssize_t)sizeof(bytes) || n != st.st_size ||
		expected[0] != 'x' || strlen(expected) != 1 + (size_t)n * 2)
		return false;
	for (ssize_t i = 0; i < n; ++i)
		if (expected[1+2*i] != hex[bytes[i] >> 4] || expected[2+2*i] != hex[bytes[i] & 15])
			return false;
	return true;
}

static int save(const char *csv, const char *selected, const char *old)
{
	if (!valid(csv, selected))
		return 2;
	char tmp[] = STATE ".profile.XXXXXX";
	int fd = mkstemp(tmp);
	if (fd < 0)
		return 5;
	bool ready = fchmod(fd, 0644) == 0 &&
		     dprintf(fd, "%s\n%s\n", csv, selected) > 0 && !fsync(fd);
	if (close(fd))
		ready = false;
	bool changing = strcmp(csv, old) != 0;
	if (ready && (!changing || write_checked(STEPS, csv)) && !rename(tmp, PROFILE)) {
		int dir = open(STATE, O_DIRECTORY | O_RDONLY);
		if (dir < 0)
			return 6;
		int result = fsync(dir);
		close(dir);
		return result ? 6 : 0;
	}
	unlink(tmp);
	if (ready && changing && !write_checked(STEPS, old))
		return 6;
	return 5;
}

static int trial(const char *percent, bool factory)
{
	char original[8], code[8], current[8];
	int n = number(percent);
	if (n < 1 || n > 100 || !read_value(LEVEL, original, sizeof(original)) ||
	    number(original) < 0)
		return 2;
	int value = factory ? factory_code(n) : (n * 255 + 50) / 100;
	if (value < 0)
		return 2;
	snprintf(code, sizeof(code), "%d", value);
	// Closing System Settings must not cancel the timed restore.
	signal(SIGHUP, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, SIG_IGN);
	signal(SIGINT, SIG_IGN);
	bool active = write_checked(LEVEL, code);
	if (active) {
		puts("ACTIVE");
		fflush(stdout);
		sleep(DELAY);
	}
	if (!read_value(LEVEL, current, sizeof(current)))
		return 4;
	if (strcmp(current, original) &&
	    (strcmp(current, code) || !write_checked(LEVEL, original)))
		return 4;
	return active ? 0 : 3;
}

static int run(int argc, char **argv)
{
#ifndef MOCK_DEVICE
	if (geteuid() != 0)
		return 2;
#endif
	char max[8], old[320], profile[330];
	struct px13_steps checked;
	int lock = open(STATE, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB))
		return 5;
	if (!read_value(LED "max_brightness", max, sizeof(max)) || strcmp(max, "255") ||
	    !read_value(STEPS, old, sizeof(old)) || parse_steps(old, strlen(old), &checked))
		return 2;
	if (argc == 6 && !strcmp(argv[1], "save")) {
		if (strcmp(argv[4], old) || !unchanged(argv[5]))
			return 7;
		return save(argv[2], argv[3], old);
	}
	if (argc == 3 && !strcmp(argv[1], "trial"))
		return trial(argv[2], false);
	if (argc == 3 && !strcmp(argv[1], "trial-factory"))
		return trial(argv[2], true);
	if (argc == 2 && !strcmp(argv[1], "restore")) {
		if (!read_value(PROFILE, profile, sizeof(profile)))
			return access(PROFILE, F_OK) && errno == ENOENT ? 0 : 5;
		char *p = strchr(profile, '\n');
		if (!p)
			return 2;
		*p++ = 0;
		return valid(profile, p) && write_checked(STEPS, profile) ? 0 : 5;
	}
	return 2;
}

int main(int argc, char **argv)
{
	int result = run(argc, argv);
#ifndef MOCK_DEVICE
	if (result && !geteuid()) {
		openlog("px13-keyboard", LOG_PID, LOG_DAEMON);
		syslog(LOG_ERR, "Keyboard backlight %s failed, code=%d",
		       argc == 2 ? "restore" : argc == 6 ? "save" : "trial", result);
	}
#endif
	return result;
}
