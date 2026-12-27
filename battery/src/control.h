// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <charconv>
#include <stdexcept>
#include <string>
#include <string_view>

namespace battery {
inline void require(bool ok,const char *message) {
    if (!ok) throw std::runtime_error(message);
}

inline int percent(std::string_view text) {
    int n=-1;
    auto r=std::from_chars(text.data(),text.data()+text.size(),n);
    require(r.ec==std::errc{} && r.ptr==text.data()+text.size() && n>=0 && n<=100 &&
            std::to_string(n)==text,"Некорректное значение в процентах");
    return n;
}

struct Config {
    bool enabled=false;
    int limit=80;
    bool operator==(const Config &) const = default;
    std::string encode() const {
        require(limit>=50 && limit<=100,"Порог PX13 должен быть от 50 до 100%");
        return (enabled ? "on " : "off ")+std::to_string(limit);
    }
    static Config parse(std::string_view text) {
        auto sep=text.find(' ');
        require(sep!=text.npos,"Повреждена конфигурация зарядки");
        Config c{text.substr(0,sep)=="on",percent(text.substr(sep+1))};
        require(text==c.encode(),"Повреждена конфигурация зарядки");
        return c;
    }
};

// The persistent profile and a confirmed temporary override are distinct.
// Comparing two percentages alone cannot tell whether restore has work to do.
struct ChargeTarget {
    Config saved;
    bool temporary;
    int expected() const { return temporary ? 100 : saved.limit; }
    bool aligned(int current) const { return !saved.enabled || current==expected(); }
    bool canStartFull(int current) const {
        return current>=0 && current<100 && aligned(current);
    }
    bool canRestore(int current) const {
        return current>=0 && saved.enabled && (temporary || current!=saved.limit);
    }
};

// The helper's guard belongs to a notification, not to the next successful
// read. Claim it under the controller lock before BAT0 can fail a read.
// A retry keeps the same notice. Later notifications get a new one.
struct WriteNotice {
    int savedGoal=0;
    bool temporary=false;
    bool claimed=false;
    // A modification followed our own completion marker in the same read.
    // Consume our guard, but do not assign it to the latest value.
    bool superseded=false;
    template<class IO> void claim(IO &io) {
        if (claimed) return;
        if (const int goal=io.pendingSave()) {
            savedGoal=goal;
            io.stageSave(0);
        }
        if (io.pending()) {
            temporary=true;
            io.clearPendingFull();
        }
        claimed=true;
    }
};
enum class ImportResult { processed, ambiguous, retry };

// All mutations, including adoption of external writes, share a process lock.
template<class IO> struct Controller {
    IO &io;
    static void quiet(const char *,...) {}
    void (*log)(const char *,...) __attribute__((format(printf,1,2))) = quiet;
    enum class Intent { normal, temporaryFull, permanent };
    void change(int goal,int before,bool force=false,Intent intent=Intent::normal) {
        log("stage=change before=%d target=%d action=%s",before,goal,
            !force && goal==before ? "unchanged" : "write");
        if (!force && goal==before) return;
        // Prepare the watcher's import guard before the last BAT0 read. A
        // different client can finish a write while we are staging the file.
        const int previous=intent==Intent::permanent ? io.pendingSave() : 0;
        const bool prepare=intent==Intent::temporaryFull && !io.pending();
        if (prepare) io.prepareFull();
        if (intent==Intent::permanent) io.stageSave(goal);
        bool attempted=false;
        try {
            require(io.threshold()==before,"Порог изменён извне. Обновите страницу");
            attempted=true;
            io.writeThreshold(goal);
            io.settle();
            const int actual=io.threshold();
            log("stage=readback target=%d BAT0=%d",goal,actual);
            require(actual==goal,"Драйвер не подтвердил порог. Проверьте текущее значение");
        } catch (...) {
            if (intent==Intent::normal) throw;
            // Before the write, even a matching goal is external. After a
            // write with lost readback keep the guard until the event arrives.
            bool discard=!attempted;
            if (attempted) {
                try { discard=io.threshold()!=goal; } catch (...) {}
            }
            if (discard) {
                if (prepare) io.clearPendingFull();
                if (intent==Intent::permanent) io.stageSave(previous);
            } else if (intent==Intent::permanent) {
                log("stage=save action=unconfirmed target=%d",goal);
                throw std::runtime_error("Порог мог измениться в BAT0. Профиль не сохранён. Проверьте текущий порог");
            } else log("stage=temporary action=unconfirmed");
            throw;
        }
    }
    // A lower external limit cannot be stored in this UI. Do not silently
    // replace it on wake, even if the resume hook runs before inotify.
    bool externalLimit(int value) {
        if (value>=50) return false;
        require(io.threshold()==value,"Порог изменён извне. Обновите страницу");
        if (io.isFull() || io.pending()) io.markFull(false);
        log("stage=conflict BAT0=%d action=external-out-of-range",value);
        return true;
    }
    // The attribute can exist before present, type and the first valid
    // readback are available. Retry only the initial read, never a write.
    int waitReady() {
        for (int i=0;;++i) {
            try { return io.threshold(); }
            catch (const std::runtime_error &) {
                if (i==40) throw;
                io.settle();
            }
        }
    }
    void boot(bool resume=false,int observed=-1,bool continuous=true) {
        Config c=io.load();
        log("stage=config enabled=%d saved=%d",int(c.enabled),c.limit);
        if (!c.enabled) return;
        io.identify();
        if (observed<0) observed=waitReady();
        io.settle();
        // /run is cleared by a reboot, but survives suspend and service restarts.
        const int current=io.threshold();
        if (observed!=current) {
            log("stage=conflict BAT0=%d action=changed-during-%s",current,resume ? "resume" : "boot");
            return;
        }
        if (externalLimit(current)) return;
        const ChargeTarget target{c,io.isFull()};
        if (resume && !continuous && !target.aligned(current)) {
            log("stage=conflict BAT0=%d action=skip-watch-gap",current);
            return;
        }
        log("stage=restore temporary_full=%d",int(target.temporary));
        change(target.expected(),current,resume);
        if (!target.temporary && io.pending()) io.markFull(false);
        io.stageSave(0);
    }
    int currentThreshold(int observed) {
        io.identify();
        const int current=io.threshold();
        require(observed<0 || current==observed,"Порог изменён извне. Обновите страницу");
        return current;
    }
    void save(Config next,Config expected,int observed=-1) {
        next.encode();
        require(io.load()==expected,"Настройка изменилась. Перечитайте её в KDE");
        log("stage=save enabled=%d saved=%d requested=%d",int(next.enabled),expected.limit,next.limit);
        bool full=io.isFull();
        if (!next.enabled) {
            io.stageSave(0);
            io.store(next);
            io.markFull(false);
            return;
        }
        const int old=currentThreshold(observed);
        change(next.limit,old,false,expected.enabled ? Intent::permanent : Intent::normal);
        try {
            io.markFull(false);
            io.store(next);
        } catch (...) {
            if (full) io.markFull(true);
            if (old!=next.limit && io.threshold()==next.limit) change(old,next.limit);
            io.stageSave(0);
            throw;
        }
        io.stageSave(0);
    }
    void temporary(bool full,Config expected,int observed=-1) {
        auto c=io.load();
        require(c==expected,"Настройка изменилась. Перечитайте её в KDE");
        log("stage=temporary saved=%d full=%d",c.limit,int(full));
        require(full || c.enabled,"Нет включённого порога для восстановления");
        const int old=currentThreshold(observed);
        const bool temporary=full && c.enabled && c.limit!=100;
        // Pending protects against importing our own write after interruption.
        // It never authorizes writing 100% on the next wake.
        change(full ? 100 : c.limit,old,false,temporary ? Intent::temporaryFull : Intent::normal);
        io.markFull(temporary);
        io.stageSave(0);
    }
    // Called only for a write event, never for a startup or a device enumeration.
    ImportResult importWrite(WriteNotice &notice) {
        notice.claim(io);
        auto c=io.load();
        if (!c.enabled) return ImportResult::processed;
        io.identify();
        int value=io.threshold();
        if (externalLimit(value)) return ImportResult::processed;
        if (!notice.superseded && (value==notice.savedGoal || (value==100 && notice.temporary))) {
            // inotify can coalesce identical writes. Preserve both the
            // saved profile and the live threshold until a separate event.
            require(io.threshold()==value,"Одновременная смена порога");
            log("stage=watch saved=%d BAT0=%d action=skip-unconfirmed-%s",c.limit,value,
                value==notice.savedGoal ? "save" : "full");
            return ImportResult::ambiguous;
        }
        if (value==100 && io.isFull()) {
            log("stage=watch saved=%d BAT0=100 action=keep-temporary",c.limit);
            return ImportResult::processed;
        }
        Config next{true,value};
        next.encode();
        if (c!=next) {
            require(io.threshold()==value && io.load()==c,"Одновременная смена порога");
            io.store(next);
            log("stage=watch saved=%d BAT0=%d action=imported",c.limit,value);
        } else {
            log("stage=watch saved=%d BAT0=%d action=unchanged",c.limit,value);
        }
        if (io.isFull() || io.pending()) io.markFull(false);
        return ImportResult::processed;
    }
    ImportResult importWrite() {
        WriteNotice notice;
        return importWrite(notice);
    }
};
}
