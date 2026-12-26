// SPDX-License-Identifier: GPL-2.0-or-later
#include "device.h"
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

struct Lock {
    int fd;
    Lock() : fd(open(lockPath,O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600)) {
        require(fd>=0,"Не удалось открыть блокировку BAT0");
        if (flock(fd,LOCK_EX)<0) {
            close(fd);
            throw std::runtime_error("Не удалось получить блокировку BAT0");
        }
    }
    ~Lock() {close(fd);}
};

// Wait outside the controller lock. The watcher needs it to import a pending
// write. A timeout is a reason to skip restoration, never to guess its author.
enum class Sync { confirmed, gap, timeout };
Sync flushWrites() {
    int fd=open(syncPath.c_str(),O_WRONLY|O_CLOEXEC|O_NOFOLLOW);
    if (fd<0) return errno==ENOENT ? Sync::gap : Sync::timeout;
    if (flock(fd,LOCK_EX|LOCK_NB)==0) {
        close(fd);
        return Sync::gap; // No running observer.
    }
    const bool sent=errno==EWOULDBLOCK && write(fd,"?",1)==1;
    if (close(fd)!=0 || !sent) return Sync::timeout;
    for (int i=0;i<100;++i) {
        struct stat st{};
        if (lstat(syncPath.c_str(),&st)==0 && S_ISREG(st.st_mode) && st.st_size==0) return Sync::confirmed;
        usleep(10000);
    }
    return Sync::timeout;
}
void watch(Device &dev) {
    dev.identify();
    Watch observer([]{
        try {
            Lock lock;
            Device device;
            Controller<Device>{device,audit}.importWrite();
            return true;
        } catch (const std::exception &e) {
            audit("stage=error reason=%s",e.what());
            return false;
        }
    },[]{
        try {
            Lock lock;
            Device io;
            const auto c=io.load();
            // The profile and verified temporary marker are our last confirmed
            // target. A fresh watch has no evidence about earlier changes.
            return !c.enabled || io.threshold()==(io.isFull() ? 100 : c.limit);
        } catch (...) { return false; }
    });
    observer.run();
}
}
int main(int argc,char **argv) {
    try {
        Device dev;
        Controller<Device> ctrl{dev,audit};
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
        require(cmd=="boot" || cmd=="resume" || cmd=="watch" || cmd=="save" ||
                cmd=="full" || cmd=="restore" || cmd=="diagnostics" || cmd=="save-with-logging","Неизвестное действие");
        operation=argv[1];
#ifndef PX13_FIXTURE
        openlog("px13-battery",LOG_PID,LOG_DAEMON);
#endif
        if (cmd=="watch" && argc==2) { watch(dev); return 0; }
        audit("stage=start");
        int observed=-1;
        auto sync=Sync::gap;
        if (cmd=="resume" && argc==2 && dev.load().enabled) {
            dev.identify();
            for (int i=0;i<40 && !dev.ready();++i) dev.settle();
            observed=dev.threshold();
            sync=flushWrites();
            if (sync==Sync::timeout) {
                audit("stage=conflict action=skip-unconfirmed-sync");
                return 0;
            }
        }
        Lock lock;
        if ((cmd=="diagnostics" && argc==3) || (cmd=="save-with-logging" && argc==5)) {
            const bool on=px13::loggingMode(argv[2]);
            if (on) dev.identify();
            if (cmd=="diagnostics") diagnosticsAt(diagnosticPath,on);
            else {
                const auto next=Config::parse(argv[3]),expected=Config::parse(argv[4]);
                px13::saveWithLogging(diagnosticPath,on,[&]{ctrl.save(next,expected);});
            }
            audit("stage=request mode=%s",argv[2]);
            return 0;
        }
        if ((cmd=="boot" || cmd=="resume") && argc==2) ctrl.boot(cmd=="resume",observed,sync==Sync::confirmed);
        else if (cmd=="save" && argc==4) ctrl.save(Config::parse(argv[2]),Config::parse(argv[3]));
        else if ((cmd=="full" || cmd=="restore") && argc==3)
            ctrl.temporary(cmd=="full",Config::parse(argv[2]));
        else throw std::runtime_error("Неизвестное действие");
        audit("stage=done");
        return 0;
    } catch (const std::exception &e) {
        if (operation!=std::string_view("init")) audit("stage=error reason=%s",e.what());
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
