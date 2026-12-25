// SPDX-License-Identifier: GPL-2.0
/* Keep suspend.h's additional type definitions out of the WMI export ABI. */
#include <linux/suspend.h>
#include "power-state.h"

bool px13_suspending(void)
{
	return pm_suspend_in_progress();
}
