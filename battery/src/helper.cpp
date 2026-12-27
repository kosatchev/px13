// SPDX-License-Identifier: GPL-2.0-or-later
#include "device.h"
#include "request.h"
#include <sys/file.h>
#include <syslog.h>
#include <cstdarg>
#include <cstdio>
#include <iostream>
#include "watch.h"

using namespace battery;
namespace {
const char *operation="init";
void audit(const char *format,...) {
    char text[320];
    va_list args;
    va_start(args,format);
    std::vsnprintf(text,sizeof(text),format,args);
    va_end(args);
#ifdef PX13_FIXTURE
    std::fprintf(stderr,"PX13: BAT0 op=%s %s\n",operation,text);
#else
    syslog(LOG_NOTICE,"PX13: BAT0 op=%s %s",operation,text);
#endif
}

// Wait outside the controller lock. The watcher needs it to import a pending
// write. A timeout is a reason to skip restoration, never to guess its author.
enum class Sync { confirmed, gap, timeout };
Sync flushWrites() {
    {
        Lock lock;
        int fd=open(syncPath.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW);
        if (fd<0) return errno==ENOENT ? Sync::gap : Sync::timeout;
        if (flock(fd,LOCK_EX|LOCK_NB)==0) {
            close(fd);
            return Sync::gap; // No running observer.
        }
        const bool sent=errno==EWOULDBLOCK && SyncTicket::issue(fd);
        if (close(fd)!=0 || !sent) return Sync::timeout;
    }
    for (int i=0;i<100;++i) {
        struct stat st{};
        if (lstat(syncPath.c_str(),&st)==0 && S_ISREG(st.st_mode)) {
            if (st.st_size==SyncTicket::confirmed) return Sync::confirmed;
            if (st.st_size==SyncTicket::gap) return Sync::gap;
        }
        usleep(10000);
    }
    return Sync::timeout;
}
void execute(const Request &r,Device &dev) {
    // Serialize callers of flushWrites. The observer only takes the second
    // lock so it can still import changes while a request is waiting.
    Lock requestLock((std::string(lockPath)+".request").c_str());
    Controller<Device> ctrl{dev,audit};
    const bool waking=r.action==Action::resume && dev.load().enabled;
    int observed=-1;
    auto sync=Sync::gap;
    if (waking || r.changesThreshold()) {
        dev.identify();
        observed=waking ? ctrl.waitReady() : dev.threshold();
        require(r.shown<0 || r.shown==observed,"Порог изменён извне. Обновите страницу");
        if (waking || r.expected.enabled) sync=flushWrites();
        if (sync==Sync::timeout) {
            audit("stage=conflict action=skip-unconfirmed-sync");
            if (waking) return;
            throw std::runtime_error("Нет подтверждения синхронизации BAT0. Повторите после обновления страницы");
        }
    }

    Lock lock;
    if (r.logging.value_or(false)) dev.identify();
    if (r.changesThreshold() && r.expected.enabled && (r.action==Action::full || r.shown<0))
        require(ChargeTarget{r.expected,dev.isFull()}.aligned(observed),
                "Порог отличается от сохранённого. Обновите страницу или верните порог");
    switch (r.action) {
    case Action::boot: ctrl.boot(); break;
    case Action::resume:
        if (waking) ctrl.boot(true,observed,sync==Sync::confirmed);
        else audit("stage=config enabled=0");
        break;
    case Action::diagnostics:
        diagnosticsAt(diagnosticPath,*r.logging);
        audit("stage=request mode=%s",*r.logging ? "on" : "off");
        break;
    case Action::full:
    case Action::restore:
        ctrl.temporary(r.action==Action::full,r.expected,observed);
        break;
    case Action::save: {
        auto save=[&]{ctrl.save(r.next,r.expected,observed);};
        if (r.logging) px13::saveWithLogging(diagnosticPath,*r.logging,save);
        else save();
        break;
    }
    }
}
void watch(Device &dev) {
    dev.identify();
    Watch observer([](WriteNotice &notice){
        try {
            Lock lock;
            Device device;
            return Controller<Device>{device,audit}.importWrite(notice);
        } catch (const std::exception &e) {
            audit("stage=error reason=%s",e.what());
            return ImportResult::retry;
        }
    },[]{
        try {
            Lock lock;
            Device io;
            const auto c=io.load();
            // The profile and verified temporary marker are our last confirmed
            // target. A fresh watch has no evidence about earlier changes.
            return !c.enabled || ChargeTarget{c,io.isFull()}.aligned(io.threshold());
        } catch (...) { return false; }
    });
    observer.run();
}
}
int main(int argc,char **argv) {
    try {
        Device dev;
        require(argc>=2,"Нужна команда");
        const std::string cmd=argv[1];
        if (cmd=="check" && argc==2) {
            dev.identify();
            auto config=dev.load();
            auto current=dev.threshold();
            std::cout<<"BAT0 "<<current<<"%   "<<config.encode()
                     <<(dev.isFull() ? "   temporary 100%" : "")<<"\n";
            return 0;
        }
#ifndef PX13_FIXTURE
        require(geteuid()==0,"Нужны права администратора");
#endif
#ifndef PX13_FIXTURE
        openlog("px13-battery",LOG_PID,LOG_DAEMON);
#endif
        if (cmd=="watch" && argc==2) { operation="watch"; watch(dev); return 0; }
        const auto request=Request::parse(argc,argv);
        operation=argv[1];
        audit("stage=start");
        execute(request,dev);
        audit("stage=done");
        return 0;
    } catch (const std::exception &e) {
        if (operation!=std::string_view("init")) audit("stage=error reason=%s",e.what());
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
