// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <optional>
#include <stdexcept>
#include <string>

namespace px {
inline void require(bool condition, const char *why) {
    if (!condition) throw std::runtime_error(why);
}
inline bool valid(int n) { return !n || (n>=600 && n<=2850 && n%50==0); }

struct Policy {
    bool enabled=false;
    std::array<int,3> caps{};
    int manual=0; // 0 follows the profile
    bool operator==(const Policy &) const = default;
    void validate() const {
        for (auto n:caps) require(valid(n),"Некорректный лимит профиля");
        require(valid(manual),"Некорректный ручной лимит");
    }
};
struct Config {
    Policy mains{false,{1500,2000,0}};
    Policy battery{};
    bool operator==(const Config &) const = default;
    const Policy &policy(bool ac) const { return ac ? mains : battery; }
    void validate() const { mains.validate(); battery.validate(); }
};
struct Input {
    bool ac=false;
    int profile=-1;
    bool safe=false;
    bool operator==(const Input &) const = default;
};
inline int target(const Config &c,Input in,int trial=0) {
    c.validate();
    require(valid(trial),"Недопустимый лимит пробы");
    if (!in.safe || in.profile<0 || in.profile>=3) return 0;
    if (trial) return trial;
    const auto &p=c.policy(in.ac);
    return p.enabled ? (p.manual ? p.manual : p.caps[in.profile]) : 0;
}
struct State {
    std::string mode;
    int low,high;
    bool operator==(const State &) const = default;
};
inline const State stock{"auto",600,2900};
enum Phase { starting, editing, active, resetting, automatic };
struct OwnershipLost : std::runtime_error { using std::runtime_error::runtime_error; };
struct TransientWrite : std::runtime_error { using std::runtime_error::runtime_error; };
struct Record {
    std::string id;
    int limit;
    Phase phase;
};

// At most one outstanding transaction. Never adopt another program's manual mode.
template<class IO> struct Control {
    IO &io;
    void release(bool monitor=false) {
        auto record=io.load();
        if (!record) return;
        auto r=*record;
        require(r.id==io.id() && valid(r.limit) && r.limit,"Неизвестный владелец лимита");
        auto s=io.state();
        if (s==stock) {
            io.clear();
            // Idle recovery accepts an already restored GPU. During a live
            // policy change only PX13's own reset may silently end ownership.
            if (monitor && (r.phase==active || r.phase==resetting))
                throw OwnershipLost("Стороннее управление вернуло GPU в auto");
            return;
        }
        require(r.phase>=starting && r.phase<=automatic,"Неизвестный этап транзакции");
        const State base{"manual",600,2900}, applied{"manual",600,r.limit};
        bool expected = (s==base && r.phase!=active) ||
                        (s==applied && r.phase!=starting && r.phase!=automatic);
        if (!expected) {
            io.clear();
            throw OwnershipLost("Параметры GPU изменены извне. Управление остановлено");
        }
        // Cancel pending OD edits even if the driver still shows the old ceiling.
        if (r.phase!=automatic && r.phase!=starting) {
            r.phase=resetting;
            io.save(r);
            require(io.state()==s,"Состояние изменилось перед восстановлением");
            io.od("r");
            io.od("c");
            require(io.state()==base,"Сброс границ не подтверждён");
        }
        r.phase=automatic;
        io.save(r);
        require(io.state()==base,"Нештатные границы перед auto");
        io.mode("auto");
        require(io.state()==stock,"Возврат auto не подтверждён");
        io.clear();
    }
    void set(int cap,bool expectedAC) {
        require(valid(cap),"Лимит вне диапазона");
        if (!cap || io.online()!=expectedAC) { release(true); return; }
        auto prev=io.load();
        if (prev && prev->phase==active) {
            const auto current=io.state();
            if (current==stock) {
                io.clear();
                throw OwnershipLost("Стороннее управление вернуло GPU в auto");
            }
            if (prev->limit==cap && prev->id==io.id() &&
                current==State{"manual",600,cap}) return;
        }
        release(true);
        if (io.state()!=stock) throw OwnershipLost("GPU уже управляется другой программой");
        Record r{io.id(),cap,starting};
        io.save(r);
        try {
            if (io.state()!=stock || io.online()!=expectedAC) {
                io.clear();
                throw std::runtime_error("Условия изменились перед записью");
            }
            io.mode("manual");
            require(io.state()==State{"manual",600,2900},"Режим manual не подтверждён");
            r.phase=editing;
            io.save(r);
            require(io.online()==expectedAC,"Источник питания изменился");
            io.od("s 1 "+std::to_string(cap));
            require(io.online()==expectedAC,"Источник питания изменился");
            io.od("c");
            require(io.state()==State{"manual",600,cap},"Лимит не подтверждён");
            r.phase=active;
            io.save(r);
            if (io.online()!=expectedAC) release();
        } catch (...) {
            release();
            throw;
        }
    }
};
}
