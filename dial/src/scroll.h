#pragma once
#include "dial.h"

struct Scroll {
    uint axis;
    int steps;
};
inline Scroll scrollCommand(const Settings &s,Event event) {
    const auto a=event.action;
    if (a<Action::ScrollUp || a>Action::ScrollRight || event.count<1) return {};
    const bool horizontal=a==Action::ScrollLeft || a==Action::ScrollRight;
    const bool reverse=horizontal ? s.invertHorizontal : s.invertVertical;
    const int sign=(a==Action::ScrollUp || a==Action::ScrollLeft) != reverse ? -1 : 1;
    return {uint(horizontal),sign*std::min(4,s.scrollStep*std::min(event.count,4))};
}
