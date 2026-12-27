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
    int staged=0;
    int pendingSave() const {return staged;}
    void stageSave(int n) {staged=n;}
    bool preparing=false;
    bool pending() const {return preparing;}
    void prepareFull() {preparing=true;}
    void clearPendingFull() {preparing=false;}
    bool isFull() const {return full;}
    void markFull(bool value) {preparing=false;full=value;}
    int now=100,writes=0,waits=0,reads=0,delay=0;
    bool broken=false,refuse=false,mismatch=false,storeFail=false,other=false,foreign=false;
    void identify() {require(!foreign,"DMI");}
    void settle() {++waits;}
    int threshold() {++reads;require(waits>=delay,"BAT0 unavailable");return now;}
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
struct Outage : Fake {
    int failRead=0;
    int threshold() {
        if (failRead && reads+1>=failRead) throw std::runtime_error("BAT0 unavailable");
        return Fake::threshold();
    }
};
struct ConcurrentWrite : Fake {
    int external=85;
    void stageSave(int goal) {
        Fake::stageSave(goal);
        if (goal) now=external;
    }
    void prepareFull() {Fake::prepareFull(); now=external;}
};
int main(){
    // An import retry can outlive the caller's timeout. Its eventual
    // acknowledgement must not satisfy the next request.
    {
        char path[]="sync-ticket.XXXXXX";
        const int fd=mkstemp(path);
        CHECK(fd>=0 && unlink(path)==0);
        CHECK(SyncTicket::issue(fd));
        auto expired=SyncTicket::read(fd);
        for (bool continuous:{false,true}) {
            CHECK(SyncTicket::issue(fd));
            const auto current=SyncTicket::read(fd);
            CHECK(current && current!=expired);
            SyncTicket::acknowledge(fd,expired,!continuous);
            CHECK(lseek(fd,0,SEEK_END)==SyncTicket::pending);
            SyncTicket::acknowledge(fd,current,continuous);
            CHECK(lseek(fd,0,SEEK_END)==(continuous ? SyncTicket::confirmed : SyncTicket::gap));
            expired=current;
        }
        CHECK(close(fd)==0);
    }
    for (bool resume:{false,true}) for (int delay:{0,3,40,41}) {
        Fake bat;
        bat.saved={true,80};
        bat.delay=delay;
        Controller<Fake> ctrl{bat};
        auto restore=[&]{ctrl.boot(resume,resume ? ctrl.waitReady() : -1);};
        if (delay>40) {
            reject(restore);
            CHECK(!bat.writes && bat.waits==40 && bat.now==100);
        } else {
            restore();
            CHECK(bat.writes==1 && bat.now==80 && bat.waits==delay+2);
        }
    }
    {
        struct Changed : Fake {
            void settle() {Fake::settle();now=85;}
        } bat;
        bat.saved={true,80};
        Controller<Changed>{bat}.boot();
        CHECK(!bat.writes && bat.now==85);
    }
    {
        Fake bat;
        bat.saved={true,80};
        bat.full=true;
        bat.now=80;
        Controller<Fake> ctrl{bat};
        ctrl.boot(true,80,false);
        CHECK(bat.full && !bat.writes);
        ctrl.temporary(false,bat.saved,80);
        CHECK(!bat.full && !bat.writes && bat.saved.limit==80);
    }
    // Retry an unreadable event, then deliver an independent notification
    // either before or after a successful read of the original event.
    for (bool full:{false,true}) for (bool early:{false,true})
    for (int failures:{1,2,4,5}) for (int external:{85,full ? 100 : 90}) {
        Outage device;
        device.saved={true,80};
        device.now=full ? 100 : 90;
        if (full) device.prepareFull();
        else device.stageSave(90);
        Controller<Outage> ctrl{device};
        WriteNotice first;
        device.failRead=1;
        for (int i=0;i<failures;++i) reject([&]{ctrl.importWrite(first);});
        CHECK(!device.pending() && !device.pendingSave() && !device.writes);
        device.failRead=0;
        if (!early) {
            CHECK(ctrl.importWrite(first)==ImportResult::ambiguous);
            CHECK(device.saved.limit==80 && !device.full);
        }
        device.now=external;
        CHECK(ctrl.importWrite()==ImportResult::processed);
        CHECK(device.saved.limit==external && !device.full && !device.writes);
    }
    // The other writer is independent of our lock and may run during fsync.
    // Even an identical goal must be attributed to the actual writer.
    for (bool full:{false,true}) for (int external:{85,full ? 100 : 90}) {
        ConcurrentWrite bat;
        bat.external=external;
        bat.saved={true,80};
        bat.now=80;
        Controller<ConcurrentWrite> ctrl{bat};
        reject([&]{
            if (full) ctrl.temporary(true,bat.saved,80);
            else ctrl.save({true,90},bat.saved,80);
        });
        CHECK(!bat.writes && !bat.full && !bat.pending() && !bat.pendingSave());
        CHECK(bat.now==external && bat.saved.limit==80);
        ctrl.importWrite();
        CHECK(bat.saved.limit==external);
    }
    for (int goal:{90,100}) {
        Outage device;
        device.saved={true,80};
        device.now=80;
        device.failRead=3; // The write succeeds, but readback is unavailable.
        Controller<Outage> ctrl{device};
        reject([&]{ctrl.save({true,goal},device.saved);});
        CHECK(device.now==goal && device.saved.limit==80);
        device.failRead=0;
        ctrl.importWrite();
        CHECK(device.saved.limit==80);
        // A subsequent, explicit external write of the same value still wins.
        ctrl.importWrite();
        CHECK(device.saved.limit==goal);
    }
    for (int failRead:{2,3}) for (bool repeat:{false,true}) {
        Outage device;
        device.saved={true,80};
        device.now=80;
        device.failRead=failRead;
        Controller<Outage> ctrl{device};
        reject([&]{ctrl.temporary(true,device.saved);});
        CHECK(!device.full && device.writes==failRead-2);
        CHECK(device.pending()==(failRead==3));
        device.failRead=0;
        ctrl.importWrite();
        CHECK(device.saved.limit==80 && !device.pending());
        if (repeat) {
            device.now=100;
            ctrl.importWrite();
            CHECK(device.saved.limit==100);
        }
        ctrl.boot(true);
        CHECK(device.now==(repeat ? 100 : 80) && !device.pending() && !device.full);
    }
    {
        Fake bat;
        bat.saved={true,80};
        bat.now=80;
        bat.refuse=true;
        Controller<Fake> ctrl{bat};
        reject([&]{ctrl.temporary(true,bat.saved);});
        CHECK(!bat.pending() && !bat.full);
        bat.now=100;
        ctrl.importWrite();
        CHECK(bat.saved.limit==100);
    }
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
