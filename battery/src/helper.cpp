// SPDX-License-Identifier: GPL-2.0-or-later
#include "device.h"
#include <sys/file.h>
#include <iostream>

using namespace battery;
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
            std::cout<<"BAT0 "<<current<<"%   "<<config.encode()<<"\n";
            return 0;
        }
#ifndef PX13_FIXTURE
        require(geteuid()==0,"Нужны права администратора");
#endif
        const int lock=open(lockPath,O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
        require(lock>=0 && !flock(lock,LOCK_EX|LOCK_NB),"Другая операция с батареей ещё выполняется");
        if (cmd=="boot" && argc==2) ctrl.boot();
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
