#pragma once
#include "dial.h"
#include <algorithm>

// Both ends consume the same gesture stream. Only Capture owns an output sink.
namespace Menu {
struct View {
    std::array<Item,4> items=Layout{}.order;
    int size=4, index=0;
    Item current() const { return items[index]; }
};
constexpr int timeoutMs=4000;
inline bool input(Gesture g) {
    return g==Gesture::Tap || g==Gesture::LongTap || g==Gesture::Clockwise || g==Gesture::Counter;
}
inline View root(const Layout &layout) {
    if (layout.grouped) return {{Item::First,Item::Second},2,0};
    return {layout.order,4,0};
}
class Model {
    bool open=false;
    View list;
    Item selected=Item::Count;
    void choose(const Layout &layout) {
        const auto item=list.current();
        if (item==Item::First || item==Item::Second) {
            const int pos=item==Item::First ? 0 : 2;
            list={{layout.order[pos],layout.order[pos+1],Item::Back},3,0};
            if (selected==list.items[1]) list.index=1;
        } else if (item==Item::Back) {
            const bool second=list.items[0]==layout.order[2];
            list=root(layout);
            list.index=int(second);
        } else {
            selected=item;
            open=false;
        }
    }
public:
    bool visible() const { return open; }
    View view() const { return list; }
    void reset() { *this=Model{}; }
    // Preserve the last confirmed selection, never an unconfirmed highlight.
    int focusChanged(const Settings &s,bool sameProfile) {
        const auto &order=s.layout.order;
        auto it=std::find(order.begin(),order.end(),selected);
        const int index=sameProfile && s.menu && it!=order.end() ? int(it-order.begin()) : 0;
        restore(s,index);
        return index;
    }
    void restore(const Settings &s,int index) {
        reset();
        if (s.menu && index>=0 && index<4) selected=s.layout.order[index];
    }
    Event consume(const Settings &s,Event e) {
        if (e.gesture==Gesture::Tap) e.action=s.tap;
        if (e.gesture==Gesture::LongTap) e.action=s.longTap;
        if (e.gesture==Gesture::Clockwise) e.action=s.clockwise;
        if (e.gesture==Gesture::Counter) e.action=s.counter;
        if (!s.menu) return e;
        if (e.gesture==Gesture::MenuTimeout) {open=false;return {};}
        if (!input(e.gesture)) return e;
        if (selected==Item::Count) selected=s.layout.order[0];
        if (e.gesture==Gesture::LongTap && !s.holdForMenu()) {
            if (open) open=false;
            else return {e.gesture,s.longTap};
            return {};
        }
        if (e.gesture==Gesture::Tap || e.gesture==Gesture::LongTap) {
            if (open) choose(s.layout);
            else {
                open=true;
                list=root(s.layout);
                const auto &order=s.layout.order;
                const int pos=int(std::find(order.begin(),order.end(),selected)-order.begin());
                list.index=s.layout.grouped ? pos/2 : pos;
            }
            return {};
        }
        const bool right=e.gesture==Gesture::Clockwise;
        if (open) {
            list.index=(list.index+(right ? 1 : -1)*(e.count%list.size)+list.size)%list.size;
            return {};
        }
        switch (selected) {
        case Item::Volume: e.action=right ? Action::Louder : Action::Quieter; break;
        case Item::Brightness: e.action=right ? Action::Brighter : Action::Dimmer; break;
        case Item::Tracks: e.action=right ? Action::Next : Action::Previous; break;
        case Item::Vertical: e.action=right ? Action::ScrollDown : Action::ScrollUp; break;
        case Item::Horizontal: e.action=right ? Action::ScrollRight : Action::ScrollLeft; break;
        case Item::Windows: e.action=right ? Action::NextWindow : Action::PreviousWindow; break;
        case Item::Desktops: e.action=right ? Action::NextDesktop : Action::PreviousDesktop; break;
        case Item::Custom: e.action=right ? s.clockwise : s.counter; break;
        default: return {};
        }
        return e.scaled();
    }
};
}
