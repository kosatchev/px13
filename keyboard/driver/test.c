// SPDX-License-Identifier: GPL-2.0
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "steps.h"
#include "charge.h"

struct asus_wmi {
	bool px_changed, px_fault;
	int px_last, ec, writes, fail;
};
static int px13_ec(struct asus_wmi *a, bool write, int code)
{
	if (!write)
		return a->fail == 1 ? -EIO : a->ec;
	a->writes++;
	if (a->fail == 2)
		return -EIO;
	if (a->fail != 3)
		a->ec = code;
	return 0;
}
#define pr_err(...) ((void)0)
#include "transaction.h"

int main(void)
{
	struct px13_steps steps = {};
	int codes[] = {0, 3, 5, 13, 26, 77};
	const char *bad[] = {"", "0", "00", "01", "1,", ",1", "1,1", "2,1",
			     "1,101", "1,,2", "1\n\n", "+2", "1 2", "999999999"};
	char all[301];
	size_t n = 0;

	for (int raw = 0; raw <= 255; raw++) {
		int v = raw & 127;
		assert(px13_saved_limit(raw, raw) == (v > 0 && v <= 100 ? v : -EINVAL));
		assert(px13_saved_limit(raw, raw ^ 128) < 0);
	}
	assert(px13_saved_limit(-EIO, -EIO) < 0);
	assert(px13_saved_limit(256, 256) < 0);
	assert(px13_saved_limit(0xd0, 0xd0) == 80);
	assert(px13_saved_limit(0xd5, 0xd5) == 85);
	assert(!parse_steps("factory\n", 8, &steps) && !steps.count);
	assert(parse_steps("factory,1", 9, &steps) == -EINVAL);
	for (int v = 0; v <= 255; v++) {
		int up = v == 255 ? 255 : (v / 85 + 1) * 85;
		assert(next_step(&steps, v, 1) == up);
		assert(next_step(&steps, v, 0) == (v == 255 ? 0 : up));
		assert(next_step(&steps, v, -1) == (v ? (v-1) / 85 * 85 : 0));
	}
	assert(!parse_steps("1,2,5,10,30\n", 12, &steps));
	for (size_t i = 0; i < sizeof(bad)/sizeof(*bad); i++)
		assert(parse_steps(bad[i], strlen(bad[i]), &steps) == -EINVAL);
	assert(parse_steps("1\0x", 3, &steps) == -EINVAL);
	for (int i = 0; i < 6; i++) {
		assert(next_step(&steps, codes[i], 0) == codes[(i+1)%6]);
		assert(next_step(&steps, codes[i], -1) == codes[i ? i-1 : 0]);
		assert(next_step(&steps, codes[i], 1) == codes[i < 5 ? i+1 : 5]);
	}
	assert(next_step(&steps, 255, -1) == 77);
	for (int i = 1; i <= 100; i++)
		n += snprintf(all+n, sizeof(all)-n, "%s%d", i > 1 ? "," : "", i);
	assert(!parse_steps(all, n, &steps) && steps.count == 100);
	for (int i = 0; i <= 255; i++) {
		assert(next_step(&steps, i, 1) >= i);
		assert(next_step(&steps, i, -1) <= i);
	}
	for (int i = 1; i <= 3; i++) {
		struct asus_wmi a = {.fail = i};
		assert(px13_apply(&a, 5, false) == -EIO && a.px_fault);
		a.fail = 0;
		assert(px13_apply(&a, 5, false) == -EIO);
		assert(a.writes == (i != 1));
	}
	struct asus_wmi a = {};
	assert(px13_apply(&a, -1, false) && px13_apply(&a, 256, false));
	assert(!px13_apply(&a, 0, false) && !a.writes);
	assert(!px13_apply(&a, 5, false) && a.ec == 5 && a.px_changed);
	a.ec = 6;
	assert(px13_apply(&a, 0, true) == -EBUSY && a.writes == 1);
	a.ec = 5;
	assert(!px13_apply(&a, 0, true) && a.ec == 0);
	puts("PASS: steps, EC verification, fault latch, conditional restore");
}
