#include "capture.h"
#include "protocol.h"
#include <vector>
#include <climits>
#define CHECK(condition) do { if (!(condition)) qFatal("Failed at line %d: %s", __LINE__, #condition); } while (false)

struct Device {
    std::vector<bool> grabs;
    std::vector<Report> lights;
    std::vector<int> keys;
    bool canGrab=true,canLight=true,canPress=true;
    bool grab(bool on) {grabs.push_back(on);return canGrab;}
    bool report(Report r) {lights.push_back(r);return canLight;}
    bool press(int key) {keys.push_back(key);return canPress;}
};
static void activate(Capture<Device> &c,qint64 ms=0) {
    CHECK(c.frame(3800,100,true,false,ms));
    CHECK(!c.active());
    CHECK(c.frame(3800,100,false,false,ms+1000));
    CHECK(c.active());
}
static void checkTapBoundaries() {
    for (bool menu:{false,true}) for (bool swipe:{false,true}) {
        Settings s;
        s.menu=menu;
        s.swipeToActivate=swipe;
        s.exitArea=ExitArea::Anywhere;
        CHECK(s.valid());
        auto tap=[&](int x,int y,int dx,int duration,bool changeProfile=false) {
            Device dev;
            Capture pad(dev,s,[](Event){return false;}); // No menu or action packets.
            CHECK(pad.frame(3800,100,true,false,0));
            if (swipe) CHECK(pad.frame(3440,460,true,false,1000));
            CHECK(pad.frame(0,0,false,false,1050) && pad.active());
            CHECK(pad.frame(x,y,true,false,1200));
            CHECK(pad.frame(x+dx,y,true,false,1210) && pad.active());
            if (changeProfile) pad.changeProfile(s);
            CHECK(pad.frame(0,0,false,false,1200+duration));
            CHECK(dev.keys.empty());
            const bool exited=!pad.active();
            CHECK(pad.stop());
            return exited;
        };
        const int center=s.x+s.center/2,outer=s.x+s.diameter/2;
        for (auto edge:{center-1,outer}) {
            CHECK(tap(edge,s.y,1,100));
            CHECK(tap(edge+1,s.y,-1,100));
            CHECK(tap(edge,s.y,60,20));
            CHECK(tap(edge,s.y,60,300));
            CHECK(!tap(edge,s.y,61,100));
            CHECK(!tap(edge,s.y,1,19));
            CHECK(!tap(edge,s.y,1,301));
            CHECK(!tap(edge,s.y,1,100,true));
        }
        CHECK(tap(3665,100,-1,100));
        CHECK(!tap(3911,100,1,100)); // Invalid coordinate cancels the contact.
        for (auto mode:{ExitArea::GestureOnly,ExitArea::Corner,ExitArea::Outside}) {
            s.exitArea=mode;
            CHECK(!tap(center-1,s.y,1,100));
            CHECK(!tap(outer,s.y,1,100));
            CHECK(!tap(3665,100,-1,100));
        }
    }
}
// Replay the same stroke with either ordering of the timer and first
// frame. Neither ordering may toggle the ring halfway through the stroke.
static void checkIdleBoundary() {
    for (auto mode:{ExitArea::Corner,ExitArea::Outside,ExitArea::Anywhere,ExitArea::GestureOnly})
    for (bool timerFirst:{false,true}) for (bool swipe:{false,true}) for (bool light:{false,true})
    for (int delay:{100,1000,5000}) for (int offset:{0,1,7,10}) for (bool lost:{false,true}) {
        Settings settings;
        settings.exitArea=mode;
        settings.holdMs=delay;
        settings.light=light;
        settings.swipeToActivate=swipe;
        CHECK(settings.valid());
        Device dev;
        Capture pad(dev,settings);
        auto enable=[&](int at) {
            CHECK(pad.frame(3800,100,true,false,at));
            if (swipe) CHECK(pad.frame(3440,460,true,false,at+delay));
            CHECK(pad.frame(0,0,false,false,at+delay+50));
            CHECK(pad.active());
        };
        enable(0);
        const auto due=delay+50+settings.idleSec*1000;
        const auto at=due+offset;
        if (timerFirst) CHECK(pad.tick(due));
        const auto grabs=dev.grabs.size();
        CHECK(pad.frame(3640,230,true,false,at));
        CHECK(pad.tick(at));
        CHECK(pad.frame(3800,100,true,false,at+50));
        CHECK(pad.tick(at+delay+50));
        if (swipe) CHECK(pad.frame(3440,460,true,false,at+delay+55));
        CHECK(dev.grabs.size()==grabs && pad.waitMs(at+delay+55,at+delay+55)>0);
        if (lost) CHECK(pad.tick(at+delay+10060) && !pad.active());
        const auto released=at+delay+(lost ? 10100 : 100);
        CHECK(pad.frame(0,0,false,false,released));
        CHECK(!pad.active() && dev.keys.empty() && dev.grabs.size()==2);
        if (light) CHECK(dev.lights.size()==4 && dev.lights.back()[3]==0);
        else CHECK(dev.lights.empty());
        enable(released+200);
        CHECK(pad.stop());
    }
}
int main() {
    checkIdleBoundary();
    checkTapBoundaries();
    Settings s;
    for (bool active:{false,true}) for (bool extra:{false,true}) {
        Device dev;
        Capture pad(dev,s);
        if (active) activate(pad);
        CHECK(pad.frame(500,500,true,extra,1500));
        CHECK(pad.waitMs(11499,11499)==1);
        CHECK(pad.tick(11500) && !pad.active());
        const auto grabs=dev.grabs.size();
        // A missing lift must not leave the idle worker on its 500 ms poll.
        for (int t:{11500,41500,71500}) {
            CHECK(pad.waitMs(t,t)==30000 && pad.tick(t+30000));
        }
        CHECK(pad.frame(3800,100,true,false,102000));
        CHECK(pad.tick(103010) && pad.frame(3800,100,false,false,103020));
        CHECK(!pad.active() && dev.keys.empty() && dev.grabs.size()==grabs);
        activate(pad,104000);
        CHECK(pad.stop());
    }
    for (bool timerFirst:{false,true}) for (int offset:{-1,0,1,7}) {
        if (timerFirst && offset<0) continue;
        Device dev;
        Capture pad(dev,s);
        activate(pad);
        const auto due=1000+s.idleSec*1000;
        const auto at=due+offset;
        if (timerFirst) CHECK(pad.tick(due));
        const auto grabs=dev.grabs.size();
        // A single stroke starting outside the corner cannot become a
        // new hold when the idle timeout and the first frame race.
        for (int i=0;i<=6;++i) {
            CHECK(pad.frame(3640+30*i,230-5*i,true,false,at+10*i));
            CHECK(pad.tick(at+10*i));
        }
        CHECK(pad.tick(at+1300) && dev.grabs.size()==grabs);
        CHECK(pad.waitMs(at+1300,at+1300)>0 && dev.keys.empty());
        CHECK(pad.frame(0,0,false,false,at+1320));
        CHECK(pad.active()==(offset<0));
        if (offset>=0) {
            CHECK((dev.grabs==std::vector<bool>{true,false}));
            CHECK(dev.lights.size()==4 && dev.lights.back()[3]==0);
            activate(pad,at+1400);
        }
    }
    {
        Device dev;
        Capture pad(dev,s);
        activate(pad);
        CHECK(pad.frame(s.x,s.y,true,false,1200));
        // A button is still pressed in the finger-up frame, then input stops.
        CHECK(pad.frame(0,0,false,true,1300) && pad.active());
        CHECK(pad.waitMs(11299,11299)==1);
        CHECK(pad.tick(11300) && !pad.active() && dev.keys.empty());
    }
    for (bool lift:{true,false}) {
        Device dev;
        Capture pad(dev,s);
        activate(pad);
        const int idle=1000+s.idleSec*1000;
        // The first frame already contains two fingers. The idle deadline
        // passes before lift, while the compositor must not receive the touch.
        CHECK(pad.frame(s.x,s.y,true,true,idle-50));
        CHECK(pad.tick(idle) && pad.active());
        CHECK(pad.waitMs(idle,idle)==500);
        CHECK(pad.waitMs(idle+200,idle)==300);
        if (lift) {
            CHECK(pad.frame(0,0,false,false,idle+300));
        } else {
            CHECK(pad.waitMs(idle+9949,idle+9949)==1);
            CHECK(pad.tick(idle+9950));
            CHECK(pad.waitMs(idle+9950,idle+9950)>0);
            CHECK(pad.frame(0,0,false,false,idle+9951));
        }
        CHECK(!pad.active() && dev.keys.empty() && dev.grabs.size()==2);
        CHECK(pad.waitMs(idle+10000,idle+10000)==30000);
    }
    {
        Settings cfg;
        cfg.perApp=cfg.menu=true;
        cfg.layout.order={Menu::Item::Volume,Menu::Item::Windows,Menu::Item::Vertical,Menu::Item::Brightness};
        static Menu::Model session;
        static Settings config=cfg;
        static Action result;
        Device dev;
        Capture pad(dev,cfg,[](Event e) {
            result=session.consume(config,*Wire::readMotion(Wire::motion(e))).action;
            return true;
        });
        activate(pad);
        auto tap=[&](int t) {
            CHECK(pad.frame(cfg.x,cfg.y,true,false,t));
            CHECK(pad.frame(0,0,false,false,t+50));
        };
        auto turn=[&](int t) {
            CHECK(pad.frame(cfg.x+300,cfg.y,true,false,t));
            CHECK(pad.frame(cfg.x+150,cfg.y+250,true,false,t+10));
            CHECK(pad.frame(0,0,false,false,t+20));
        };
        tap(1100); turn(1200); tap(1300); turn(1400);
        CHECK(result==Action::NextWindow && dev.keys.empty());
        tap(1500); turn(1600); // Pending selection must not be committed.
        auto packet=Wire::encode(cfg,session.focusChanged(cfg,true));
        int index=-1;
        CHECK(packet[0]==7 && !session.visible() && !Wire::decode(packet));
        auto next=Wire::decode(packet,sizeof(packet),&index);
        CHECK(next && index==1 && *next==cfg);
        pad.changeProfile(*next,index);
        turn(1700);
        CHECK(result==Action::NextWindow && dev.keys.empty() && pad.active());
        pad.changeProfile(cfg,session.focusChanged(cfg,false));
        turn(1800);
        CHECK(result==Action::Louder && dev.keys.size()==1);
        for (int bad:{-1,2,16,64}) {
            packet[16]=bad;
            CHECK(!Wire::decode(packet,sizeof(packet),&index));
        }
    }
    {
        Settings next;
        next.perApp=true;
        auto wire=Wire::encode(next);
        CHECK(wire[0]==6 && Wire::decode(wire)==next);
        wire[16]=0;
        CHECK(!Wire::decode(wire));
        Device dev;
        Capture pad(dev,next,[](Event){return true;});
        activate(pad);
        CHECK(pad.frame(s.x,s.y,true,false,1200));
        next.tap=Action::Play;
        pad.changeProfile(next);
        CHECK(pad.frame(0,0,false,false,1250) && dev.keys.empty() && pad.active());
        CHECK(pad.frame(s.x,s.y,true,false,1300) && pad.frame(0,0,false,false,1350));
        CHECK(dev.keys.size()==1 && dev.keys.front()==KEY_PLAYPAUSE && dev.grabs.size()==1);
        CHECK(pad.frame(s.x+300,s.y,true,false,1400));
        pad.changeProfile(next);
        CHECK(pad.frame(s.x,s.y+300,true,false,1450) && pad.frame(0,0,false,false,1500));
        CHECK(dev.keys.size()==1 && pad.active());
    }
    {
        Settings m;
        m.menu=true;
        auto p=Wire::encode(m);
        CHECK(p[0]==4 && Wire::bytes(p)==76 && Wire::decode(p)==m);
        CHECK(!Wire::decode(p,72) && needsReopen(s,m));
        CHECK(!Wire::readMotion({4,255,1}) && !Wire::readMotion({4,uint8_t(Gesture::Tap),2}));
        CHECK(!Wire::readMotion({3,uint8_t(Gesture::Clockwise),1}));
        static std::vector<Wire::Motion> packets;
        Device dev;
        Capture pad(dev,m,[](Event e){packets.push_back(Wire::motion(e));return true;});
        activate(pad);
        auto tap=[&](int t) {
            CHECK(pad.frame(m.x,m.y,true,false,t));
            CHECK(pad.frame(0,0,false,false,t+50));
        };
        auto turn=[&](int t) {
            CHECK(pad.frame(m.x+300,m.y,true,false,t));
            CHECK(pad.frame(m.x+150,m.y+250,true,false,t+10));
            CHECK(pad.frame(0,0,false,false,t+20));
        };
        tap(1100);
        turn(1200);
        CHECK(dev.keys.empty() && packets.size()==2);
        CHECK(pad.waitMs(5200,5200)==10 && pad.tick(5210) && pad.active());
        CHECK(packets.back()==Wire::motion({Gesture::MenuTimeout}));
        CHECK(dev.keys.empty() && pad.stop());
    }
    {
        Device preview;
        Capture hold(preview,s);
        CHECK(hold.waitMs(0,0)==30000);
        CHECK(hold.frame(3800,100,true,false,0));
        CHECK(hold.tick(999) && preview.lights.empty());
        CHECK(hold.waitMs(999,900)==1);
        // The clock may cross the deadline between tick() and poll().
        CHECK(hold.waitMs(1000,999)==0);
        CHECK(hold.tick(1000) && preview.lights.size()==2);
        CHECK(hold.waitMs(1000,999)==499 && hold.waitMs(1001,999)==498);
        CHECK(hold.tick(1001) && preview.lights.size()==2);
        CHECK(!hold.active() && preview.grabs.empty());
        CHECK(hold.frame(3799,101,true,false,1100) && preview.lights.size()==2);
        CHECK(hold.frame(0,0,false,false,1150) && hold.active());
        CHECK(hold.waitMs(1150,1150)==500);
        CHECK(preview.lights.size()==2 && preview.grabs.size()==1);
        CHECK(hold.stop() && preview.lights.size()==4);
        CHECK(hold.frame(3800,100,true,false,2000));
        CHECK(hold.tick(3000) && preview.lights.size()==6);
        CHECK(hold.frame(3400,200,true,false,3010) && preview.lights.size()==8);
        CHECK(hold.frame(0,0,false,false,3020) && !hold.active());
        CHECK(hold.frame(3800,100,true,false,4000) && hold.tick(5050));
        CHECK(hold.frame(3800,100,true,true,5060) && preview.lights.size()==12);
        CHECK(hold.frame(0,0,false,false,5070) && !hold.active());
        CHECK(preview.keys.empty());
        auto dark=s;
        dark.light=false;
        CHECK(hold.configure(dark));
        CHECK(hold.frame(3800,100,true,false,6000));
        CHECK(hold.waitMs(7000,6999)==499 && hold.tick(7000));
        CHECK(hold.frame(0,0,false,false,7010) && hold.active());
        CHECK(hold.stop() && preview.lights.size()==12);
    }
    {
        Device device;
        auto custom=s;
        custom.exitHoldMs=650;
        Capture hold(device,custom);
        activate(hold);
        CHECK(hold.frame(3800,100,true,false,1200));
        CHECK(hold.tick(1849) && device.lights.size()==2);
        CHECK(hold.waitMs(1851,1849)==0);
        CHECK(hold.tick(1851) && device.lights.size()==4);
        CHECK(hold.waitMs(1851,1849)==498);
        CHECK(device.lights.back()[3]==0 && hold.active() && device.grabs.size()==1);
        CHECK(hold.tick(1900) && device.lights.size()==4);
        // Sliding away cancels the toggle and restores the active light.
        CHECK(hold.frame(3400,200,true,false,1910) && device.lights.size()==6);
        CHECK(device.lights.back()[3]==1);
        CHECK(hold.frame(0,0,false,false,1950) && hold.active());
        CHECK(hold.frame(3800,100,true,false,2000));
        CHECK(hold.frame(3800,100,true,false,2650) && device.lights.size()==8);
        CHECK(hold.waitMs(2650,2650)==500);
        CHECK(hold.frame(0,0,false,false,2750) && !hold.active());
        CHECK(device.grabs.size()==2 && device.lights.size()==8 && device.keys.empty());
    }
    {
        Device dev;
        Capture pad(dev,s);
        CHECK(pad.frame(3800,100,true,false,0) && pad.tick(999));
        CHECK(pad.waitMs(1000,999)==0);
        // A queued cancellation is consumed before the delayed tick.
        CHECK(pad.frame(3800,100,true,true,1000));
        CHECK(pad.tick(1000) && dev.lights.empty() && pad.waitMs(1000,999)==499);
        CHECK(pad.frame(0,0,false,false,1010) && !pad.active());
    }
    {
        auto cfg=s;
        cfg.exitHoldMs=100;
        Device dev;
        Capture pad(dev,cfg);
        activate(pad);
        int t=1200;
        for (auto point:{std::pair{3800,100},{2300,800},{cfg.x+300,cfg.y},{cfg.x,cfg.y}}) {
            CHECK(pad.frame(point.first,point.second,true,false,t));
            CHECK(pad.tick(t+300));
            CHECK(pad.frame(0,0,false,false,t+300) && pad.active());
            CHECK(dev.grabs.size()==1 && dev.lights.size()==2);
            t+=500;
        }
        CHECK(dev.keys==std::vector<int>{KEY_MUTE});
        CHECK(pad.frame(3800,100,true,false,3300));
        CHECK(pad.tick(3601) && dev.lights.size()==4 && pad.active());
        CHECK(pad.frame(0,0,false,false,3601) && !pad.active());
    }
    for (auto area:{ExitArea::GestureOnly,ExitArea::Corner,ExitArea::Anywhere,ExitArea::Outside}) {
        for (bool light:{true,false}) {
            auto cfg=s;
            cfg.exitArea=area;
            cfg.swipeToActivate=true;
            cfg.holdMs=350;
            cfg.light=light;
            Device dev;
            Capture pad(dev,cfg);
            for (int i=0;i<20;++i) {
                const int t=i*2000;
                const bool wasActive=i%2!=0;
                if (wasActive && area==ExitArea::GestureOnly) {
                    CHECK(pad.frame(3800,100,true,false,t-300));
                    CHECK(pad.frame(0,0,false,false,t-200) && pad.active());
                    CHECK(pad.frame(2300,800,true,false,t-150));
                    CHECK(pad.frame(0,0,false,false,t-50) && pad.active());
                }
                // Too early, then a completed diagonal deliberately reversed.
                CHECK(pad.frame(3800,100,true,false,t));
                CHECK(pad.frame(3500,400,true,false,t+349));
                CHECK(pad.frame(0,0,false,false,t+400) && pad.active()==wasActive);
                CHECK(pad.frame(3800,100,true,false,t+500));
                CHECK(pad.frame(3500,400,true,false,t+850));
                CHECK(pad.frame(3800,100,true,false,t+900));
                CHECK(pad.frame(0,0,false,false,t+950) && pad.active()==wasActive);
                CHECK(pad.frame(3800,100,true,false,t+1000));
                CHECK(pad.frame(3500,400,true,false,t+1350));
                CHECK(pad.tick(t+1360) && pad.active()==wasActive);
                CHECK(dev.grabs.size()==size_t(i));
                if (light) CHECK(!dev.lights.empty() && dev.lights.back()[3]==!wasActive);
                else CHECK(dev.lights.empty());
                CHECK(pad.frame(0,0,false,false,t+1400) && pad.active()!=wasActive);
                CHECK(dev.grabs.size()==size_t(i+1) && dev.grabs.back()==pad.active());
                CHECK(dev.keys.empty());
            }
        }
    }
    auto valid=Wire::encode(s);
    CHECK(Wire::decode(valid)==s);
    CHECK(Wire::bytes(valid)==72);
    CHECK(!Wire::decode(valid,68) && !Wire::decode(valid,76));
    auto legacy=valid;
    legacy[0]=1;
    auto v1=Wire::decode(legacy,15*sizeof(int32_t));
    CHECK(!Wire::decode(legacy) && v1 && v1->exitArea==ExitArea::Outside);
    legacy[0]=2;
    legacy[15]=1;
    legacy[3]=650;
    auto old=Wire::decode(legacy,16*sizeof(int32_t));
    CHECK(old && old->exitArea==ExitArea::Corner && old->holdMs==650 && old->exitHoldMs==650 && !old->swipeToActivate);
    CHECK(!Wire::decode(legacy));
    {
        Settings swipe;
        swipe.exitArea=ExitArea::Outside;
        swipe.swipeToActivate=true;
        swipe.holdMs=350;
        CHECK(Wire::decode(Wire::encode(swipe))==swipe);
        auto invalid=Wire::encode(swipe);
        invalid[16]=2;
        CHECK(!Wire::decode(invalid));
        Device dev;
        Capture pad(dev,swipe);
        CHECK(pad.frame(3800,100,true,false,0));
        CHECK(pad.tick(350) && dev.lights.empty());
        CHECK(pad.frame(3500,400,true,false,510));
        CHECK(dev.lights.size()==2 && dev.grabs.empty());
        CHECK(pad.frame(0,0,false,false,560) && pad.active());
        CHECK(pad.frame(3800,100,true,false,700));
        CHECK(pad.frame(0,0,false,false,790) && !pad.active());
        CHECK(pad.frame(3800,100,true,false,1200));
        CHECK(pad.frame(3500,400,true,false,1800));
        CHECK(pad.frame(3400,500,true,true,1810));
        CHECK(pad.frame(0,0,false,false,1860) && !pad.active());
        CHECK(dev.keys.empty() && dev.grabs.size()==2);
        CHECK(pad.frame(3800,100,true,false,2000));
        CHECK(pad.frame(3500,400,true,false,2350));
        CHECK(pad.frame(0,0,false,false,2400) && pad.active());
        CHECK(pad.frame(3800,100,true,false,2500));
        CHECK(pad.tick(3499) && dev.lights.back()[3]==1);
        CHECK(pad.tick(3500) && dev.lights.back()[3]==0 && pad.active());
        CHECK(pad.frame(0,0,false,false,3501) && !pad.active());
        CHECK(dev.keys.empty() && dev.grabs.size()==4);
    }
    {
        auto cfg=s;
        cfg.exitArea=ExitArea::Corner;
        CHECK(!needsReopen(s,cfg) && Wire::decode(Wire::encode(cfg))==cfg);
        Device dev;
        Capture pad(dev,cfg);
        activate(pad);
        CHECK(pad.frame(2000,1111,true,false,1200) && pad.tick(1250));
        CHECK(pad.frame(0,0,false,false,1300) && pad.active() && dev.lights.size()==2);
        CHECK(pad.frame(cfg.x,cfg.y,true,false,1400));
        CHECK(pad.frame(0,0,false,false,1500) && dev.keys==std::vector<int>{KEY_MUTE});
        CHECK(pad.frame(3800,100,true,false,1600));
        CHECK(pad.frame(0,0,false,false,1700) && !pad.active());
        CHECK(dev.lights.size()==4 && dev.grabs.size()==2 && !dev.grabs.back());
    }
    {
        auto cfg=s;
        cfg.exitArea=ExitArea::Anywhere;
        cfg.longTap=Action::Play;
        cfg.step=5;
        CHECK(Wire::decode(Wire::encode(cfg))==cfg);
        for (auto point : {std::pair{2000,1111}, {cfg.x,cfg.y}, {cfg.x+300,cfg.y}, {3800,100}}) {
            Device dev;
            Capture pad(dev,cfg);
            activate(pad);
            CHECK(pad.frame(point.first,point.second,true,false,1200));
            CHECK(pad.frame(point.first+4,point.second+3,true,false,1220));
            CHECK(pad.tick(1240) && pad.active() && dev.lights.size()==2);
            CHECK(pad.frame(0,0,false,false,1280) && !pad.active());
            CHECK(dev.keys.empty() && dev.lights.size()==4 && !dev.grabs.back());
            CHECK(pad.frame(3800,100,true,false,1300));
            CHECK(pad.frame(0,0,false,false,1400) && !pad.active());
        }
        Device dev;
        Capture pad(dev,cfg);
        activate(pad);
        // A short but complete rotation step is not a tap, even within the motion tolerance.
        CHECK(pad.frame(cfg.x+300,cfg.y,true,false,1200));
        CHECK(pad.frame(cfg.x+300,cfg.y+30,true,false,1240));
        CHECK(pad.frame(0,0,false,false,1280) && pad.active());
        CHECK(dev.keys==std::vector<int>{KEY_VOLUMEUP});
        // A swipe returning to the origin and a slow contact must both be ignored.
        CHECK(pad.frame(2500,1000,true,false,1300));
        CHECK(pad.frame(2700,1000,true,false,1350));
        CHECK(pad.frame(2500,1000,true,false,1380));
        CHECK(pad.frame(0,0,false,false,1400) && pad.active());
        CHECK(pad.frame(2500,1000,true,false,1500));
        CHECK(pad.frame(0,0,false,false,1900) && pad.active());
        CHECK(pad.frame(cfg.x,cfg.y,true,false,2000));
        CHECK(pad.frame(0,0,false,false,2600) && pad.active());
        CHECK((dev.keys==std::vector<int>{KEY_VOLUMEUP,KEY_PLAYPAUSE}));
        CHECK(pad.stop());
    }
    for (size_t i=0;i<Wire::bytes(valid)/sizeof(int32_t);++i) {
        auto p=valid;
        for (auto v:{INT_MIN,-1,INT_MAX}) {
            p[i]=v;
            CHECK(!Wire::decode(p));
        }
    }
    s.exitArea=ExitArea::Outside;
    Device d;
    Capture c(d,s);
    CHECK(c.frame(s.x,s.y,true,false,10) && c.frame(s.x,s.y,false,false,60));
    CHECK(d.grabs.empty() && d.keys.empty());
    activate(c,100);
    CHECK(d.grabs==std::vector<bool>{true} && d.lights.size()==2);
    CHECK(c.frame(s.x,s.y,true,false,1200) && c.frame(s.x,s.y,false,false,1220));
    CHECK(d.keys==std::vector<int>{KEY_MUTE});
    CHECK(c.frame(2400,600,true,false,1300) && c.active());
    CHECK(d.lights.size()==4 && d.lights.back()[3]==0 && d.grabs.size()==1);
    CHECK(c.tick(1320) && d.lights.size()==4);
    CHECK(c.frame(s.x,s.y,true,false,1350) && c.active());
    CHECK(c.frame(s.x,s.y,false,false,1400) && !c.active());
    CHECK((d.grabs==std::vector<bool>{true,false} && d.lights.size()==4 && d.keys.size()==1));
    activate(c,2000);
    CHECK(c.frame(s.x,s.y,true,false,3100));
    CHECK(c.frame(s.x,s.y,true,true,3200) && c.active());
    CHECK(c.frame(s.x,s.y,false,false,3300) && !c.active() && d.keys.size()==1);
    activate(c,4000);
    CHECK(c.tick(34999) && c.active());
    CHECK(c.tick(35000) && !c.active());
    activate(c,36000);
    CHECK(c.frame(3800,100,true,false,37100));
    CHECK(c.frame(3800,100,false,false,38100) && !c.active());
    activate(c,39000);
    CHECK(c.frame(s.x,s.y,true,false,40100));
    Settings next=s;
    next.step=15;
    CHECK(!needsReopen(s,next));
    CHECK(c.configure(next) && c.active());
    CHECK(c.frame(s.x,s.y,false,false,40300) && !c.active() && d.keys.size()==1);
    activate(c,41000);
    // Across -180/+180, 22 degrees clockwise results in one step.
    CHECK(c.frame(s.x-300,s.y+60,true,false,42100));
    CHECK(c.frame(s.x-300,s.y-60,true,false,42120));
    CHECK(d.keys.size()==2 && d.keys.back()==KEY_VOLUMEUP);
    CHECK(c.frame(s.x,s.y,true,false,42150));
    CHECK(c.frame(s.x,s.y,false,false,42200) && d.keys.size()==2);
    CHECK(c.frame(s.x,s.y,true,false,42300) && c.tick(52300) && !c.active());
    CHECK(c.frame(s.x,s.y,false,false,52400) && d.keys.size()==2);
    CHECK(c.stop() && c.stop() && !d.grabs.back());

    Device errors;
    Capture failure(errors,s);
    errors.canGrab=false;
    CHECK(failure.frame(3800,100,true,false,0));
    CHECK(!failure.frame(3800,100,false,false,1000) && errors.lights.empty());
    CHECK(failure.stop());
    errors.canGrab=true;
    errors.canLight=false;
    CHECK(failure.frame(3800,100,true,false,2000));
    CHECK(!failure.frame(3800,100,false,false,3000));
    CHECK(!failure.stop() && !errors.grabs.back() && !failure.active());
    errors.canLight=true;
    CHECK(failure.stop());
    next.light=false;
    CHECK(needsReopen(s,next));
    Device dark;
    Capture silent(dark,next);
    activate(silent);
    dark.canPress=false;
    CHECK(silent.frame(s.x,s.y,true,false,1100));
    CHECK(!silent.frame(s.x,s.y,false,false,1200));
    CHECK(silent.stop() && !dark.grabs.back() && dark.lights.empty());
}
