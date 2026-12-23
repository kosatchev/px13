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

/* Read only the fixed two-byte response. Use the existing WMI path for writes. */
static int px13_read_limit(acpi_handle ec)
{
	union acpi_object args[] = {
		{ .integer = { ACPI_TYPE_INTEGER, 0x05 } },
		{ .integer = { ACPI_TYPE_INTEGER, 2 } },
	};
	struct acpi_object_list list = { ARRAY_SIZE(args), args };
	struct acpi_buffer result = { ACPI_ALLOCATE_BUFFER, NULL };
	union acpi_object *obj;
	int code = -EIO;

	if (ACPI_FAILURE(acpi_evaluate_object(ec, "REBC", &list, &result)))
		return -EIO;
	obj = result.pointer;
	if (obj && obj->type == ACPI_TYPE_BUFFER && obj->buffer.length == 2 &&
	    obj->buffer.pointer)
		code = obj->buffer.pointer[0];
	ACPI_FREE(result.pointer);
	return code;
}

static int px13_boot_limit(bool bat0)
{
	acpi_handle ec;
	int first, limit, ret;
	u32 rv = 0;

	if (!bat0 || !px13_charge || !px13_controller(&ec) ||
	    !acpi_has_method(ec, "REBC"))
		goto stock;

	first = px13_read_limit(ec);
	msleep(250);
	limit = px13_saved_limit(first, px13_read_limit(ec));
	if (limit < 0) {
		pr_warn("PX13: invalid BAT0 readings, using stock initialization\n");
		goto stock;
	}

	ret = asus_wmi_set_devstate(ASUS_WMI_DEVID_RSOC, limit, &rv);
	if (ret || rv != 1)
		goto failed;
	msleep(250);
	if (px13_read_limit(ec) != limit)
		goto failed;
	pr_info("PX13: verified BAT0 threshold %d%%\n", limit);
	return limit;

stock:
	ret = asus_wmi_set_devstate(ASUS_WMI_DEVID_RSOC, 100, &rv);
	if (!ret && rv == 1)
		return 100;
failed:
	pr_warn("PX13: BAT0 threshold unconfirmed, manual writes remain available\n");
	return -EIO;
}
