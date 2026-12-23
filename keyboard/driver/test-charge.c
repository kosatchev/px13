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
#define pr_info(...) ((void)0)
#define pr_warn(...) ((void)0)
#define ASUS_WMI_DEVID_RSOC 0x00120057
union acpi_object {
	int type;
	struct { int type, value; } integer;
	struct { int type, length; unsigned char *pointer; } buffer;
};
struct acpi_object_list { int count; union acpi_object *pointer; };
struct acpi_buffer { int length; void *pointer; };
static struct {
	unsigned char bytes[3];
	int reads, writes, last, error, ack;
	bool match, method;
} mock;
static bool px13_controller(acpi_handle *ec)
{
	*ec = &mock;
	return mock.match;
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
	obj.buffer.pointer = mock.error == 4 ? NULL : mock.bytes + mock.reads;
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
#include "battery.h"

static void reset(int raw)
{
	mock = (typeof(mock)){ .bytes = {raw, raw, raw & 127}, .ack = 1,
			       .match = true, .method = true };
	px13_charge = true;
}

int main(void)
{
	for (int raw = 0; raw < 256; raw++) {
		reset(raw);
		int target = raw & 127;
		if (!target || target > 100)
			target = 100;
		assert(px13_boot_limit(true) == target);
		assert(mock.writes == 1 && mock.last == target);
	}
	for (int i = 0; i < 4; i++) {
		reset(0xd0);
		px13_charge = i != 0;
		mock.method = i != 1;
		mock.match = i != 2;
		assert(px13_boot_limit(i != 3) == 100 && !mock.reads);
	}
	for (int error = 1; error <= 4; error++) {
		reset(0xd0);
		mock.error = error;
		assert(px13_boot_limit(true) == 100 && mock.last == 100);
	}
	reset(0xd0);
	mock.bytes[1] = 0xd5;
	assert(px13_boot_limit(true) == 100);
	reset(0xd5);
	mock.bytes[2] = 0xd5;
	assert(px13_boot_limit(true) == -EIO && mock.writes == 1 && mock.last == 85);
	reset(0xd0);
	mock.ack = 0;
	assert(px13_boot_limit(true) == -EIO && mock.writes == 1);
	reset(0xd0);
	mock.error = 5;
	assert(px13_boot_limit(true) == -EIO && mock.writes == 1);
	puts("PASS: BAT0 policy, firmware checks, malformed ACPI, rejected WMI, readback");
}
