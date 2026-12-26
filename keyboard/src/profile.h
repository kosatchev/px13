// SPDX-License-Identifier: GPL-2.0
#pragma once
#include <stdio.h>
#include <sys/stat.h>

// Shared by the Qt editor and the C helper. Use the actual byte count so
// an embedded NUL, a sign or whitespace cannot be parsed as a valid level.
static inline int px13_parse_byte(const char *text, size_t length)
{
    if (!length || length > 3)
        return -1;
    int value = 0;
    for (size_t i = 0; i < length; ++i) {
        if (text[i] < '0' || text[i] > '9')
            return -1;
        value = value * 10 + (text[i] - '0');
    }
    return value <= 255 ? value : -1;
}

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
