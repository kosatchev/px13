#pragma once
#include <array>
#include <stdexcept>

namespace keyboard {
inline constexpr std::array<int,5> defaultsList{1,2,5,10,30};
inline constexpr int defaultPercent = 10;
inline constexpr int durationMs = 10000;
constexpr int codeFor(int percent) {
    return percent>=1 && percent<=100 ? (255*percent+50)/100 : -1;
}

enum Result { Restored = 0, Refused = 2, Interrupted = 3, Unverified = 4 };

template<class Device>
bool matches(Device &device, int original) {
    return original >= 0 && original <= 255 && original % 85 == 0 &&
           device.level() * 85 == original && device.read() == original;
}

// Both the trial and the independent recovery process use the same checks.
template<class Device>
bool recover(Device &device, int original) {
    if (original < 0 || original > 255 || original % 85 != 0) return false;
    if (device.level() * 85 != original) return false; // a hotkey changed the level
    if (device.read() != original) device.write(original);
    return matches(device, original);
}

template<class Device, class Wait, class Notify>
Result trial(Device &device, int original, int percent, Wait waitUntil, Notify notify) {
    const int code = codeFor(percent);
    if (code < 0 || !matches(device, original)) return Refused;
    bool complete = false;
    try {
        device.write(code);
        for (int ms : {150, 1000, 3000, 6000, 9700}) {
            waitUntil(ms);
            if (device.read() != code || device.level()*85 != original)
                throw std::runtime_error("changed");
            if (ms == 150) notify();
        }
        waitUntil(durationMs);
        complete = true;
    } catch (...) {
        // The EC may already have accepted a write when a reply times out.
    }
    try {
        if (recover(device, original)) return complete ? Restored : Interrupted;
    } catch (...) {}
    return Unverified;
}
}
