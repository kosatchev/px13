#include "capture.h"
#include "protocol.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
#define CHECK(v) do { if (!(v)) { std::fprintf(stderr,"menu check failed at %d: %s\n",__LINE__,#v);std::abort(); } }while(false)

using Menu::Item;
static Menu::Model display;
static Settings cfg;
static bool relay(Event e) {
    auto packet=Wire::motion(e);
    auto decoded=Wire::readMotion(packet);
    CHECK(decoded && decoded->action==Action::None);
    display.consume(cfg,*decoded);
    return true;
}
struct Device {
    std::vector<int> keys;
    bool grab(bool) {return true;}
    bool report(Report) {return true;}
    bool press(int key) {keys.push_back(key);return true;}
};

int main() {
    cfg.menu=true;
    for (bool grouped:{false,true}) {
        cfg.layout.grouped=grouped;
        int n=0;
        do {
            auto p=Wire::encode(cfg);
            CHECK(Wire::decode(p)==cfg);
            ++n;
        } while (std::next_permutation(cfg.layout.order.begin(),cfg.layout.order.end()));
        CHECK(n==24);
    }
    for (int value:{-1,0,1,511,512}) {
        auto p=Wire::encode(cfg);
        p[18]=value;
        CHECK(!Wire::decode(p));
    }
    cfg.layout.grouped=false;
    Device device;
    Capture pad(device,cfg,relay);
    int t=0;
    auto touch=[&](int x,int y,int duration) {
        CHECK(pad.frame(x,y,true,false,t));
        CHECK(pad.frame(0,0,false,false,t+duration));
        t+=duration+100;
    };
    auto center=[&](int ms=80){touch(cfg.x,cfg.y,ms);};
    auto rotate=[&](int sign=1) {
        CHECK(pad.frame(cfg.x+300,cfg.y,true,false,t));
        CHECK(pad.frame(cfg.x+150,cfg.y+sign*250,true,false,t+50));
        CHECK(pad.frame(0,0,false,false,t+100));
        t+=200;
    };
    touch(3800,100,1000);
    center();
    CHECK(display.visible() && display.view().current()==Item::Volume);
    center();
    CHECK(!display.visible() && device.keys.empty());
    rotate();
    CHECK(device.keys==std::vector<int>{KEY_VOLUMEUP});
    center();
    rotate();
    CHECK(display.view().current()==Item::Brightness && device.keys.size()==1);
    center();
    rotate(-1);
    CHECK((device.keys==std::vector<int>{KEY_VOLUMEUP,KEY_BRIGHTNESSDOWN}));
    center();
    rotate();
    CHECK(pad.tick(t+Menu::timeoutMs) && pad.active() && !display.visible());
    t+=Menu::timeoutMs+50;
    rotate();
    CHECK(device.keys.size()==3 && device.keys.back()==KEY_BRIGHTNESSUP);
    touch(3800,100,1000);
    CHECK(!pad.active());
    cfg.exitArea=ExitArea::Anywhere;
    cfg.layout.grouped=true;
    cfg.longTap=Action::Play;
    cfg.clockwise=Action::Mute;
    CHECK(pad.configure(cfg));
    display.reset();
    touch(3800,100,1000);
    center(600);
    CHECK(display.visible() && display.view().current()==Item::First);
    center(600);
    rotate(-1);
    CHECK(display.view().current()==Item::Back);
    center(600);
    rotate();
    CHECK(display.view().current()==Item::Second);
    center(600);
    CHECK(display.view().current()==Item::Tracks);
    rotate();
    center(600);
    CHECK(!display.visible() && device.keys.size()==3);
    rotate();
    CHECK(device.keys.size()==4 && device.keys.back()==KEY_MUTE);
    center();
    CHECK(!pad.active() && device.keys.size()==4);
    cfg.longTap=Action::None;
    CHECK(pad.configure(cfg));
    display.reset();
    touch(3800,100,1000);
    center(600);
    CHECK(display.visible() && pad.active());
    CHECK(pad.stop());
    cfg.longMs=300;
    CHECK(!cfg.valid());
    cfg.menu=false;
    CHECK(cfg.valid());
    Menu::Model direct;
    CHECK(direct.consume(cfg,{Gesture::Clockwise,Action::Mute,1}).action==Action::Mute);
}
