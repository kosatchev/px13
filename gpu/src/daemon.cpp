// SPDX-License-Identifier: GPL-2.0-or-later
#include "device.h"
#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>
#include <systemd/sd-device.h>
#include <signal.h>
#include <iostream>
#include <source_location>
#include <sys/file.h>
#include <cstring>

using namespace px;
constexpr char service[]="org.px13.GPU";
constexpr char object[]="/org/px13/GPU";
constexpr char profiles[]="org.freedesktop.UPower.PowerProfiles";
constexpr char ppPath[]="/org/freedesktop/UPower/PowerProfiles";
constexpr char power[]="org.freedesktop.UPower";
constexpr char powerPath[]="/org/freedesktop/UPower";
constexpr char login[]="org.freedesktop.login1";
constexpr char manager[]="org.freedesktop.login1.Manager";
constexpr char loginPath[]="/org/freedesktop/login1";
#ifdef PX13_TEST
constexpr char statusPath[]="test-status";
#else
constexpr char statusPath[]="/run/px13-gpu/status";
#endif
struct Message {
    sd_bus_message *p=nullptr;
    ~Message(){sd_bus_message_unref(p);}
};
struct Error {
    sd_bus_error e=SD_BUS_ERROR_NULL;
    ~Error(){sd_bus_error_free(&e);}
};
int check(int rc, std::source_location loc=std::source_location::current()) {
    if (rc<0) throw std::runtime_error(std::string("D-Bus ")+std::to_string(loc.line())+" "+strerror(-rc));
    return rc;
}
bool clearDpm(sd_bus *bus) {
    Message m;
    Error err;
    int rc=sd_bus_get_property(bus,profiles,ppPath,profiles,"ActionsInfo",&err.e,&m.p,"aa{sv}");
    if (rc<0) {
        if (!sd_bus_error_has_name(&err.e,SD_BUS_ERROR_UNKNOWN_PROPERTY)) return false;
        Message legacy;
        check(sd_bus_get_property(bus,profiles,ppPath,profiles,"Actions",nullptr,&legacy.p,"as"));
        check(sd_bus_message_enter_container(legacy.p,'a',"s"));
        const char *action;
        while (check(sd_bus_message_read(legacy.p,"s",&action)))
            if (!strcmp(action,"amdgpu_dpm")) return false;
        return true;
    }
    check(sd_bus_message_enter_container(m.p,'a',"a{sv}"));
    while (check(sd_bus_message_enter_container(m.p,'a',"{sv}"))) {
        int enabled=1;
        std::string action;
        while (check(sd_bus_message_enter_container(m.p,'e',"sv"))) {
            const char *key;
            check(sd_bus_message_read(m.p,"s",&key));
            if (!strcmp(key,"Action")) {
                const char *s;
                require(check(sd_bus_message_read(m.p,"v","s",&s))>0,"Неизвестный формат Action");
                action=s;
            } else if (!strcmp(key,"Enabled")) {
                require(check(sd_bus_message_read(m.p,"v","b",&enabled))>0,"Неизвестный формат Enabled");
            } else check(sd_bus_message_skip(m.p,"v"));
            check(sd_bus_message_exit_container(m.p));
        }
        check(sd_bus_message_exit_container(m.p));
        if (action.empty() || (action=="amdgpu_dpm" && enabled)) return false;
    }
    return true;
}

template<class Hardware> struct Daemon {
    sd_event *loop=nullptr;
    sd_device_monitor *monitor=nullptr;
    sd_bus *bus=nullptr;
    sd_event_source *timer=nullptr;
    Hardware dev;
    Control<Hardware> control{dev};
    Config settings;
    int trial=0, inhibitor=-1;
    Input last;
    bool sleeping=false;
    ~Daemon() {
        sd_device_monitor_unref(monitor);
        sd_event_source_unref(timer);
        if (inhibitor>=0) close(inhibitor);
        sd_bus_flush_close_unref(bus);
        sd_event_unref(loop);
    }
    void report(std::string text) noexcept {
        std::cerr<<text<<'\n';
        try { atomicFile(statusPath,text+"\n"); } catch (...) {}
    }
    void cancel() {
        timer=sd_event_source_unref(timer);
        trial=0;
    }
    void stop() {
        cancel();
        control.release();
    }
    void fault(const char *text) noexcept {
        try { stop(); report(text); }
        catch (const std::exception &e) { report(std::string("Ошибка возврата: ")+e.what()); }
    }
    void inhibit() {
        if (inhibitor>=0) return;
        Message reply;
        check(sd_bus_call_method(bus,login,loginPath,manager,"Inhibit",nullptr,&reply.p,"ssss",
              "sleep","PX13 GPU","Restore AMDGPU before sleep","delay"));
        int fd=-1;
        require(check(sd_bus_message_read(reply.p,"h",&fd))>0,"Нет блокировки сна");
        inhibitor=fcntl(fd,F_DUPFD_CLOEXEC,3);
        require(inhibitor>=0,"Ошибка блокировки сна");
    }
    Input input() {
        if (sleeping || !dev.online()) return {};
        int battery=1;
        Error err;
        int result=sd_bus_get_property_trivial(bus,power,powerPath,power,"OnBattery",&err.e,'b',&battery);
        if (result<0 && err.e.message) throw std::runtime_error(err.e.message);
        check(result);
        if (battery) return {};
        char *p=nullptr;
        check(sd_bus_get_property_string(bus,profiles,ppPath,profiles,"ActiveProfile",nullptr,&p));
        std::string name(p);
        free(p);
        int index=name=="power-saver" ? 0 : name=="balanced" ? 1 : name=="performance" ? 2 : -1;
        require(index>=0,"Профиль KDE неизвестен");
        require(clearDpm(bus),"Конфликт amdgpu_dpm или недоступны данные профилей");
        inhibit();
        return {true,index,true};
    }
    void sync(bool startTrial=false) {
        if (!settings.enabled && !trial) { stop(); report("Управление выключено"); return; }
        auto in=input();
        if (!startTrial && in!=last) cancel();
        last=in;
        if (!in.ac) {
            stop();
            report("Без внешнего питания · штатное управление AMD");
            require(!startTrial,"Проба доступна только от сети");
            return;
        }
        int cap=target(settings,in,trial);
        control.set(cap);
        if (cap && !dev.load()) {
            cancel();
            throw std::runtime_error("Внешнее питание отключено");
        }
        const char *labels[]={"Энергосбережение","Сбалансированный","Производительность"};
        report(std::string(trial ? "Проба 60 с · " : "")+labels[in.profile]+" · "+
               (cap ? std::to_string(cap)+" МГц" : "штатное управление"));
    }
    void refresh() noexcept {
        try { sync(); } catch (const std::exception &e) { fault(e.what()); }
    }
    static int timeout(sd_event_source *,uint64_t,void *ctx) {
        auto &d=*static_cast<Daemon*>(ctx);
        d.cancel();
        d.refresh();
        return 0;
    }
    void apply(std::string cmd,const std::string &value) {
        if (cmd=="trial") {
            int cap=std::stoi(value);
            require(valid(cap) && cap && value==std::to_string(cap),"Некорректная проба");
            cancel();
            trial=cap;
            try {
                check(sd_event_add_time_relative(loop,&timer,CLOCK_BOOTTIME,60000000,10000,timeout,this));
                sync(true);
            } catch (...) { cancel(); refresh(); throw; }
        } else {
            require(cmd=="save","Неизвестное действие");
            auto next=decode(value);
            auto before=settings;
            cancel();
            settings=next;
            try {
                sync();
                atomicFile(configFile,encode(settings));
            } catch (...) {
                settings=before;
                refresh();
                throw;
            }
        }
    }
    static int request(sd_bus_message *msg,void *ctx,sd_bus_error *error) {
        auto &d=*static_cast<Daemon*>(ctx);
        sd_bus_creds *creds=nullptr;
        uid_t uid=~uid_t(0);
        if (sd_bus_query_sender_creds(msg,SD_BUS_CREDS_EUID,&creds)>=0) {
            sd_bus_creds_get_euid(creds,&uid);
            sd_bus_creds_unref(creds);
        }
        if (uid!=0) return -EACCES;
        const char *cmd,*value;
        if (sd_bus_message_read(msg,"ss",&cmd,&value)<=0 || strlen(value)>64) return -EINVAL;
        try { d.apply(cmd,value); }
        catch (const std::exception &e) { return sd_bus_error_set(error,SD_BUS_ERROR_FAILED,e.what()); }
        return sd_bus_reply_method_return(msg,"");
    }
    static int changed(sd_bus_message *msg,void *ctx,sd_bus_error *) {
        const char *iface,*key;
        if (sd_bus_message_read(msg,"s",&iface)<=0) return 0;
        auto relevant=[iface](const char *name) {
            if (!strcmp(iface,power)) return !strcmp(name,"OnBattery");
            return !strcmp(iface,profiles) && (!strcmp(name,"ActiveProfile") ||
                   !strcmp(name,"ActionsInfo") || !strcmp(name,"Actions"));
        };
        bool event=false;
        if (sd_bus_message_enter_container(msg,'a',"{sv}")<=0) return 0;
        while (sd_bus_message_enter_container(msg,'e',"sv")>0) {
            if (sd_bus_message_read(msg,"s",&key)<=0) return 0;
            event|=relevant(key);
            if (sd_bus_message_skip(msg,"v")<0 || sd_bus_message_exit_container(msg)<0) return 0;
        }
        if (sd_bus_message_exit_container(msg)<0 || sd_bus_message_enter_container(msg,'a',"s")<=0)
            return 0;
        while (sd_bus_message_read(msg,"s",&key)>0) event|=relevant(key);
        if (!event) return 0;
        static_cast<Daemon*>(ctx)->refresh();
        return 0;
    }
    static int owner(sd_bus_message *msg,void *ctx,sd_bus_error *) {
        auto &d=*static_cast<Daemon*>(ctx);
        const char *name,*old,*next;
        if (sd_bus_message_read(msg,"sss",&name,&old,&next)<=0) return 0;
        if (!strcmp(name,login)) {
            if (d.inhibitor>=0) close(d.inhibitor);
            d.inhibitor=-1;
        }
        if (*old) d.fault("Сервис питания перезапущен");
        if (*next) d.refresh();
        return 0;
    }
    static int sleepEvent(sd_bus_message *msg,void *ctx,sd_bus_error *) {
        auto &d=*static_cast<Daemon*>(ctx);
        int going;
        if (sd_bus_message_read(msg,"b",&going)<=0) return 0;
        d.sleeping=going;
        if (going) {
            d.fault("Сон · управление приостановлено");
            if (d.inhibitor>=0) close(d.inhibitor);
            d.inhibitor=-1;
        } else d.refresh();
        return 0;
    }
    static int quit(sd_event_source *,const signalfd_siginfo *,void *ctx) {
        return sd_event_exit(static_cast<Daemon*>(ctx)->loop,0);
    }
    int run() {
        control.release();
        settings=config();
        sigset_t mask;
        sigemptyset(&mask);
        for (auto sig:{SIGINT,SIGTERM}) sigaddset(&mask,sig);
        check(sigprocmask(SIG_BLOCK,&mask,nullptr));
        check(sd_event_default(&loop));
        check(sd_device_monitor_new(&monitor));
        check(sd_device_monitor_filter_add_match_subsystem_devtype(monitor,"power_supply",nullptr));
        check(sd_device_monitor_attach_event(monitor,loop));
        check(sd_device_monitor_start(monitor,[](sd_device_monitor*,sd_device *dev,void *ctx){
            const char *name=nullptr;
            if (sd_device_get_sysname(dev,&name)>=0 && !strcmp(name,"AC0"))
                static_cast<Daemon*>(ctx)->refresh();
            return 0;
        },this));
        for (auto sig:{SIGINT,SIGTERM}) check(sd_event_add_signal(loop,nullptr,sig,quit,this));
        check(sd_bus_open_system(&bus));
        check(sd_bus_set_method_call_timeout(bus,1000000));
        check(sd_bus_attach_event(bus,loop,0));
        check(sd_bus_set_exit_on_disconnect(bus,1));
        static const sd_bus_vtable table[]={
            SD_BUS_VTABLE_START(0),
            SD_BUS_METHOD("Apply","ss","",request,SD_BUS_VTABLE_UNPRIVILEGED),
            SD_BUS_VTABLE_END
        };
        check(sd_bus_add_object_vtable(bus,nullptr,object,service,table,this));
        for (auto name:{power,profiles,login}) {
            std::string rule=std::string("type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='")+name+"'";
            check(sd_bus_add_match(bus,nullptr,rule.c_str(),owner,this));
        }
        check(sd_bus_match_signal(bus,nullptr,profiles,ppPath,"org.freedesktop.DBus.Properties","PropertiesChanged",changed,this));
        check(sd_bus_match_signal(bus,nullptr,power,powerPath,"org.freedesktop.DBus.Properties","PropertiesChanged",changed,this));
        check(sd_bus_match_signal(bus,nullptr,login,loginPath,manager,"PrepareForSleep",sleepEvent,this));
        check(sd_bus_request_name(bus,service,0));
        refresh();
        int rc=sd_event_loop(loop);
        stop();
        report("Служба остановлена");
        return rc ? 1 : 0;
    }
};

#ifndef PX13_TEST
int main(int argc,char **argv) {
    try {
        require(geteuid()==0,"Нужна авторизация администратора");
        Daemon<Device> d;
        if (argc==4 && std::string(argv[1])=="--request") {
            check(sd_bus_open_system(&d.bus));
            Error error;
            int rc=sd_bus_call_method(d.bus,service,object,service,"Apply",&error.e,nullptr,"ss",argv[2],argv[3]);
            if (rc<0 && error.e.message) throw std::runtime_error(error.e.message);
            check(rc);
            return 0;
        }
        require(argc==1 || (argc==2 && std::string(argv[1])=="--restore"),"Недопустимый вызов");
        int lock=open("/run/px13-gpu/lock",O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
        require(lock>=0 && !flock(lock,LOCK_EX|LOCK_NB),"Служба уже запущена или нет каталога /run");
        if (argc==2) { d.stop(); d.report("Служба остановлена"); return 0; }
        return d.run();
    } catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
#endif
