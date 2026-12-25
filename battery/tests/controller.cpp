#include "device.h"
#include <iostream>

using namespace battery;
#define CHECK(...) require((__VA_ARGS__), #__VA_ARGS__)
template<class F> void reject(F fn) {
    try {fn();} catch (const std::runtime_error &) {return;}
    throw std::logic_error("Ожидался отказ");
}
struct Fake {
    Config saved;
    bool full=false;
    bool isFull() const {return full;}
    void markFull(bool value) {full=value;}
    int now=100,writes=0,waits=0,reads=0,delay=0;
    bool broken=false,refuse=false,mismatch=false,storeFail=false,other=false,foreign=false;
    void identify() {require(!foreign,"DMI");}
    bool ready() {return waits>=delay;}
    void settle() {++waits;}
    int threshold() {++reads;return now;}
    Config load() {return broken ? Config::parse("on 0") : saved;}
    void store(Config c) {
        if (other) now=90;
        require(!storeFail,"Ошибка записи на диск");
        saved=c;
    }
    void writeThreshold(int v) {
        require(!refuse,"Нет доступа");
        ++writes;
        if (!mismatch) now=v;
    }
};
int main(){
    for (auto value:{"on 0","on 49","on 101","enabled 80","on 080","on 80 ","on 101","off -1","on 80\non 85",""})
        reject([&]{ Config::parse(value); });
    for (int n:{50,72,80,85,98,100}) {
        Config c{true,n};
        CHECK(Config::parse(c.encode())==c);
        Fake f;
        Controller<Fake> t{f};
        t.boot();
        CHECK(!f.writes && !f.reads);
        t.save(c,{});
        CHECK(f.now==n && f.saved==c);
        t.temporary(true,c);
        CHECK(f.now==100 && f.saved==c);
        t.temporary(false,c);
        CHECK(f.now==n);
        t.temporary(true,c);
        t.importWrite();
        CHECK(f.saved==c);
        f.now=80;
        t.boot(true);
        CHECK(f.now==100);
        f.full=false; // fresh /run on reboot
        f.delay=35;
        f.waits=0;
        t.boot();
        CHECK(f.now==n && f.waits>=36);
        int writes=f.writes;
        t.boot();
        t.save({false,n},c);
        t.boot();
        CHECK(f.writes==writes && f.now==n);
        reject([&]{t.temporary(false,f.saved);});
        reject([&]{t.save(c,c);});
        t.temporary(true,f.saved);
        CHECK(f.now==100 && !f.saved.enabled);
    }
    for (int external:{0,1,45,49}) {
        Fake device;
        device.saved={true,80};
        device.full=true;
        device.now=external;
        Controller<Fake> ctrl{device};
        ctrl.importWrite();
        CHECK(!device.full && device.saved.limit==80);
        device.full=true; // resume can win the race with the watcher
        ctrl.boot(true);
        CHECK(!device.full && !device.writes && device.now==external);
        device.now=85;
        ctrl.importWrite();
        CHECK(device.saved.limit==85);
    }
    Fake f;
    Controller<Fake> t{f};
    Config c{true,80};
    f.saved=c;
    f.broken=true;
    reject([&]{t.boot();});
    f.broken=false;
    f.foreign=true;
    reject([&]{t.boot();});
    f.foreign=false;
    f.delay=41;
    reject([&]{t.boot();});
    CHECK(f.waits==40 && !f.writes);
    f.delay=0;
    f.refuse=true;
    reject([&]{t.boot();});
    CHECK(!f.writes);
    f.refuse=false;
    f.mismatch=true;
    reject([&]{t.save({true,85},c);});
    CHECK(f.saved==c && f.now==100);
    f.mismatch=false;
    f.storeFail=true;
    reject([&]{t.save({true,85},c);});
    CHECK(f.now==100 && f.saved==c);
    f.other=true;
    reject([&]{t.save({true,85},c);});
    CHECK(f.now==90 && f.saved==c);
    std::cout<<"PASS boot, timeout, invalid config, 100%, restore, failure and rollback\n";
}
