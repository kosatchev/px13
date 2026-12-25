#pragma once
#include "menu.h"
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
    Inactive, Invalid, Failed, Sleeping, Locked, SeatError, BusError, LockError, GuardError, PrivilegeError,
    MenuReady, ProfileApplied
};
// Local, fixed-size messages. No paths, raw input, HID data or arbitrary key codes.
using Profile=std::array<int32_t,19>;
inline size_t bytes(const Profile &p) { return (p[0]>=4 ? 19 : 18)*sizeof(int32_t); }
// v7 is only needed when the agent restores a non-default menu selection
// on a focus boundary. Older profile packets retain their original meaning.
inline Profile encode(const Settings &s,int index=0) {
    const bool v6=s.perApp || s.acceleration>1;
    const bool v7=s.perApp && s.menu && index>0 && index<4;
    const int flags=(v7 ? index<<4 : 0)|int(s.swipeToActivate)|(int(s.perApp)<<1)|((s.acceleration-1)<<2);
    return {v7 ? 7 : v6 ? 6 : s.extended() ? 5 : s.menu ? 4 : 3,s.step,s.tapMs,s.holdMs,s.idleSec,s.x,s.y,s.diameter,s.center,s.longMs,
            int(s.clockwise),int(s.counter),int(s.tap),int(s.longTap),int(s.light),int(s.exitArea),
            flags,s.exitHoldMs,s.menu ? s.layout.encode() : (s.extended() || v6) ? -1 : 0};
}
inline std::optional<Settings> decode(const Profile &p,size_t bytes,int *selection=nullptr) {
    // Sessions started before a package upgrade still send 15 or 16 words.
    if (!(p[0]==1 && bytes==15*sizeof(int32_t)) &&
        !(p[0]==2 && bytes==16*sizeof(int32_t)) &&
        !(p[0]==3 && bytes==18*sizeof(int32_t)) &&
        !((p[0]>=4 && p[0]<=7) && bytes==sizeof(Profile))) return {};
    if (p[14]!=0 && p[14]!=1) return {};
    Settings s;
    // Version 1 had no exit mode field and always exited on an outside touch.
    s.exitArea=p[0]>=2 ? ExitArea(p[15]) : ExitArea::Outside;
    if (p[0]==7) {
        if (!selection || p[16]<16 || p[16]>63 || !(p[16]&2) || p[18]==-1) return {};
    } else if (p[0]>=3 && (p[16]<0 || p[16]>15 || (p[16]>1)!=(p[0]==6))) return {};
    if (p[0]>=6) {
        s.perApp=p[16]&2;
        s.acceleration=1+((p[16]>>2)&3);
    }
    s.menu=p[0]==4 || (p[0]>=5 && p[18]!=-1);
    if (s.menu && !s.layout.decode(p[18])) return {};
    s.swipeToActivate=p[0]>=3 && (p[16]&1);
    s.exitHoldMs=p[0]>=3 ? p[17] : p[3];
    s.step=p[1]; s.tapMs=p[2]; s.holdMs=p[3]; s.idleSec=p[4];
    s.x=p[5]; s.y=p[6]; s.diameter=p[7]; s.center=p[8]; s.longMs=p[9];
    s.clockwise=Action(p[10]); s.counter=Action(p[11]);
    s.tap=Action(p[12]); s.longTap=Action(p[13]); s.light=p[14];
    if (!s.valid() || (p[0]<6 && s.extended()!=(p[0]==5))) return {};
    if (selection) *selection=p[0]==7 ? p[16]>>4 : 0;
    return s;
}
inline std::optional<Settings> decode(const Profile &p) { return decode(p,bytes(p)); }

// Only v4 and later get a MenuReady acknowledgement and gesture packets. Direction
// is part of the gesture type. No coordinates, actions or key codes cross back.
using Motion=std::array<uint8_t,3>;
inline Motion motion(Event e) { return {4,uint8_t(e.gesture),uint8_t(e.count)}; }
inline std::optional<Event> readMotion(Motion m) {
    const auto g=Gesture(m[1]);
    if (m[0]!=4 || (!Menu::input(g) && g!=Gesture::MenuTimeout)) return {};
    if (!m[2] || m[2]>36 || (g!=Gesture::Clockwise && g!=Gesture::Counter && m[2]!=1)) return {};
    return Event{g,Action::None,m[2]};
}
}

inline bool needsReopen(const Settings &before,const Settings &after) {
    return before.relay() || after.relay() || before.light!=after.light || before.clockwise!=after.clockwise ||
           before.counter!=after.counter || before.tap!=after.tap || before.longTap!=after.longTap;
}
