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
        require(io.threshold()==before,"Порог изменён извне. Обновите страницу");
        // Only a verified write may enable reapplication after sleep.
        if (intent==Intent::temporaryFull) io.prepareFull();
        if (intent==Intent::permanent) io.stageSave(goal);
        io.writeThreshold(goal);
        io.settle();
        const int actual=io.threshold();
        log("stage=readback target=%d BAT0=%d",goal,actual);
        require(actual==goal,"Драйвер не подтвердил порог. Проверьте текущее значение");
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
    void waitReady() {
        for (int i=0;i<40 && !io.ready();++i) io.settle();
        require(io.ready(),"BAT0 не предоставила управление зарядкой за 10 секунд");
    }
    void boot(bool resume=false,int observed=-1,bool continuous=true) {
        Config c=io.load();
        log("stage=config enabled=%d saved=%d",int(c.enabled),c.limit);
        if (!c.enabled) return;
        io.identify();
        if (observed<0) waitReady();
        io.settle();
        // /run is cleared by a reboot, but survives suspend and service restarts.
        const int current=io.threshold();
        if (observed>=0 && observed!=current) {
            log("stage=conflict BAT0=%d action=changed-during-resume",current);
            return;
        }
        if (externalLimit(current)) return;
        const bool full=io.isFull();
        if (resume && !continuous && current!=(full ? 100 : c.limit)) {
            log("stage=conflict BAT0=%d action=skip-watch-gap",current);
            return;
        }
        log("stage=restore temporary_full=%d",int(full));
        change(full ? 100 : c.limit,current,resume);
        if (!full && io.pending()) io.markFull(false);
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
        // The helper and the watcher are separate processes. Record the
        // goal before writing so even a lost readback cannot be imported.
        try {
            change(next.limit,old,false,expected.enabled ? Intent::permanent : Intent::normal);
        } catch (...) {
            if (!io.pendingSave()) throw;
            bool unchanged=false;
            try { unchanged=io.threshold()!=next.limit; } catch (...) {}
            if (unchanged) {
                io.stageSave(0);
                throw;
            }
            log("stage=save action=unconfirmed target=%d",next.limit);
            throw std::runtime_error("Порог мог измениться в BAT0. Профиль не сохранён. Проверьте текущий порог");
        }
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
        try {
            change(full ? 100 : c.limit,old,false,temporary ? Intent::temporaryFull : Intent::normal);
        } catch (...) {
            // A confirmed refusal must not suppress a later explicit KDE 100%.
            // If readback is unavailable, retain only the import guard.
            try {
                if (temporary && io.pending() && io.threshold()!=100) io.markFull(false);
            } catch (...) { log("stage=temporary action=unconfirmed"); }
            throw;
        }
        io.markFull(temporary);
        io.stageSave(0);
    }
    // Called only for a write event, never for a startup or a device enumeration.
    void importWrite() {
        auto c=io.load();
        if (!c.enabled) return;
        io.identify();
        int value=io.threshold();
        if (const int goal=io.pendingSave()) {
            // Consume exactly one event. Later KDE writes, even of the
            // same value, are independent. Never suppress a different goal.
            if (value==goal) {
                require(io.threshold()==value,"Одновременная смена порога");
                io.stageSave(0);
                log("stage=watch saved=%d BAT0=%d action=skip-unconfirmed-save",c.limit,value);
                return;
            }
            io.stageSave(0);
        }
        if (externalLimit(value)) return;
        if (value==100 && (io.isFull() || io.pending())) {
            log("stage=watch saved=%d BAT0=100 action=keep-temporary",c.limit);
            return;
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
    }
};
}
