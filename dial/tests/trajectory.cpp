// Compile against both 0.3.7 and the current dial to compare direct gestures.
#include "dial.h"
#include <cmath>
#include <cstdio>
#include <numbers>
int main() {
    for (int step:{5,15,30,45,90,180}) {
        Settings s;
        s.step=step;
        s.exitArea=ExitArea::Outside;
        Dial dial(s);
        dial.sample(3800,100,true,0);
        if (dial.sample(3800,100,false,1000).gesture!=Gesture::Enabled || !dial.active()) return 1;
        int ms=1100;
        for (int interval:{4,8,17,50,175}) {
            for (int i=0;i<720;++i) {
                double angle=(i<360 ? i : 720-i)*7*std::numbers::pi/180;
                auto e=dial.sample(s.x+std::lround(300*std::cos(angle)),s.y+std::lround(300*std::sin(angle)),true,ms);
                std::printf("%d %d %d\n",int(e.gesture),int(e.action),e.count);
                ms+=interval;
            }
            dial.sample(0,0,false,ms++);
        }
    }
}
