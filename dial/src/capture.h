#pragma once
#include "output.h"
#include "menu.h"

// Grab only after the activating finger has lifted. Never give the compositor
// the second half of a touch that started while the dial was active.
template<class Sink>
class Capture {
    Sink &sink;
    Output<Sink> output;
    Settings settings;
    Dial dial;
    Menu::Model menu;
    bool (*relay)(Event);
    qint64 menuDeadline=0;
    bool expireMenu(qint64 ms) {
        if (!menu.visible() || ms<menuDeadline) return true;
        const Event timeout{Gesture::MenuTimeout};
        menu.consume(settings,timeout);
        return relay && relay(timeout);
    }
    bool grabbed=false, discarding=false, down=false;
    int lastX=0,lastY=0;
    qint64 lastFrame=0;
    // Both poll and tick must use the same set of serviceable deadlines.
    // Discarded contacts keep the grab until lift or a lost-frame timeout.
    struct Timers {
        std::optional<qint64> menu,release,idle,light;
    };
    Timers timers() const {
        Timers t;
        if (menu.visible()) t.menu=menuDeadline;
        if (!down && !discarding) {
            if (grabbed) t.idle=dial.idleDeadline();
        } else {
            if (grabbed || down) t.release=lastFrame+10000;
            if (!discarding) t.light=dial.lightDeadline(output.illuminated());
        }
        return t;
    }
public:
    Capture(Sink &io, Settings s,bool (*send)(Event)=nullptr):
        sink(io),output(io),settings(s),dial(s),relay(send) {}
    bool active() const { return grabbed; }
    int waitMs(qint64 ms,qint64 checked) const {
        auto deadline=checked+((grabbed || down) ? 500 : 30000);
        const auto t=timers();
        for (auto at:{t.menu,t.release,t.idle,t.light})
            if (at) deadline=qMin(deadline,*at);
        return int(qMax<qint64>(0,deadline-ms));
    }
    bool stop() {
        bool ok=true;
        if (grabbed) {
            ok=sink.grab(false);
            if (ok) grabbed=false;
        }
        dial=Dial(settings);
        menu.reset();
        return output.stop() && ok;
    }
    void changeProfile(const Settings &next,int index=0) {
        menu.restore(next,index);
        settings=next;
        dial.changeProfile(next);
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
        const auto t=timers();
        if (t.menu && !expireMenu(ms)) return false;
        if (t.release && ms>=*t.release) {
            // End the fast session checks even if no lift ever arrives.
            // Still ignore the rest of this stroke until an actual lift.
            down=false;
            discarding=true;
            return stop();
        }
        if (t.idle && ms>=*t.idle) return stop();
        if (down && !discarding) return output.send({},dial.indicator(ms));
        return true;
    }
    bool frame(int x,int y,bool touching,bool extra,qint64 ms) {
        if (!expireMenu(ms)) return false;
        // A release frame can clear ABS_X/Y. Use the last real contact.
        if (touching) {lastX=x;lastY=y;}
        else if (down) {x=lastX;y=lastY;}
        down=touching;
        lastFrame=ms;
        if (extra) discarding=true;
        auto event=discarding ? Event{} : dial.sample(x,y,touching,ms);
        // A queued first frame can reach the idle deadline before tick().
        // This contact still started under our grab.
        if (touching && event.gesture==Gesture::Timeout) discarding=true;
        if (discarding) {
            // Extinguish the ring immediately, but keep the grab until lift.
            if (touching || extra) return output.stop();
            discarding=false;
            return stop();
        }
        if (event.gesture==Gesture::Enabled) {
            if (!sink.grab(true)) return false;
            grabbed=true;
        }
        if (grabbed && !dial.active()) return stop();
        if (settings.relay() && Menu::input(event.gesture)) {
            auto raw=event;
            event=menu.consume(settings,event);
            // Navigation uses the original step count. The agent gets the
            // already scaled count for a continuous action such as scroll.
            if (event.gesture!=Gesture::None) raw.count=event.count;
            if (!relay || !relay(raw)) return false;
            if (menu.visible()) menuDeadline=ms+Menu::timeoutMs;
        }
        return output.send(event,dial.indicator(ms));
    }
};
