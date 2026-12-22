/* SPDX-License-Identifier: GPL-2.0 */
static int px13_read(struct asus_wmi *asus)
{
	return px13_ec(asus, false, 0);
}

/* Caller holds px_io. Never write again after losing confirmation. */
static int px13_apply(struct asus_wmi *asus, int code, bool restoring)
{
	int before;

	if (code < 0 || code > 255)
		return -EINVAL;
	if (asus->px_fault)
		return -EIO;
	before = px13_read(asus);
	if (restoring && before >= 0 && before != asus->px_last)
		return -EBUSY;
	if (before < 0 || (before != code &&
	    (px13_ec(asus, true, code) || px13_read(asus) != code))) {
		asus->px_fault = true;
		pr_err("PX13 EC verification failed, PWM writes disabled\n");
		return -EIO;
	}
	if (before != code)
		asus->px_changed = true;
	asus->px_last = code;
	return 0;
}
