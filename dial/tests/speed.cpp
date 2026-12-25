#include "protocol.h"
#include "capture.h"
#include "scroll.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <numbers>
#define CHECK(v) do { if (!(v)) { std::fprintf(stderr,"speed check failed at %d: %s\n",__LINE__,#v);std::abort(); } }while(false)

static int x(int deg) { return 524+std::lround(300*std::cos(deg*std::numbers::pi/180)); }
static int y(int deg) { return 492+std::lround(300*std::sin(deg*std::numbers::pi/180)); }
struct Sink {
    int presses=0;
    bool press(int) {++presses;return true;}
    bool report(Report) {return true;}
    bool grab(bool) {return true;}
};

int main() {
    Settings s;
    s.step=30;
    for (int limit=1;limit<=4;limit++) {
        s.acceleration=limit;
        auto packet=Wire::encode(s);
        CHECK(packet[0]==(limit==1 ? 3 : 6) && Wire::decode(packet)==s);
        packet[16]=16;
        CHECK(!Wire::decode(packet));
        for (auto [interval,multiplier]:{std::pair{130,1},{85,2},{56,3},{40,4}}) {
            Dial dial(s);
            dial.sample(3800,100,true,0);
            CHECK(dial.sample(3800,100,false,1000).gesture==Gesture::Enabled);
            int t=1100;
            auto turn=[&](int angle,int dt) {
                t+=dt;
                return dial.sample(x(angle),y(angle),true,t);
            };
            CHECK(turn(0,0).gesture==Gesture::None);
            CHECK(turn(32,interval).count==1);
            CHECK(turn(64,interval).count==std::min(limit,multiplier));
            CHECK(turn(96,interval).count==std::min(limit,multiplier));
            auto reverse=turn(56,15);
            CHECK(reverse.gesture==Gesture::Counter && reverse.count==1);
            CHECK(turn(24,40).count==limit);
            CHECK(turn(-8,200).count==1);
            dial.sample(0,0,false,t+1);
            CHECK(turn(0,5).gesture==Gesture::None && turn(32,10).count==1);
        }
    }
    for (int a=0;a<int(Action::Count);++a) {
        auto action=Action(a);
        Event event{Gesture::Clockwise,action,1,4};
        bool continuous=a==1 || a==2 || (a>=7 && a<=12);
        CHECK(event.scaled().count==(continuous ? 4 : 1));
        event.gesture=Gesture::Tap;
        CHECK(event.scaled().count==1);
    }
    s.menu=true;
    s.perApp=true;
    CHECK(Wire::decode(Wire::encode(s))==s);
    Menu::Model menu;
    Event spin{Gesture::Clockwise,Action::Louder,1,4};
    CHECK(menu.consume(s,spin).count==4);
    menu.consume(s,{Gesture::Tap});
    menu.consume(s,spin);
    CHECK(menu.view().index==1);
    menu.consume(s,spin);
    menu.consume(s,{Gesture::Tap});
    auto track=menu.consume(s,spin);
    CHECK(track.action==Action::Next && track.count==1);

    // Check delivery to the agent after mapping the active sector to scroll.
    s.layout.order[0]=Menu::Item::Vertical;
    static Menu::Model agent;
    static Settings config=s;
    static int steps=0;
    Sink sink;
    Capture capture(sink,s,[](Event raw) {
        auto event=Wire::readMotion(Wire::motion(raw));
        CHECK(event);
        steps=scrollCommand(config,agent.consume(config,*event)).steps;
        return true;
    });
    CHECK(capture.frame(3800,100,true,false,0) && capture.frame(0,0,false,false,1000));
    CHECK(capture.frame(x(0),y(0),true,false,1100));
    CHECK(capture.frame(x(32),y(32),true,false,1140) && steps==1);
    CHECK(capture.frame(x(64),y(64),true,false,1180) && steps==4 && !sink.presses);
    s.acceleration=5;
    CHECK(!s.valid());
    s.acceleration=0;
    CHECK(!s.valid());
}
