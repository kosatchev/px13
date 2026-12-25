/* SPDX-License-Identifier: GPL-2.0 */
/* Compile the same battery hook against a bounded ACPI/WMI fixture. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
typedef unsigned int u32;
typedef void *acpi_handle;
#define ACPI_TYPE_INTEGER 1
#define ACPI_TYPE_BUFFER 3
#define ACPI_ALLOCATE_BUFFER 0
#define ACPI_FAILURE(v) (v)
#define ACPI_FREE(p) ((void)(p))
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define module_param(...)
#define MODULE_PARM_DESC(...)
#define DEFINE_MUTEX(n) int n __attribute__((unused))
static char logbuf[1024];
#define pr_info(...) do { \
	size_t off = strlen(logbuf); \
	int n = snprintf(logbuf + off, sizeof(logbuf) - off, __VA_ARGS__); \
	assert(n > 0 && (size_t)n < sizeof(logbuf) - off); \
} while (0)
#define pr_warn pr_info
#define ASUS_WMI_DEVID_RSOC 0x00120057
union acpi_object {
	int type;
	struct { int type, value; } integer;
	struct { int type, length; unsigned char *pointer; } buffer;
};
struct acpi_object_list { int count; union acpi_object *pointer; };
struct acpi_buffer { int length; void *pointer; };
static struct {
	unsigned char bytes[3], reply[2];
	int reads, writes, last, error, ack;
	int checks;
	bool match, method, missing;
} mock;
static bool px13_lookup_ec(acpi_handle *ec)
{
	*ec = &mock;
	return !mock.missing;
}
static bool px13_controller(acpi_handle *ec)
{
	mock.checks++;
	return mock.match && px13_lookup_ec(ec);
}
static bool acpi_has_method(acpi_handle ec, const char *name)
{
	assert(ec == &mock && !strcmp(name, "REBC"));
	return mock.method;
}
static int acpi_evaluate_object(acpi_handle ec, const char *name,
				struct acpi_object_list *args, struct acpi_buffer *out)
{
	static union acpi_object obj;

	assert(acpi_has_method(ec, name) && args->count == 2);
	assert(args->pointer[0].integer.value == 5 && args->pointer[1].integer.value == 2);
	assert(mock.reads < 3);
	obj.buffer.type = mock.error == 2 ? ACPI_TYPE_INTEGER : ACPI_TYPE_BUFFER;
	obj.buffer.length = mock.error == 3 ? 1 : 2;
	mock.reply[0] = mock.bytes[mock.reads];
	mock.reply[1] = 8;
	obj.buffer.pointer = mock.error == 4 ? NULL : mock.reply;
	mock.reads++;
	out->pointer = &obj;
	return mock.error == 1;
}
static int asus_wmi_set_devstate(int id, int value, u32 *rv)
{
	assert(id == ASUS_WMI_DEVID_RSOC && value > 0 && value <= 100);
	mock.last = value;
	mock.writes++;
	*rv = mock.ack;
	return mock.error == 5 ? -EIO : 0;
}
static void msleep(int ms) { assert(ms == 250); }
static int charge_end_threshold;
#include "battery.h"

static void reset(int raw)
{
	logbuf[0] = 0;
	mock = (typeof(mock)){ .bytes = {raw, raw, raw & 127}, .ack = 1,
			       .match = true, .method = true };
	charge_end_threshold = 0;
	px13_charge = true;
	px13_charge_verified = false;
}

int main(void)
{
	int flags = -1;

	reset(0xcb);
	assert(px13_sample_ec(&flags) == -ENODEV && !mock.reads);
	assert(px13_boot_limit(true) == 75);
	mock.reads = mock.writes = logbuf[0] = 0;
	assert(px13_sample_ec(&flags) == 0xcb && flags == 8);
	assert(px13_sample_ec(&flags) == 0xcb && mock.checks == 1);
	mock.missing = true;
	assert(px13_sample_ec(&flags) == -ENODEV);
	mock.missing = false;
	mock.method = false;
	assert(px13_sample_ec(&flags) == -ENODEV);
	assert(mock.reads == 2 && !mock.writes && !logbuf[0]);
	mock.match = false;
	assert(px13_boot_limit(true) == 100 && mock.checks == 2);
	assert(px13_sample_ec(&flags) == -ENODEV);
	for (int error = 0; error <= 4; error++) {
		reset(0);
		assert(px13_boot_limit(true) == 100);
		mock.reads = mock.writes = 0;
		mock.error = error;
		assert(px13_sample_ec(&flags) == -EIO && !mock.writes);
	}
	reset(0xcb);
	mock.match = false;
	assert(px13_sample_ec(&flags) == -ENODEV && !mock.reads && !mock.writes);
	for (int raw = 0; raw < 256; raw++) {
		reset(raw);
		int target = raw & 127;
		if (!target || target > 100)
			target = 100;
		assert(px13_boot_limit(true) == target);
		assert(mock.writes == 1 && mock.last == target);
		assert(strstr(logbuf, "stage=first") && strstr(logbuf, "stage=second"));
		if (raw == 0xd0) {
			assert(strstr(logbuf, "REBC=d0,08 percent=80 bit7=1"));
			assert(strstr(logbuf, "stage=verify REBC=50,08 percent=80 bit7=0"));
			assert(mock.reads == 3);
		}
	}
	/* Either registration order must leave just the verified BAT0 write. */
	reset(0xd5);
	assert(px13_boot_limit(false) == -ENODATA);
	assert(!mock.writes && !mock.reads && !px13_charge_verified);
	charge_end_threshold = px13_boot_limit(true);
	assert(charge_end_threshold == 85 && mock.writes == 1 && mock.last == 85);
	assert(px13_boot_limit(false) == 85);
	charge_end_threshold = 77; /* A subsequent sysfs change. */
	assert(px13_boot_limit(false) == 77 && mock.writes == 1 && mock.reads == 3);
	charge_end_threshold = -EIO;
	assert(px13_boot_limit(false) == -EIO && mock.writes == 1);
	px13_charge_verified = false; /* BAT0 removed. */
	assert(px13_boot_limit(false) == -ENODATA && mock.writes == 1);
	for (int i = 0; i < 3; i++) {
		reset(0xd0);
		px13_charge = i != 0;
		mock.method = i != 1;
		mock.match = i != 2;
		assert(px13_boot_limit(true) == 100 && !mock.reads);
		assert(px13_boot_limit(false) == 100 && mock.writes == 2 && !mock.reads);
	}
	for (int error = 1; error <= 4; error++) {
		reset(0xd0);
		mock.error = error;
		assert(px13_boot_limit(true) == 100 && mock.last == 100);
	}
	reset(0xd0);
	mock.bytes[1] = 0xd5;
	assert(px13_boot_limit(true) == 100);
	assert(strstr(logbuf, "reason=invalid-or-inconsistent target=100"));
	reset(0xd5);
	mock.bytes[2] = 0xd5;
	assert(px13_boot_limit(true) == -EIO && mock.writes == 1 && mock.last == 85);
	assert(strstr(logbuf, "unconfirmed target=85"));
	reset(0xd0);
	mock.ack = 0;
	assert(px13_boot_limit(true) == -EIO && mock.writes == 1);
	reset(0xd0);
	mock.error = 5;
	assert(px13_boot_limit(true) == -EIO && mock.writes == 1);
	puts("PASS: BAT0 policy, firmware checks, malformed ACPI, rejected WMI, readback");
}
