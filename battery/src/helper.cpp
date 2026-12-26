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
    explicit Lock(const char *path=lockPath) : fd(open(path,O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600)) {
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
    // Two bytes pending, one byte acknowledged with a gap, zero aligned.
    const bool sent=errno==EWOULDBLOCK && write(fd,"??",2)==2;
    if (close(fd)!=0 || !sent) return Sync::timeout;
    for (int i=0;i<100;++i) {
        struct stat st{};
        if (lstat(syncPath.c_str(),&st)==0 && S_ISREG(st.st_mode) && st.st_size<2)
            return st.st_size==0 ? Sync::confirmed : Sync::gap;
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
        // Only one caller can wait on the shared acknowledgement. The
        // observer takes the controller lock only, never this request lock.
        Lock request((std::string(lockPath)+".request").c_str());
        const bool temp=cmd=="full" || cmd=="restore";
        const int fields=temp ? 3 : cmd=="save" ? 4 : cmd=="save-with-logging" ? 5 : 0;
        if (fields) {
            require(argc==fields || argc==fields+1,"Неверное число аргументов");
            const auto expected=Config::parse(argv[fields-1]);
            const auto next=temp ? expected : Config::parse(argv[fields-2]);
            const bool logging=cmd=="save-with-logging";
            const bool on=logging && px13::loggingMode(argv[2]);
            int live=-1;
            if (temp || next.enabled) {
                dev.identify();
                live=dev.threshold();
                const bool explicitLevel=argc>fields;
                if (explicitLevel)
                    require(percent(argv[fields])==live,"Порог изменён извне. Обновите страницу");
                if (expected.enabled) {
                    require(flushWrites()!=Sync::timeout,"Нет подтверждения синхронизации BAT0. Повторите после обновления страницы");
                    if (cmd=="full" || !explicitLevel)
                        require(live==(dev.isFull() ? 100 : expected.limit),"Порог отличается от сохранённого. Обновите страницу или верните порог");
                }
            } else require(argc==fields,"Лишнее значение порога");
            Lock lock;
            if (temp) ctrl.temporary(cmd=="full",expected,live);
            else if (logging) {
                if (on) dev.identify();
                px13::saveWithLogging(diagnosticPath,on,[&]{ctrl.save(next,expected,live);});
            } else ctrl.save(next,expected,live);
            audit("stage=done");
            return 0;
        }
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
        if (cmd=="diagnostics" && argc==3) {
            const bool on=px13::loggingMode(argv[2]);
            if (on) dev.identify();
            diagnosticsAt(diagnosticPath,on);
            audit("stage=request mode=%s",argv[2]);
            return 0;
        }
        if ((cmd=="boot" || cmd=="resume") && argc==2) ctrl.boot(cmd=="resume",observed,sync==Sync::confirmed);
        else throw std::runtime_error("Неизвестное действие");
        audit("stage=done");
        return 0;
    } catch (const std::exception &e) {
        if (operation!=std::string_view("init")) audit("stage=error reason=%s",e.what());
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
