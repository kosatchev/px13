/* SPDX-License-Identifier: GPL-2.0 */
#include <crypto/sha2.h>
#include <linux/hex.h>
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

static bool px13_lookup_ec(acpi_handle *handle)
{
	return ACPI_SUCCESS(acpi_get_handle(NULL, "\\_SB.PCI0.SBRG.EC0", handle));
}

static bool px13_controller(acpi_handle *handle)
{
	return px13_firmware() && px13_lookup_ec(handle);
}
