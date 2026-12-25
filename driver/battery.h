/* SPDX-License-Identifier: GPL-2.0 */
#include "charge.h"

#ifdef PX13_PACKAGE
static bool px13_charge = true;
#else
static bool px13_charge;
#endif
module_param(px13_charge, bool, 0444);
MODULE_PARM_DESC(px13_charge, "Restore HN7306EA.310 BAT0 limit at registration");
static DEFINE_MUTEX(px13_charge_lock);
/* Only cache the immutable DMI/DSDT check for this BAT0 registration. */
static bool px13_charge_verified;

#ifdef __KERNEL__
#include <linux/sched.h>
#include "power-state.h"

static void px13_log_threshold(struct device *dev, int before, int goal, int ret, int ack)
{
	char comm[TASK_COMM_LEN];

	get_task_comm(comm, current);
	pr_info_ratelimited("PX13: %s stage=sysfs before=%d target=%d ret=%d ack=%d pid=%d comm=%*pE\n",
			    dev_name(dev), before, goal, ret, ack, task_tgid_nr(current),
			    (int)strlen(comm), comm);
}
#endif

/* Read only the fixed two-byte response. Use the existing WMI path for writes. */
static int px13_read_limit(acpi_handle ec, const char *stage, int *flags)
{
	union acpi_object args[] = {
		{ .integer = { ACPI_TYPE_INTEGER, 0x05 } },
		{ .integer = { ACPI_TYPE_INTEGER, 2 } },
	};
	struct acpi_object_list list = { ARRAY_SIZE(args), args };
	struct acpi_buffer result = { ACPI_ALLOCATE_BUFFER, NULL };
	union acpi_object *obj;
	int code = -EIO;

	if (ACPI_FAILURE(acpi_evaluate_object(ec, "REBC", &list, &result))) {
		if (stage)
			pr_warn("PX13: BAT0 stage=%s REBC=acpi-error\n", stage);
		return -EIO;
	}
	obj = result.pointer;
	if (obj && obj->type == ACPI_TYPE_BUFFER && obj->buffer.length == 2 &&
	    obj->buffer.pointer) {
		code = obj->buffer.pointer[0];
		if (flags)
			*flags = obj->buffer.pointer[1];
		if (stage)
			pr_info("PX13: BAT0 stage=%s REBC=%02x,%02x percent=%d bit7=%d\n",
				stage, code, obj->buffer.pointer[1], code & 127, code >> 7);
	} else if (stage) {
		pr_warn("PX13: BAT0 stage=%s REBC=invalid-buffer\n", stage);
	}
	ACPI_FREE(result.pointer);
	return code;
}

/* Diagnostic reads never update the cached limit, issue RSOC or select a fallback. */
static int px13_sample_ec(int *flags)
{
	acpi_handle ec;
	int code;

	if (!px13_charge || !px13_charge_verified || !px13_lookup_ec(&ec) ||
	    !acpi_has_method(ec, "REBC"))
		return -ENODEV;
	code = px13_read_limit(ec, NULL, flags);
	if (code < 0 || !(code & 127) || (code & 127) > 100)
		return -EIO;
	return code;
}

#ifdef __KERNEL__
static ssize_t px13_charge_ec_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	static u64 next_read;
	u64 now;
	int code, flags = 0;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!mutex_trylock(&px13_charge_lock))
		return -EAGAIN;
	now = ktime_get_boottime_ns();
	if (now < next_read || system_state != SYSTEM_RUNNING || px13_suspending()) {
		mutex_unlock(&px13_charge_lock);
		return -EAGAIN;
	}
	next_read = now + 500 * NSEC_PER_MSEC;
	code = px13_sample_ec(&flags);
	mutex_unlock(&px13_charge_lock);
	if (code < 0)
		return code;
	return sysfs_emit(buf, "%02x %02x\n", code, flags);
}
static DEVICE_ATTR(px13_charge_ec, 0400, px13_charge_ec_show, NULL);
#endif

static int px13_boot_limit(bool bat0)
{
	acpi_handle ec;
	int first, limit, ret;
	const char *reason;
	u32 rv = 0;

	/* RSOC and its cache are shared. Registering another battery must
	 * neither reset BAT0 nor consume the firmware's saved value first.
	 * The battery hook serializes registration with sysfs writes.
	 */
	if (!bat0 && px13_charge) {
		if (px13_charge_verified)
			return charge_end_threshold;
		if (px13_controller(&ec) && acpi_has_method(ec, "REBC"))
			return -ENODATA;
	}
	if (bat0)
		px13_charge_verified = false;
	if (!bat0)
		reason = "other-battery";
	else if (!px13_charge)
		reason = "disabled";
	else if (!px13_controller(&ec))
		reason = "firmware-or-controller";
	else if (!acpi_has_method(ec, "REBC"))
		reason = "missing-REBC";
	else
		reason = NULL;
	if (reason)
		goto stock;

	px13_charge_verified = true;
	first = px13_read_limit(ec, "first", NULL);
	msleep(250);
	limit = px13_saved_limit(first, px13_read_limit(ec, "second", NULL));
	if (limit < 0) {
		reason = "invalid-or-inconsistent";
		goto stock;
	}

	pr_info("PX13: BAT0 stage=restore target=%d\n", limit);
	ret = asus_wmi_set_devstate(ASUS_WMI_DEVID_RSOC, limit, &rv);
	if (ret || rv != 1)
		goto failed;
	msleep(250);
	if (px13_read_limit(ec, "verify", NULL) != limit)
		goto failed;
	pr_info("PX13: verified BAT0 threshold %d%%\n", limit);
	return limit;

stock:
	pr_info("PX13: BAT0 stage=stock bat0=%d reason=%s target=100\n", bat0, reason);
	limit = 100;
	ret = asus_wmi_set_devstate(ASUS_WMI_DEVID_RSOC, 100, &rv);
	if (!ret && rv == 1) {
		pr_info("PX13: BAT0 stage=stock wmi=accepted target=100\n");
		return 100;
	}
failed:
	pr_warn("PX13: BAT0 threshold unconfirmed target=%d ret=%d ack=%u\n",
		limit, ret, rv);
	return -EIO;
}
