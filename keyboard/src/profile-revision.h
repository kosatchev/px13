// SPDX-License-Identifier: GPL-2.0
#pragma once
#include <stdio.h>
#include <sys/stat.h>

// For an oversized invalid profile compare file identity and metadata without
// passing an unbounded file through pkexec. Normal profiles use exact bytes.
enum { PX13_OVERSIZE = 331, PX13_STAMP_LENGTH = 160 };
static inline int px13_profile_stamp(int fd, char *out)
{
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < PX13_OVERSIZE)
        return 0;
    int n = snprintf(out, PX13_STAMP_LENGTH, "oversize:%llu:%llu:%lld:%lld:%ld",
                     (unsigned long long)st.st_dev, (unsigned long long)st.st_ino,
                     (long long)st.st_size, (long long)st.st_ctim.tv_sec,
                     st.st_ctim.tv_nsec);
    return n > 0 && n < PX13_STAMP_LENGTH;
}
