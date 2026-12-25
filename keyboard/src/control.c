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
	if (ready && write_checked(STEPS, csv) && !rename(tmp, PROFILE)) {
		int dir = open(STATE, O_DIRECTORY | O_RDONLY);
		if (dir < 0)
			return 6;
		int result = fsync(dir);
		close(dir);
		return result ? 6 : 0;
	}
	unlink(tmp);
	if (ready && !write_checked(STEPS, old))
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
	if (argc == 4 && !strcmp(argv[1], "save"))
		return save(argv[2], argv[3], old);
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
		       argc == 2 ? "restore" : argc == 4 ? "save" : "trial", result);
	}
#endif
	return result;
}
