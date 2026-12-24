#pragma once
#include <QString>
#include <array>

namespace Menu {
enum class Item : unsigned char { Volume, Brightness, Tracks, Custom, First, Second, Back, Count };
struct Layout {
    std::array<Item,4> order{Item::Volume,Item::Brightness,Item::Tracks,Item::Custom};
    bool grouped=false;
    bool operator==(const Layout &) const = default;
    bool valid() const {
        unsigned seen=0;
        for (auto item:order) {
            if (item>Item::Custom) return false;
            seen|=1u<<unsigned(item);
        }
        return seen==15;
    }
    int encode() const {
        int value=grouped ? 256 : 0;
        for (int i=0;i<4;i++) value|=int(order[i])<<(2*i);
        return value;
    }
    bool decode(int value) {
        if (value<0 || value>511) return false;
        Layout next;
        next.grouped=value&256;
        for (int i=0;i<4;i++) next.order[i]=Item((value>>(2*i))&3);
        if (!next.valid()) return false;
        *this=next;
        return true;
    }
};
}

enum class Action {
    None, Louder, Quieter, Mute, Play, Next, Previous, Brighter, Dimmer, Count
};
QString actionName(Action action);

// Numeric values are also used by previously installed session agents.
enum class ExitArea { Outside=0, Corner=1, Anywhere=2, GestureOnly=3, Count };
QString exitAreaName(ExitArea area);

struct Settings {
    int step = 45, tapMs = 20, holdMs = 1000, idleSec = 30;
    int x = 524, y = 492, diameter = 905, center = 358;
    int longMs = 600, exitHoldMs = 1000;
    Action clockwise = Action::Louder, counter = Action::Quieter;
    Action tap = Action::Mute, longTap = Action::None;
    bool light = true, enabled = false, autoStart = false, swipeToActivate = false;
    ExitArea exitArea = ExitArea::GestureOnly;
    bool menu = false;
    Menu::Layout layout;
    bool holdForMenu() const { return menu && exitArea==ExitArea::Anywhere; }
    bool hasCenterHold() const { return holdForMenu() || longTap!=Action::None; }
    static constexpr int exitTapMaxMs = 300;
    int exitDelay() const {
        // A short tap must never double as a hold in gesture-only mode.
        return exitArea==ExitArea::GestureOnly ? qMax(exitHoldMs,exitTapMaxMs+1) : exitHoldMs;
    }
    bool operator==(const Settings &) const = default;
    bool valid() const;
    static Settings load();
    bool save() const;
};

QString deviceName();
QString devicePath();

enum class Gesture { None, Enabled, Disabled, Timeout, Clockwise, Counter, Tap, LongTap, MenuTimeout };
struct Event {
    Gesture gesture = Gesture::None;
    Action action = Action::None;
    int count = 1;
    QString text() const;
};

class Dial {
public:
    explicit Dial(Settings config) : s(config) {}
    Event sample(int x, int y, bool down, qint64 ms);
    bool active() const { return on; }
    bool awaitingSwipe(qint64 ms) const { return phase==Corner && s.swipeToActivate && !toggleReady(ms); }
    qint64 nextTick(qint64 ms,qint64 deadline) const {
        if (s.light && canHold() && start+cornerDelay()>ms)
            return qMin(deadline,start+cornerDelay());
        if (phase==Up && on && s.idleSec)
            return qMin(deadline,last+s.idleSec*1000);
        return deadline;
    }
    bool indicator(qint64 ms) const {
        if (!s.light || (phase==Outside && s.exitArea==ExitArea::Outside)) return false;
        if (toggleReady(ms)) return !on;
        return on;
    }
    double holdProgress(qint64 ms) const;
    void cancelTouch() { phase = Ignore; }
private:
    Settings s;
    enum Phase { Up, Ignore, Outside, Corner, Center, Ring } phase = Up;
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
};
