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
    void change(int goal,int before,bool force=false) {
        if (!force && goal==before) return;
        require(io.threshold()==before,"Порог изменён извне. Обновите страницу");
        io.writeThreshold(goal);
        io.settle();
        require(io.threshold()==goal,"Драйвер не подтвердил порог. Проверьте текущее значение");
    }
    void boot(bool resume=false) {
        Config c=io.load();
        if (!c.enabled) return;
        io.identify();
        for (int i=0;i<40 && !io.ready();++i) io.settle();
        require(io.ready(),"BAT0 не предоставила управление зарядкой за 10 секунд");
        io.settle();
        // /run is cleared by a reboot, but survives suspend and service restarts.
        change(io.isFull() ? 100 : c.limit,io.threshold(),resume);
    }
    void save(Config next,Config expected) {
        next.encode();
        require(io.load()==expected,"Настройка изменилась. Перечитайте её в KDE");
        bool full=io.isFull();
        if (!next.enabled) {
            io.store(next);
            io.markFull(false);
            return;
        }
        io.identify();
        int old=io.threshold();
        change(next.limit,old);
        try {
            io.markFull(false);
            io.store(next);
        } catch (...) {
            if (full) io.markFull(true);
            if (old!=next.limit && io.threshold()==next.limit) change(old,next.limit);
            throw;
        }
    }
    void temporary(bool full,Config expected) {
        auto c=io.load();
        require(c==expected,"Настройка изменилась. Перечитайте её в KDE");
        require(full || c.enabled,"Нет включённого порога для восстановления");
        io.identify();
        const int old=io.threshold();
        const bool previous=io.isFull();
        const bool temporary=full && c.enabled && c.limit!=100;
        // Mark before writing so even a process interruption cannot persist our 100%.
        if (temporary) io.markFull(true);
        try {
            change(full ? 100 : c.limit,old);
        } catch (...) {
            if (temporary && io.threshold()!=100) io.markFull(previous);
            throw;
        }
        if (!temporary) io.markFull(false);
    }
    // Called only for a write event, never for a startup or a device enumeration.
    void importWrite() {
        auto c=io.load();
        if (!c.enabled) return;
        io.identify();
        int value=io.threshold();
        if (value==100 && io.isFull()) return;
        Config next{true,value};
        next.encode();
        if (c!=next) {
            require(io.threshold()==value && io.load()==c,"Одновременная смена порога");
            io.store(next);
        }
        if (io.isFull()) io.markFull(false);
    }
};
}
