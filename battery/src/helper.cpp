// SPDX-License-Identifier: GPL-2.0-or-later
#include "device.h"
#include <sys/file.h>
#include <sys/inotify.h>
#include <iostream>

using namespace battery;
namespace {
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
    const int fd=inotify_init1(IN_CLOEXEC);
    require(fd>=0,"Не удалось создать inotify");
    Controller<Device> ctrl{dev};
    for (;;) {
        int wd=inotify_add_watch(fd,thresholdPath.c_str(),IN_MODIFY|IN_DELETE_SELF|IN_MOVE_SELF);
        if (wd<0 && errno==ENOENT) { sleep(5); continue; }
        require(wd>=0,"Ошибка наблюдения за BAT0");
        std::cout<<"BAT0 watch ready"<<std::endl;
        bool detached=false;
        while (!detached) {
            alignas(inotify_event) char buffer[4096];
            ssize_t n=read(fd,buffer,sizeof(buffer));
            if (n<0 && errno==EINTR) continue;
            require(n>0,"Ошибка чтения событий BAT0");
            bool modified=false;
            for (ssize_t pos=0;pos<n;) {
                auto *event=reinterpret_cast<const inotify_event*>(buffer+pos);
                require(!(event->mask&IN_Q_OVERFLOW),"Переполнена очередь BAT0");
                if (event->wd==wd) {
                    detached|=event->mask&(IN_DELETE_SELF|IN_MOVE_SELF|IN_IGNORED);
                    modified|=event->mask&IN_MODIFY;
                }
                pos+=sizeof(inotify_event)+event->len;
            }
            if (!modified || detached) continue;
            try {
                Lock lock;
                ctrl.importWrite();
            } catch (const std::exception &e) {
                std::cerr<<e.what()<<'\n';
            }
        }
        inotify_rm_watch(fd,wd);
    }
}
}
int main(int argc,char **argv) {
    try {
        Device dev;
        Controller<Device> ctrl{dev};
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
        if (cmd=="watch" && argc==2) { watch(dev); return 0; }
        Lock lock;
        if ((cmd=="boot" || cmd=="resume") && argc==2) ctrl.boot(cmd=="resume");
        else if (cmd=="save" && argc==4) ctrl.save(Config::parse(argv[2]),Config::parse(argv[3]));
        else if ((cmd=="full" || cmd=="restore") && argc==3)
            ctrl.temporary(cmd=="full",Config::parse(argv[2]));
        else throw std::runtime_error("Неизвестное действие");
        return 0;
    } catch (const std::exception &e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
