#pragma once
#include "dial.h"
#include <algorithm>
#include <array>
#include <linux/input.h>

constexpr int mediaKey(Action a) {
    switch (a) {
    case Action::Louder: return KEY_VOLUMEUP;
    case Action::Quieter: return KEY_VOLUMEDOWN;
    case Action::Mute: return KEY_MUTE;
    case Action::Play: return KEY_PLAYPAUSE;
    case Action::Next: return KEY_NEXTSONG;
    case Action::Previous: return KEY_PREVIOUSSONG;
    case Action::Brighter: return KEY_BRIGHTNESSUP;
    case Action::Dimmer: return KEY_BRIGHTNESSDOWN;
    default: return 0;
    }
}

using Report = std::array<unsigned char,5>;
template<class Sink>
class Output {
    Sink &sink;
    bool lit=false;
    bool light(bool on) {
        // PixArt 093A:3034 feature 0x0d, as in asus-dialpad-driver v2.7.0.
        const bool first=sink.report(Report{13,20,3,static_cast<unsigned char>(on?96:97),173});
        if (!first && on) return false;
        return sink.report(Report{13,20,3,static_cast<unsigned char>(on),173}) && first;
    }
public:
    explicit Output(Sink &s):sink(s) {}
    bool illuminated() const { return lit; }
    bool send(Event e,bool illuminate) {
        if (illuminate!=lit) {
            if (illuminate) lit=true; // Attempt cleanup even after a partial "on" sequence.
            if (!light(illuminate)) return false;
            lit=illuminate;
        }
        int key=mediaKey(e.action);
        if (!key) return true;
        int n=(e.action==Action::Mute || e.action==Action::Play) ? 1 : std::min(e.count,4);
        for (int i=0;i<n;++i) if (!sink.press(key)) return false;
        return true;
    }
    bool stop() { return send({},false); }
};
