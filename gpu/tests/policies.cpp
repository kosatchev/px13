// SPDX-License-Identifier: GPL-2.0-or-later
#include "device.h"
#include <iostream>
using namespace px;

int main() {
    Config defaults;
    require(!defaults.mains.enabled && !defaults.battery.enabled &&
            defaults.battery==Policy{},"Unexpected defaults");
    auto old=decode("1 1500 2000 0 1900\n");
    require(old.mains.manual==1900 && old.battery==Policy{},"Legacy import failed");
    Config current{{true,{1500,2000,0}},{true,{1000,1450,2850}}};
    require(decode(encode(current))==current,"Failed to round-trip v2");
    for (bool ac:{true,false}) for (int p=0;p<3;++p) {
        require(target(current,{ac,p,true})==current.policy(ac).caps[p],"Wrong profile");
        require(!target(defaults,{ac,p,true}),"Default unexpectedly active");
        require(!target(current,{ac,p,false},1500),"Unsafe trial");
    }
    current.mains.enabled=false;
    current.battery.manual=600;
    require(target(current,{false,1,true})==600 && !target(current,{true,1,true}),"Override leaked");
    for (int v=1;v<=3000;++v)
        require(valid(v)==(v>=600 && v<=2850 && v%50==0),"Invalid frequency step");
    for (const char *bad:{"1 2000 2000 0 0 x","1 1601 2000 0 0","1 3000 0 0 0","0 1",
        "2 0 0 0 0","v2 1 1500 2000 0 0","v2 1 1500 2000 0 0 1 0 0 0 1501",
        "v2 1 1500 2000 0 0 1 0 0 0 0 extra","v2 0 0 0 0 0 2 0 0 0 0",
        "1 1500 2000 0 0 1 0 0 0 0","v3 0 0 0 0 0 0 0 0 0 0"}) {
        try {decode(bad);} catch (const std::runtime_error &) {continue;}
        throw std::runtime_error("Malformed configuration accepted");
    }
    std::cout<<"PASS settings, upgrade, six profiles, source overrides, frequency step\n";
}
