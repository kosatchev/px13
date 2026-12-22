/* SPDX-License-Identifier: GPL-2.0 */
#include <crypto/sha2.h>
#include <linux/hex.h>
#include <linux/capability.h>

#ifdef PX13_PACKAGE
static bool px13_pwm = true;
#else
static bool px13_pwm;
#endif
module_param(px13_pwm, bool, 0444);
MODULE_PARM_DESC(px13_pwm, "Enable experimental HN7306EA.310 keyboard PWM");

static bool px13_firmware(void)
{
	static const char digest[] =
		"5db5f363a778f62f3aaa9825c13f28f08f3157a71aab04b21dbbe4bf28e4afb8";
	u8 expected[SHA256_DIGEST_SIZE], actual[SHA256_DIGEST_SIZE];
	struct acpi_table_header *table;
	bool match = false;

	if (!dmi_match(DMI_SYS_VENDOR, "ASUS") ||
	    !dmi_match(DMI_PRODUCT_NAME, "ProArt PX13 HN7306EA") ||
	    !dmi_match(DMI_BOARD_NAME, "HN7306EA") ||
	    !dmi_match(DMI_BIOS_VERSION, "HN7306EA.310") ||
	    hex2bin(expected, digest, sizeof(expected)) ||
	    ACPI_FAILURE(acpi_get_table(ACPI_SIG_DSDT, 1, &table)))
		return false;
	if (table->length == 78391) {
		sha256((u8 *)table, table->length, actual);
		match = !memcmp(actual, expected, sizeof(actual));
	}
	acpi_put_table(table);
	return match;
}

/* Only register 0x1f. No caller-supplied AML names, addresses or masks. */
static int px13_ec(struct asus_wmi *asus, bool write, int code)
{
	union acpi_object args[] = {
		{ .integer = { ACPI_TYPE_INTEGER, 0x1f } },
		{ .integer = { ACPI_TYPE_INTEGER, write ? 0xff : 0 } },
		{ .integer = { ACPI_TYPE_INTEGER, code } },
	};
	struct acpi_object_list list = { write ? 3 : 2, args };
	unsigned long long result;

	if (code < 0 || code > 255)
		return -EINVAL;
	if (ACPI_FAILURE(acpi_evaluate_integer(asus->px_ec, write ? "ST9E" : "ST8E",
					       &list, &result)) ||
	    result > (write ? 0 : 255))
		return -EIO;
	return result;
}

#include "transaction.h"

static int px13_set(struct asus_wmi *asus, int code)
{
	guard(mutex)(&asus->px_io);
	scoped_guard(spinlock_irqsave, &asus_ref.lock) {
		asus->kbd_led_notify = false;
		asus->kbd_led_wk = code;
	}
	return px13_apply(asus, code, false);
}

static void px13_key(struct asus_wmi *asus, int direction)
{
	lockdep_assert_held(&asus_ref.lock);
	asus->kbd_led_wk = next_step(&asus->px_steps, asus->kbd_led_wk, direction);
	asus->kbd_led_notify = true;
	queue_work(asus->led_workqueue, &asus->kbd_led_work);
}

static void px13_flush(struct asus_wmi *asus, bool resume)
{
	int target;
	bool notify;

	guard(mutex)(&asus->px_io);
	scoped_guard(spinlock_irqsave, &asus_ref.lock) {
		target = asus->kbd_led_wk;
		notify = asus->kbd_led_notify;
		asus->kbd_led_notify = false;
	}
	if ((resume || notify) && !px13_apply(asus, target, false) && notify)
		led_classdev_notify_brightness_hw_changed(&asus->kbd_led, target);
}

static struct asus_wmi *px13_owner(struct device *dev)
{
	struct led_classdev *led = dev_get_drvdata(dev);

	return container_of(led, struct asus_wmi, kbd_led);
}

static ssize_t px13_steps_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct px13_steps steps;
	unsigned int i;
	int len = 0;

	scoped_guard(spinlock_irqsave, &asus_ref.lock)
		steps = px13_owner(dev)->px_steps;
	for (i = 0; i < steps.count; i++)
		len += sysfs_emit_at(buf, len, "%s%u", i ? "," : "", steps.percent[i]);
	return len + sysfs_emit_at(buf, len, "\n");
}

static ssize_t px13_steps_store(struct device *dev, struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct px13_steps steps;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (parse_steps(buf, count, &steps))
		return -EINVAL;
	scoped_guard(spinlock_irqsave, &asus_ref.lock)
		px13_owner(dev)->px_steps = steps;
	return count;
}
static DEVICE_ATTR_RW(px13_steps);
static struct attribute *px13_attrs[] = { &dev_attr_px13_steps.attr, NULL };
ATTRIBUTE_GROUPS(px13);

static void px13_init(struct asus_wmi *asus, int index)
{
	int code;

	if (!px13_pwm)
		return;
	if (index < 0 || index > 3 || !px13_firmware() ||
	    ACPI_FAILURE(acpi_get_handle(NULL, "\\_SB.PCI0.SBRG.EC0", &asus->px_ec)) ||
	    !acpi_has_method(asus->px_ec, "ST9E"))
		goto skip;
	code = px13_read(asus);
	if (code != index * 85)
		goto skip;
	mutex_init(&asus->px_io);
	asus->px_steps = (struct px13_steps){ { 1, 2, 5, 10, 30 }, 5 };
	asus->px_initial = code;
	asus->px_last = code;
	asus->kbd_led_wk = code;
	asus->kbd_led.max_brightness = 255;
	asus->kbd_led.groups = px13_groups;
	asus->px_enabled = true;
	return;
skip:
	pr_warn("PX13 PWM checks failed, keeping stock brightness levels\n");
}
