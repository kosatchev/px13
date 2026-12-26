// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "control.h"
#include "../../common/LogMarker.h"
#include <optional>

namespace battery {
// Parse all user-supplied values before taking locks or accessing BAT0.
enum class Action { boot, resume, save, full, restore, diagnostics };
struct Request {
    Action action;
    Config expected{},next{};
    std::optional<bool> logging{};
    int shown=-1;

    bool changesThreshold() const {
        return action==Action::full || action==Action::restore ||
               (action==Action::save && next.enabled);
    }
    static Request parse(int argc,char **argv) {
        require(argc>=2,"Нужна команда");
        const std::string_view cmd=argv[1];
        if (cmd=="boot" && argc==2) return {Action::boot};
        if (cmd=="resume" && argc==2) return {Action::resume};
        if (cmd=="diagnostics" && argc==3)
            return {Action::diagnostics,{},{},px13::loggingMode(argv[2])};
        Request r{Action::save};
        int pos=2;
        if (cmd=="full" || cmd=="restore") {
            r.action=cmd=="full" ? Action::full : Action::restore;
        } else {
            require(cmd=="save" || cmd=="save-with-logging","Неизвестное действие или аргумент");
            if (cmd=="save-with-logging") {
                require(pos<argc,"Не задан режим журнала");
                r.logging=px13::loggingMode(argv[pos++]);
            }
            require(pos<argc,"Не задан новый профиль");
            r.next=Config::parse(argv[pos++]);
        }
        require(pos<argc,"Не задан исходный профиль");
        r.expected=Config::parse(argv[pos++]);
        // Older KCMs send no live reading. They may only change a synchronized limit.
        if (pos<argc && r.changesThreshold()) r.shown=percent(argv[pos++]);
        require(pos==argc,"Лишние аргументы");
        return r;
    }
};
}
