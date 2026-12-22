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
        require(limit==80 || limit==85 || limit==100,"Выберите порог 80, 85 или 100%");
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

// A readback confirms the driver's cached value, not physical charge termination.
template<class IO> struct Controller {
    IO &io;
    void change(int goal,int before) {
        if (goal==before) return;
        require(io.threshold()==before,"Порог изменён извне. Обновите страницу");
        io.writeThreshold(goal);
        io.settle();
        require(io.threshold()==goal,"Драйвер не подтвердил порог. Проверьте текущее значение");
    }
    void boot() {
        Config c=io.load();
        if (!c.enabled) return;
        io.identify();
        for (int i=0;i<40 && !io.ready();++i) io.settle();
        require(io.ready(),"BAT0 не предоставила управление зарядкой за 10 секунд");
        io.settle();
        change(c.limit,io.threshold());
    }
    void save(Config next,Config expected) {
        next.encode();
        require(io.load()==expected,"Настройка изменилась. Перечитайте её в KDE");
        if (!next.enabled) {
            io.store(next);
            return;
        }
        io.identify();
        int old=io.threshold();
        change(next.limit,old);
        try {
            io.store(next);
        } catch (...) {
            // Only reverse our own write while the value still matches.
            if (old!=next.limit && io.threshold()==next.limit) change(old,next.limit);
            throw;
        }
    }
    void temporary(bool full,Config expected) {
        auto c=io.load();
        require(c==expected,"Настройка изменилась. Перечитайте её в KDE");
        require(full || c.enabled,"Нет включённого порога для восстановления");
        io.identify();
        change(full ? 100 : c.limit,io.threshold());
    }
};
}
