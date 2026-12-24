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

// The kernel's initial 100% is not a userspace write. Never import on startup,
// device creation or resume. React to successful writes to the attribute.
void watch(Device &dev) {
    dev.identify();
    Watch observer([]{
        try {
            Lock lock;
            Device device;
            Controller<Device>{device,audit}.importWrite();
        } catch (const std::exception &e) {
            audit("stage=error reason=%s",e.what());
        }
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
        if ((cmd=="boot" || cmd=="resume") && argc==2) ctrl.boot(cmd=="resume");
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
