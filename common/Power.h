// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <fstream>
#include <optional>

namespace px13 {
// Treat a missing device, a short read or any non-binary value as unknown.
inline std::optional<bool> acOnline() {
#if defined(PX13_FIXTURE) || defined(PX13_TEST)
    std::ifstream input("AC0/online");
#else
    std::ifstream input("/sys/class/power_supply/AC0/online");
#endif
    char value[3]{};
    input.read(value,sizeof value);
    if (!input.eof() || input.bad() || (input.gcount()!=1 &&
        (input.gcount()!=2 || value[1]!='\n'))) return {};
    if (value[0]=='0') return false;
    if (value[0]=='1') return true;
    return {};
}
}
