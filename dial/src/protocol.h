#pragma once
#include "dial.h"
#include <array>
#include <cstdint>
#include <optional>

namespace Wire {
#ifdef PX13_TEST
constexpr char path[]="fixture.sock";
#else
constexpr char path[]="/run/px13-dial.sock";
#endif
constexpr char service[]="org.px13.DialPad";
enum class State : uint8_t {
    Waiting, Active, Missing, Busy, LightFailed, KeysFailed, DeviceError,
    Inactive, Invalid, Failed, Sleeping, Locked, SeatError, BusError, LockError, GuardError, PrivilegeError
};
// Local, fixed-size messages. No paths, raw input, HID data or arbitrary key codes.
using Profile=std::array<int32_t,18>;
inline Profile encode(const Settings &s) {
    return {3,s.step,s.tapMs,s.holdMs,s.idleSec,s.x,s.y,s.diameter,s.center,s.longMs,
            int(s.clockwise),int(s.counter),int(s.tap),int(s.longTap),int(s.light),int(s.exitArea),
            int(s.swipeToActivate),s.exitHoldMs};
}
inline std::optional<Settings> decode(const Profile &p,size_t bytes=sizeof(Profile)) {
    // Sessions started before a package upgrade still send 15 or 16 words.
    if (!(p[0]==1 && bytes==15*sizeof(int32_t)) &&
        !(p[0]==2 && bytes==16*sizeof(int32_t)) &&
        !(p[0]==3 && bytes==sizeof(Profile))) return {};
    if (p[14]!=0 && p[14]!=1) return {};
    Settings s;
    // Version 1 had no exit mode field and always exited on an outside touch.
    s.exitArea=p[0]>=2 ? ExitArea(p[15]) : ExitArea::Outside;
    if (p[0]==3 && p[16]!=0 && p[16]!=1) return {};
    s.swipeToActivate=p[0]==3 && p[16];
    s.exitHoldMs=p[0]==3 ? p[17] : p[3];
    s.step=p[1]; s.tapMs=p[2]; s.holdMs=p[3]; s.idleSec=p[4];
    s.x=p[5]; s.y=p[6]; s.diameter=p[7]; s.center=p[8]; s.longMs=p[9];
    s.clockwise=Action(p[10]); s.counter=Action(p[11]);
    s.tap=Action(p[12]); s.longTap=Action(p[13]); s.light=p[14];
    if (!s.valid()) return {};
    return s;
}
}

inline bool needsReopen(const Settings &before,const Settings &after) {
    return before.light!=after.light || before.clockwise!=after.clockwise ||
           before.counter!=after.counter || before.tap!=after.tap || before.longTap!=after.longTap;
}
