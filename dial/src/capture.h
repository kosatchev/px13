#pragma once
#include "output.h"

// Grab only after the activating finger has lifted. Never give the compositor
// the second half of a touch that started while the dial was active.
template<class Sink>
class Capture {
    Sink &sink;
    Output<Sink> output;
    Settings settings;
    Dial dial;
    bool grabbed=false, discarding=false, down=false;
    int lastX=0,lastY=0;
    qint64 lastFrame=0;
public:
    Capture(Sink &io, Settings s):sink(io),output(io),settings(s),dial(s) {}
    bool active() const { return grabbed; }
    int waitMs(qint64 ms,qint64 checked) const {
        auto deadline=checked+((grabbed || down) ? 500 : 30000);
        if (down && !(discarding && !grabbed)) deadline=qMin(deadline,lastFrame+10000);
        return int(qMax<qint64>(0,dial.nextTick(ms,deadline)-ms));
    }
    bool stop() {
        bool ok=true;
        if (grabbed) {
            ok=sink.grab(false);
            if (ok) grabbed=false;
        }
        dial=Dial(settings);
        return output.stop() && ok;
    }
    bool configure(Settings s) {
        settings=s;
        if (down) {
            discarding=true;
            dial.cancelTouch();
            return output.stop();
        }
        return stop();
    }
    bool tick(qint64 ms) {
        if (down) {
            if (discarding && !grabbed) return true;
            if (ms-lastFrame<10000) return discarding || output.send({},dial.indicator(ms));
            discarding=true;
            return stop();
        }
        if (grabbed && dial.sample(0,0,false,ms).gesture==Gesture::Timeout) return stop();
        return true;
    }
    bool frame(int x,int y,bool touching,bool extra,qint64 ms) {
        // A release frame can clear ABS_X/Y. Use the last real contact.
        if (touching) {lastX=x;lastY=y;}
        else if (down) {x=lastX;y=lastY;}
        down=touching;
        lastFrame=ms;
        if (extra) discarding=true;
        if (discarding) {
            // Extinguish the ring immediately, but keep the grab until lift.
            if (touching || extra) return output.stop();
            discarding=false;
            return stop();
        }
        auto event=dial.sample(x,y,touching,ms);
        if (event.gesture==Gesture::Enabled) {
            if (!sink.grab(true)) return false;
            grabbed=true;
        }
        if (grabbed && !dial.active()) return stop();
        return output.send(event,dial.indicator(ms));
    }
};
