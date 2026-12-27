#pragma once
#include <QString>
#include <QByteArray>
#include <QMap>
#include <array>
#include <algorithm>
#include <optional>

namespace Menu {
enum class Item : unsigned char { Volume, Brightness, Tracks, Custom, Vertical, Horizontal, Windows, Desktops, First, Second, Back, Count };
struct Layout {
    std::array<Item,4> order{Item::Volume,Item::Brightness,Item::Tracks,Item::Custom};
    bool grouped=false;
    bool operator==(const Layout &) const = default;
    bool valid() const {
        unsigned seen=0;
        for (auto item:order) {
            if (item>=Item::First || (seen & (1u<<unsigned(item)))) return false;
            seen|=1u<<unsigned(item);
        }
        return true;
    }
    bool extended() const {
        for (auto item:order) if (item>Item::Custom) return true;
        return false;
    }
    int encode() const {
        if (extended()) {
            int value=0x20000 | (grouped ? 0x10000 : 0);
            for (int i=0;i<4;i++) value|=int(order[i])<<(4*i);
            return value;
        }
        int value=grouped ? 256 : 0;
        for (int i=0;i<4;i++) value|=int(order[i])<<(2*i);
        return value;
    }
    bool decode(int value) {
        const bool extra=value>=0x20000 && value<=0x3ffff;
        if (!extra && (value<0 || value>511)) return false;
        Layout next;
        next.grouped=value&(extra ? 0x10000 : 256);
        for (int i=0;i<4;i++) next.order[i]=Item((value>>((extra?4:2)*i))&(extra?15:3));
        if (extra!=next.extended()) return false;
        if (!next.valid()) return false;
        *this=next;
        return true;
    }
};
}

enum class Action {
    None, Louder, Quieter, Mute, Play, Next, Previous, Brighter, Dimmer,
    ScrollUp, ScrollDown, ScrollLeft, ScrollRight,
    NextWindow, PreviousWindow, NextDesktop, PreviousDesktop, Shortcut, Count
};
QString actionName(Action action);

// Numeric values are also used by previously installed session agents.
enum class ExitArea { Outside=0, Corner=1, Anywhere=2, GestureOnly=3, Count };
QString exitAreaName(ExitArea area);

struct Settings;
struct Profile {
    std::array<Action,4> actions;
    std::array<int,4> shortcuts;
    bool menu;
    bool operator==(const Profile &) const = default;
    static Profile from(const Settings &);
    void apply(Settings &) const;
    bool valid() const;
};
struct Settings {
    QMap<QString,Profile> apps;
    bool perApp=false; // Effective runtime configuration only.
    Settings forApp(const QString &id) const;
    uint requiredDevices() const;
    bool requiresDesktop() const;
    int acceleration=1;
    int step = 45, tapMs = 20, holdMs = 1000, idleSec = 30;
    int x = 524, y = 492, diameter = 905, center = 358;
    int longMs = 600, exitHoldMs = 1000;
    Action clockwise = Action::Louder, counter = Action::Quieter;
    Action tap = Action::Mute, longTap = Action::None;
    bool light = true, enabled = false, autoStart = false, swipeToActivate = false;
    ExitArea exitArea = ExitArea::GestureOnly;
    bool menu = false;
    Menu::Layout layout;
    int scrollStep=1;
    bool invertVertical=false,invertHorizontal=false;
    std::array<int,4> shortcuts{}; // User session only, never encoded in Wire::Profile.
    uint inputDevices() const { return (scrolls()?2u:0u) | (uses(Action::Shortcut)?1u:0u); }
    bool uses(Action a) const {
        if (!menu || std::find(layout.order.begin(),layout.order.end(),Menu::Item::Custom)!=layout.order.end())
            if (clockwise==a || counter==a) return true;
        return (!menu && exitArea!=ExitArea::Anywhere && tap==a) || (!holdForMenu() && longTap==a);
    }
    bool hasItem(Menu::Item i) const {
        return menu && std::find(layout.order.begin(),layout.order.end(),i)!=layout.order.end();
    }
    bool scrolls() const {
        return hasItem(Menu::Item::Vertical) || hasItem(Menu::Item::Horizontal) ||
               uses(Action::ScrollUp) || uses(Action::ScrollDown) || uses(Action::ScrollLeft) || uses(Action::ScrollRight);
    }
    bool switches() const {
        return hasItem(Menu::Item::Windows) || hasItem(Menu::Item::Desktops) ||
               uses(Action::NextWindow) || uses(Action::PreviousWindow) ||
               uses(Action::NextDesktop) || uses(Action::PreviousDesktop);
    }
    bool extended() const {
        return (menu && layout.extended()) || clockwise>=Action::ScrollUp || counter>=Action::ScrollUp ||
               tap>=Action::ScrollUp || longTap>=Action::ScrollUp;
    }
    bool relay() const { return perApp || menu || extended(); }
    bool holdForMenu() const { return menu && exitArea==ExitArea::Anywhere; }
    bool hasCenterHold() const { return holdForMenu() || longTap!=Action::None; }
    static constexpr int exitTapMaxMs = 300;
    int exitDelay() const {
        // A short tap must never double as a hold in gesture-only mode.
        return exitArea==ExitArea::GestureOnly ? qMax(exitHoldMs,exitTapMaxMs+1) : exitHoldMs;
    }
    bool operator==(const Settings &) const = default;
    bool valid() const;
    static Settings load(bool *damagedApps=nullptr,QByteArray *revision=nullptr);
    bool save(bool replaceDamaged=false,QByteArray *revision=nullptr,bool *conflict=nullptr) const;
};

QString deviceName();
QString devicePath();

enum class Gesture { None, Enabled, Disabled, Timeout, Clockwise, Counter, Tap, LongTap, MenuTimeout };
struct Event {
    Gesture gesture = Gesture::None;
    Action action = Action::None;
    int count = 1;
    int factor=1;
    Event scaled() const {
        Event result=*this;
        if ((gesture==Gesture::Clockwise || gesture==Gesture::Counter) && factor>1 && count<4 &&
            (action==Action::Louder || action==Action::Quieter ||
             (action>=Action::Brighter && action<=Action::ScrollRight)))
            result.count=std::min(4,count*factor);
        result.factor=1;
        return result;
    }
    QString text() const;
    int shortcut(const Settings &s) const {
        if (action!=Action::Shortcut) return 0;
        switch (gesture) {
        case Gesture::Clockwise: return s.shortcuts[0];
        case Gesture::Counter: return s.shortcuts[1];
        case Gesture::Tap: return s.shortcuts[2];
        case Gesture::LongTap: return s.shortcuts[3];
        default: return 0;
        }
    }
};

class Dial {
public:
    explicit Dial(Settings config) : s(config) {}
    Event sample(int x, int y, bool down, qint64 ms);
    bool active() const { return on; }
    bool awaitingSwipe(qint64 ms) const { return phase==Corner && s.swipeToActivate && !toggleReady(ms); }
    std::optional<qint64> idleDeadline() const {
        if (phase==Up && on && s.idleSec) return last+s.idleSec*1000;
        return {};
    }
    std::optional<qint64> lightDeadline(bool illuminated) const {
        // A hold previews the opposite state until lift. Keep an overdue
        // deadline until the indicator actually changes, then disarm it.
        if (s.light && canHold() && illuminated==on) return start+cornerDelay();
        return {};
    }
    bool indicator(qint64 ms) const {
        if (!s.light || (phase==Outside && s.exitArea==ExitArea::Outside)) return false;
        if (toggleReady(ms)) return !on;
        return on;
    }
    double holdProgress(qint64 ms) const;
    void changeProfile(const Settings &next) {
        s=next;
        if (phase!=Up) cancelTouch();
    }
    void cancelTouch() { phase = Ignore; }
private:
    Settings s;
    enum Phase { Up, Ignore, TapOnly, Outside, Corner, Center, Ring } phase = Up;
    bool on = false;
    enum class Swipe { Waiting, Moving, Ready } swipe = Swipe::Waiting;
    bool tapCandidate = false, inCorner = false;
    int cornerDelay() const { return on ? s.exitDelay() : s.holdMs; }
    bool canHold() const {
        return phase==Corner && inCorner && swipe==Swipe::Waiting && (on || !s.swipeToActivate);
    }
    bool toggleReady(qint64 ms) const {
        return (phase==Corner && swipe==Swipe::Ready) || (canHold() && ms-start>=cornerDelay());
    }
    int startX = 0, startY = 0;
    qint64 start = 0, last = 0;
    double angle = 0, remainder = 0;
    int direction=0;
    qint64 lastMove=0, lastStep=-1;
    double travel=0;
};
