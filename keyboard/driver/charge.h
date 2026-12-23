/* SPDX-License-Identifier: GPL-2.0 */
/* A boot-time candidate, never sufficient to report an active limit. */
static int px13_saved_limit(int first, int second)
{
	int percent;

	if (first < 0 || first > 255 || first != second)
		return -EINVAL;
	percent = first & 0x7f;
	return percent && percent <= 100 ? percent : -EINVAL;
}
