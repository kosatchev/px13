// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "device.h"
#include "../../common/Power.h"
#include "../../common/LogMarker.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <limits>
#include <optional>

namespace battery {
inline const fs::path diagnosticPath=configPath.parent_path()/"battery-diagnostics";
using px13::enabledAt;
using px13::diagnosticsAt;
inline int number(const fs::path &path,int max=std::numeric_limits<int>::max()) {
    try {
        auto s=readLine(path);
        int n;
        auto r=std::from_chars(s.data(),s.data()+s.size(),n);
        if (r.ec==std::errc{} && r.ptr==s.data()+s.size() && n>=0 && n<=max) return n;
    } catch (const std::exception &) {}
    return -1;
}
inline std::string ecStatus(const fs::path &path) {
    try {
        auto s=readLine(path);
        if (s.size()!=5 || s[2]!=' ') return "invalid";
        unsigned code=0,flags=0;
        auto byte=[](const char *p,unsigned &value) {
            auto r=std::from_chars(p,p+2,value,16);
            return r.ec==std::errc{} && r.ptr==p+2;
        };
        if (!byte(s.data(),code) || !byte(s.data()+3,flags) ||
            !(code&127) || (code&127)>100) return "invalid";
        s[2]=',';
        return s+" bit7="+std::to_string(code>>7)+" ec_percent="+std::to_string(code&127);
    } catch (const std::exception &) { return "unavailable"; }
}
struct Reading {
    int ac=-1, level=-1, limit=-1;
    std::string status="unknown";
    bool charging() const { return status=="Charging"; }
    bool over() const { return ac==1 && charging() && limit>0 && level>limit; }
};
inline Reading readPower() {
    Reading s;
    if (auto ac=px13::acOnline()) s.ac=*ac;
    s.level=number(bat/"capacity",100);
    s.limit=number(thresholdPath,100);
    try {
        auto status=readLine(bat/"status");
        if (status=="Not charging") s.status="Not_charging";
        if (status=="Charging" || status=="Discharging" || status=="Full") s.status=status;
    } catch (const std::exception &) {}
    return s;
}

// Deadlines are absolute monotonic microseconds. Arm on AC connection or wake.
struct Timeline {
    static constexpr uint64_t never=UINT64_MAX, second=1000000;
    static constexpr int offsets[]={1,5,30};
    std::optional<Reading> prev;
    uint64_t base=0,confirm=never;
    size_t index=std::size(offsets);
    bool warned=false;
    void arm(uint64_t now) { base=now; index=0; }
    uint64_t followup() const {
        return index<std::size(offsets) ? base+second*offsets[index] : never;
    }
    uint64_t due() const { return std::min(confirm,followup()); }
    std::string observe(const Reading &s,uint64_t now,std::string events={}) {
        auto add=[&](const std::string &name) {
            if (!events.empty()) events+="+";
            events+=name;
        };
        if (s.ac<0 || (prev && s.ac==0 && prev->ac!=0)) index=std::size(offsets);
        if (prev) {
            if (s.ac!=prev->ac) {
                if (s.ac==1) {add("ac-connected");arm(now);}
                else add(s.ac==0 ? "ac-disconnected" : "ac-unknown");
            }
            if (s.status!=prev->status) {
                if (s.charging()) add("charge-start");
                else if (prev->charging() && s.status!="unknown") add("charge-stop");
                else add("status");
            }
            if (s.limit!=prev->limit) add("threshold-changed");
            if (s.limit>0 && s.limit==prev->limit && prev->level>=0 && s.level>=0) {
                if (prev->level<s.limit && s.level>=s.limit) add("limit-reached");
                if (prev->level<=s.limit && s.level>s.limit) add("limit-exceeded");
                if (prev->level>=s.limit && s.level<s.limit) add("below-limit");
            }
        }
        if (index<std::size(offsets) && now>=followup()) {
            while (index+1<std::size(offsets) && now>=base+second*offsets[index+1]) ++index;
            add("after-"+std::to_string(offsets[index++])+"s");
        }
        if (!s.over() || (prev && s.limit!=prev->limit)) {confirm=never;warned=false;}
        if (s.over() && !warned) {
            if (confirm==never) {confirm=now+5*second;add("over-check");}
            else if (now>=confirm) {add("charging-above-limit");warned=true;confirm=never;}
        }
        // A change can coincide with a threshold or status event. One record
        // captures both. Never invent intermediate samples if firmware skips a level.
        if (events.empty() && prev && prev->level>=0 && s.level>=0 && s.level!=prev->level)
            add("charge-level");
        prev=s;
        return events;
    }
};

inline std::string details(const Reading &s,bool includeEC) {
    std::string saved="none";
    try {
        if (fs::exists(configPath)) {
            auto c=readConfig(configPath);
            saved=(c.enabled?"on:":"off:")+std::to_string(c.limit);
        }
    } catch (const std::exception &) { saved="invalid"; }
    auto value=[](int n){return n<0?std::string("NA"):std::to_string(n);};
    return " AC0="+value(s.ac)+" charge="+value(s.level)+" status="+s.status+
        " power_uW="+value(number(bat/"power_now"))+" energy_uWh="+value(number(bat/"energy_now"))+
        " BAT0="+value(s.limit)+" saved="+saved+" temporary_full="+
        (enabledAt(fullPath)?"1":"0")+" REBC="+(includeEC?ecStatus(bat/"px13_charge_ec"):"skipped")+
        " voltage_uV="+value(number(bat/"voltage_now"))+" temp_decic="+value(number(bat/"temp"))+
        " cycles="+value(number(bat/"cycle_count"))+" full_uWh="+value(number(bat/"energy_full"))+
        " design_uWh="+value(number(bat/"energy_full_design"));
}
}
