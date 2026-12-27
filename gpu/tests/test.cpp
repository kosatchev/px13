#include "device.h"
#include <iostream>
using namespace px;
#define CHECK(...) require((__VA_ARGS__), #__VA_ARGS__)
#include "fake.h"
template<class F> void reject(F fn) {
    try {fn();} catch (const std::runtime_error &) {return;}
    throw std::runtime_error("Ожидался отказ");
}
int main(){
    for (auto [state,code]:GpuStatus::codes) {
        const GpuStatus status{state,"New message\n"+std::string(code)};
        CHECK(GpuStatus::decode(status.encode())==status);
    }
    CHECK(GpuStatus::decode(profileConflict).state==GpuState::conflict);
    CHECK(GpuStatus::decode(GpuStatus{GpuState::ready,profileConflict}.encode()).canTrial());
    for (const char *bad:{"","px13-v1 ready","px13-v1 unknown\nx","px13-v2 ready\nx"})
        CHECK(!GpuStatus::decode(bad).canApply());
    Config c;
    CHECK(target(c,{true,1,true})==0);
    c.mains.enabled=true;
    CHECK(decode(encode(c))==c);
    CHECK(decode("1 1500 2000 0 0")==c);
    for (auto line:{"1 2000 2000 0 0 x","1 1601 2000 0 0","1 3000 0 0 0","0 1","2 0 0 0 0"})
        reject([&]{decode(line);});
    CHECK(parseState("auto","OD_SCLK:\n0: 600Mhz\n1: 2900MHz\nOD_RANGE:\nSCLK: 600Mhz 2900Mhz")==stock);
    reject([]{parseState("auto","OD_SCLK:0:600Mhz1:2000MhzOD_RANGE:SCLK:600Mhz3000Mhz");});
    Fake io;
    Control<Fake> ctl{io};
    for (int p=0;p<3;p++) {
        ctl.set(target(c,{true,p,true}),true);
        CHECK(io.s.high==(p==0 ? 1500 : p==1 ? 2000 : 2900));
        auto n=io.writes;
        ctl.set(target(c,{true,p,true}),true);
        CHECK(n==io.writes);
        io.ac=false;
        ctl.set(target(c,{false,p,true}),false);
        CHECK(io.s==stock && !io.r);
        n=io.writes;
        ctl.set(1900,true);
        ctl.release();
        CHECK(io.writes==n);
        io.ac=true;
    }
    CHECK(!target(c,{true,1,false},1800));
    CHECK(!target(c,{true,-1,true}));
    c.mains.manual=1950;
    CHECK(target(c,{true,2,true})==1950);
    CHECK(target(c,{true,2,true},1850)==1850);
    for (int n=600;n<=2850;n+=50) {
        ctl.set(n,true);
        CHECK(io.s==State{"manual",600,n});
    }
    ctl.release();
    for (int i=1;i<=6;i++) {
        Fake fault;
        Control<Fake> t{fault};
        fault.fail=i;
        reject([&]{t.set(1500,true); t.release();});
        Control<Fake>{fault}.release();
        CHECK(fault.s==stock && !fault.r && !fault.staged);
    }
    for (bool ac:{true,false}) for (int i=1;i<=3;i++) {
        Fake f;
        f.ac=ac;
        f.unplug=i;
        Control<Fake> t{f};
        if (i<3) reject([&]{t.set(1500,ac);}); else t.set(1500,ac);
        CHECK(f.ac!=ac && f.s==stock && !f.staged && !f.r);
    }
    io.s={"manual",600,1500};
    auto n=io.writes;
    reject([&]{ctl.set(1500,true);});
    ctl.release();
    CHECK(io.writes==n);
    io.s=stock;
    ctl.set(1500,true);
    io.s.high=1850;
    n=io.writes;
    reject([&]{ctl.release();});
    CHECK(io.writes==n && io.s.high==1850);
    for (auto phase:{starting,editing,active,resetting,automatic}) {
        Fake interrupted;
        interrupted.r=Record{interrupted.id(),1500,phase};
        interrupted.s={"manual",600,phase==active || phase==resetting ? 1500 : 2900};
        if (phase==editing) interrupted.staged=1500;
        Control<Fake>{interrupted}.release();
        CHECK(interrupted.s==stock && !interrupted.r && !interrupted.staged);
    }
    std::cout<<"PASS profiles, manual, AC, limits, transaction failures, unplug, external changes\n";
}
