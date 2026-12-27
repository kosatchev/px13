// SPDX-License-Identifier: GPL-2.0-or-later
#include "device.h"
#include "../../common/LogMarker.h"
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
constexpr char loggingPath[]="test-logging";
#else
constexpr char loggingPath[]="/etc/px13/gpu-diagnostics";
#endif
struct Message {
    sd_bus_message *p=nullptr;
    ~Message(){sd_bus_message_unref(p);}
};
struct Error {
    sd_bus_error e=SD_BUS_ERROR_NULL;
    ~Error(){sd_bus_error_free(&e);}
    // Retry transport timeouts only. Access errors and malformed replies
    // must stop the current recovery even if a previous attempt timed out.
    int powerReply(int rc,const char *timeoutMessage="Служба питания не ответила вовремя") const {
        if (rc<0 && (rc==-ETIMEDOUT || sd_bus_error_has_name(&e,SD_BUS_ERROR_NO_REPLY) ||
                     sd_bus_error_has_name(&e,SD_BUS_ERROR_TIMEOUT) ||
                     sd_bus_error_has_name(&e,SD_BUS_ERROR_TIMED_OUT)))
            throw TransientCheck(timeoutMessage);
        return rc;
    }
};
int check(int rc, std::source_location loc=std::source_location::current()) {
    if (rc<0) throw std::runtime_error(std::string("D-Bus ")+std::to_string(loc.line())+" "+strerror(-rc));
    return rc;
}
bool clearDpm(sd_bus *bus) {
    Message m;
    Error err;
    int rc=err.powerReply(sd_bus_get_property(bus,profiles,ppPath,profiles,"ActionsInfo",&err.e,&m.p,"aa{sv}"));
    if (rc<0) {
        // Older providers on KDE neon report a missing ActionsInfo as InvalidArgs.
        // Still require a valid legacy list. Never fall back on denied access.
        require(sd_bus_error_has_name(&err.e,SD_BUS_ERROR_UNKNOWN_PROPERTY) ||
                sd_bus_error_has_name(&err.e,SD_BUS_ERROR_INVALID_ARGS),
                "Не удалось прочитать ActionsInfo службы профилей питания");
        Message legacy;
        Error fallback;
        const int result=sd_bus_get_property(bus,profiles,ppPath,profiles,"Actions",&fallback.e,&legacy.p,"as");
        require(fallback.powerReply(result)>=0 && sd_bus_message_enter_container(legacy.p,'a',"s")>0,
                "Не удалось прочитать Actions службы профилей питания");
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
        require(!action.empty(),"Неизвестный формат ActionsInfo службы профилей питания");
        if (action=="amdgpu_dpm" && enabled) return false;
    }
    return true;
}

template<class Hardware> struct Daemon {
    sd_event *loop=nullptr;
    sd_device_monitor *monitor=nullptr;
    sd_bus *bus=nullptr;
    sd_event_source *timer=nullptr,*retry=nullptr,*sleepProbe=nullptr;
    unsigned probeAttempts=0;
    // Permission to apply a profile and the obligation to finish a
    // transaction are independent. Sleep can suspend the retry timer.
    enum class Recovery { none, release, profile, recheck };
    Recovery recovery=Recovery::none;
    unsigned attempts=0;
    Hardware dev;
    Control<Hardware> control{dev};
    Config settings;
    int trial=0, inhibitor=-1;
    Input last;
    std::optional<GpuStatus> published,paused;
    bool sleeping=false,loginMissing=false;
    void uninhibit() {
        if (inhibitor>=0) close(inhibitor);
        inhibitor=-1;
    }
    void clearRetry() {
        retry=sd_event_source_unref(retry);
        recovery=Recovery::none;
        attempts=0;
    }
    void lost(const OwnershipLost &e) {
        cancel();
        uninhibit();
        clearRetry();
        const bool conflict=paused && paused->state==GpuState::conflict;
        paused=GpuStatus{conflict ? GpuState::conflict : GpuState::paused,
            std::string(e.what())+(conflict ? ". Перечитайте и примените профиль GPU." :
                                  ". Автоматика приостановлена до применения настроек или пробы.")};
        report(*paused,true);
    }
    ~Daemon() {
        sd_device_monitor_unref(monitor);
        sd_event_source_unref(timer);
        sd_event_source_unref(sleepProbe);
        clearRetry();
        uninhibit();
        sd_bus_flush_close_unref(bus);
        sd_event_unref(loop);
    }
    void report(const GpuStatus &status,bool error=false) noexcept {
        if (error || (published!=status && px13::enabledAt(loggingPath))) std::cerr<<status.text<<'\n';
        try {
            if (published==status && fs::exists(statusPath)) return;
            atomicFile(statusPath,status.encode()+"\n");
            published=status;
        } catch (...) { published.reset(); }
    }
    void cancel() {
        timer=sd_event_source_unref(timer);
        trial=0;
    }
    void stop(bool monitor=true) {
        cancel();
        control.release(monitor);
        clearRetry();
        uninhibit();
    }
    void recover() noexcept {
        retry=sd_event_source_unref(retry);
        if (sleeping) return;
        try {
            // release() rechecks the transaction and the live GPU before
            // each attempt. Only refresh() may reapply a validated profile.
            control.release(true);
            uninhibit();
            recovery=Recovery::none;
            if (paused) {
                clearRetry();
                report(*paused);
            } else refresh();
        } catch (const OwnershipLost &e) { lost(e); }
        catch (const std::exception &e) { retryRecovery(e.what(),Recovery::release); }
    }
    void retryRecovery(const char *reason,Recovery step) {
        // Release, prerequisite checks and reapply share one bounded retry budget.
        constexpr unsigned delays[]={1,3,10};
        recovery=step;
        const auto message=step==Recovery::recheck ? std::string(reason) :
            std::string("Ошибка возврата GPU: ")+reason;
        if (retry || sleeping) {
            report({GpuState::recovering,message},true);
            return;
        }
        if (attempts<std::size(delays)) {
            const unsigned delay=delays[attempts++];
            if (sd_event_add_time_relative(loop,&retry,CLOCK_BOOTTIME,delay*1000000ULL,10000,
                [](sd_event_source *,uint64_t,void *ctx) {
                    static_cast<Daemon*>(ctx)->recover();
                    return 0;
                },this)>=0) {
                report({GpuState::recovering,message+
                        ". Повтор через "+std::to_string(delay)+" с"},true);
                return;
            }
        }
        if (step==Recovery::recheck) {
            // We already released our limit. A later event may safely
            // restart the checks without clearing an ownership conflict.
            clearRetry();
            report({GpuState::error,message+". Ожидание события питания."},true);
            return;
        }
        const char *failure=step==Recovery::profile ? "Не удалось восстановить профиль GPU. " :
                                                    "Не удалось снять лимит GPU. Проверьте режим AMDGPU. ";
        lost(OwnershipLost(std::string(failure)+reason));
    }
    enum class Failure { stop, reapply, recheck, sleep };
    void fault(const char *text,Failure action=Failure::stop) noexcept {
        cancel();
        try {
            control.release(true);
            uninhibit();
            if (action==Failure::reapply) retryRecovery(text,Recovery::profile);
            else if (action==Failure::recheck) retryRecovery(text,Recovery::recheck);
            else {
                clearRetry();
                report({action==Failure::sleep ? GpuState::sleeping : GpuState::error,text},action!=Failure::sleep);
            }
        }
        catch (const OwnershipLost &e) { lost(e); }
        catch (const std::exception &e) { retryRecovery(e.what(),Recovery::release); }
    }
    void inhibit() {
        if (inhibitor>=0) return;
        Message reply;
        // The inhibitor is held by the returned fd. A timeout gives us
        // no usable lock, so the next attempt must acquire its own.
        Error err;
        const int rc=sd_bus_call_method(bus,login,loginPath,manager,"Inhibit",&err.e,&reply.p,"ssss",
              "sleep","PX13 GPU","Restore AMDGPU before sleep","delay");
        check(err.powerReply(rc,"Служба logind не подтвердила задержку сна вовремя"));
        int fd=-1;
        require(check(sd_bus_message_read(reply.p,"h",&fd))>0,"Нет блокировки сна");
        inhibitor=fcntl(fd,F_DUPFD_CLOEXEC,3);
        require(inhibitor>=0,"Ошибка блокировки сна");
    }
    Input input(bool ac) {
        int battery=1;
        Error err;
        int result=err.powerReply(sd_bus_get_property_trivial(bus,power,powerPath,power,"OnBattery",&err.e,'b',&battery));
        if (result<0 && err.e.message) throw std::runtime_error(err.e.message);
        check(result);
        require(ac == (battery == 0),"AC0 и UPower расходятся. Ожидание обновления питания");
        char *p=nullptr;
        Error profile;
        check(profile.powerReply(sd_bus_get_property_string(bus,profiles,ppPath,profiles,"ActiveProfile",&profile.e,&p)));
        std::string name(p);
        free(p);
        int index=name=="power-saver" ? 0 : name=="balanced" ? 1 : name=="performance" ? 2 : -1;
        require(index>=0,"Профиль KDE неизвестен");
        return {ac,index,true};
    }
    struct Plan {
        std::string status;
        int cap=0;
        bool ac=false;
    };
    // Read power policy and expire stale trials before any GPU write.
    Plan selectProfile(std::optional<bool> trialAC) {
        require(!sleeping,"Управление GPU приостановлено до пробуждения");
        if (!settings.mains.enabled && !settings.battery.enabled && !trial)
            return {"Управление выключено"};
        const bool ac=dev.online();
        // A delayed authorization must never move a trial to the other source.
        if (trialAC.has_value()) require(*trialAC==ac,"Источник питания изменился. Повторите пробу");
        else if (ac!=last.ac) cancel();
        const std::string source=ac ? "Сеть" : "Батарея";
        if (!settings.policy(ac).enabled && !trial)
            return {source+" · штатное управление AMD"};
        const auto in=input(ac);
        if (!trialAC.has_value() && in!=last) cancel();
        last=in;
        const int cap=target(settings,in,trial);
        const char *labels[]={"Энергосбережение","Сбалансированный","Производительность"};
        return {source+" · "+(trial ? "Проба 60 с · " : "")+labels[in.profile]+" · "+
                (cap ? std::to_string(cap)+" МГц" : "штатное управление"),cap,ac};
    }
    std::optional<GpuStatus> sync(std::optional<bool> trialAC=std::nullopt,const SaveRequest *request=nullptr) {
        const auto plan=selectProfile(trialAC);
        if (plan.cap) {
            require(clearDpm(bus),"Служба профилей питания уже управляет GPU через amdgpu_dpm");
            inhibit();
            // Power and inhibitor queries may block. A save is based on
            // the caller's old file, not the new settings being applied.
            if (request) request->verify(config());
            else if (!currentProfile()) return {};
            control.set(plan.cap,plan.ac);
            require(dev.load().has_value(),"Источник питания изменился");
        } else stop();
        // Catch an edit during the transaction before reporting success.
        if (!request && !currentProfile()) return {};
        return GpuStatus{GpuState::ready,plan.status};
    }
    void pauseForConflict() {
        cancel();
        paused=GpuStatus{GpuState::conflict,profileConflict};
        recover();
    }
    // Only an explicit, version-checked save can replace the cached profile.
    // A trial grants no permission to restore a different one afterwards.
    bool currentProfile() {
        try {
            if (config()==settings) return true;
        } catch (const std::exception &e) {
            if (!attempts) throw;
            // A late read failure may leave a live transaction or inhibitor.
            fault(e.what(),Failure::reapply);
            return false;
        }
        pauseForConflict();
        return false;
    }
    void refresh() noexcept {
        // A confirmed sleep can lose its wake signal too. Only logind
        // can lift this gate. Never bypass an outstanding probe's delay.
        if (sleeping) {
            if (!loginMissing && !sleepProbe) checkSleep();
            return;
        }
        if (retry) return;
        if (paused) { report(*paused); return; }
        try {
            if (!currentProfile()) return;
            if (auto status=sync()) {
                clearRetry();
                report(*status);
            }
        }
        catch (const OwnershipLost &e) { lost(e); }
        catch (const TransientCheck &e) { fault(e.what(),Failure::recheck); }
        catch (const TransientWrite &e) {
            const bool canRestore=target(settings,last)!=0;
            fault(e.what(),canRestore ? Failure::reapply : Failure::stop);
        }
        catch (const std::exception &e) { fault(e.what()); }
    }
    static int timeout(sd_event_source *,uint64_t,void *ctx) {
        auto &d=*static_cast<Daemon*>(ctx);
        if (px13::enabledAt(loggingPath)) std::cerr<<"event=trial-ended\n";
        d.cancel();
        d.refresh();
        return 0;
    }
    void rollbackRequest() noexcept {
        cancel();
        if (recovery!=Recovery::none) return;
        if (paused) recover();
        else refresh();
    }
    void apply(std::string cmd,const std::string &value) {
        require(recovery==Recovery::none || cmd=="logging","Идёт восстановление GPU. Повторите после завершения");
        require(!sleeping || cmd=="logging","Управление GPU приостановлено до пробуждения");
        if (cmd=="logging") {
            px13::diagnosticsAt(loggingPath,px13::loggingMode(value));
            std::cerr<<"event=logging-"<<value<<'\n';
        } else if (cmd=="trial" || cmd=="trial-battery") {
            int cap=std::stoi(value);
            require(valid(cap) && cap && value==std::to_string(cap),"Некорректная проба");
            cancel();
            try {
                if (!currentProfile()) throw std::runtime_error(profileConflict);
                trial=cap;
                check(sd_event_add_time_relative(loop,&timer,CLOCK_BOOTTIME,60000000,10000,timeout,this));
                auto status=sync(cmd=="trial");
                if (!status) throw std::runtime_error(profileConflict);
                paused.reset();
                report(*status);
            } catch (const OwnershipLost &e) { lost(e); throw; }
            catch (...) { rollbackRequest(); throw; }
        } else {
            require(cmd=="save" || cmd=="save-log-on" || cmd=="save-log-off","Неизвестное действие");
            const auto request=parseSave(value);
            // Compare both baselines against the same snapshot. A stale
            // editor alone must leave a valid trial running. A changed
            // daemon profile must release our limit even on rejection.
            Config stored;
            try { stored=config(); }
            catch (...) { pauseForConflict(); throw; }
            if (stored!=request.expected && stored!=settings) pauseForConflict();
            request.verify(stored);
            auto save=[&]{ saveSettings(request); };
            if (cmd=="save") save();
            else {
                const bool on=cmd=="save-log-on";
                px13::saveWithLogging(loggingPath,on,save);
                std::cerr<<"event=logging-"<<(on?"on":"off")<<'\n';
            }
        }
    }
    void saveSettings(const SaveRequest &request) {
        auto before=settings;
        cancel();
        settings=request.next;
        try {
            auto status=sync(std::nullopt,&request);
            require(status.has_value(),"Профиль GPU изменился");
            request.verify(config());
            atomicFile(configFile,encode(settings));
            paused.reset();
            report(*status);
            if (px13::enabledAt(loggingPath)) std::cerr<<"event=profile-saved "<<encode(settings);
        } catch (const OwnershipLost &e) {
            settings=before;
            lost(e);
            throw;
        } catch (...) {
            settings=before;
            rollbackRequest();
            throw;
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
        if (sd_bus_message_read(msg,"ss",&cmd,&value)<=0 || strlen(value)>128) return -EINVAL;
        try { d.apply(cmd,value); }
        catch (const std::exception &e) {
            std::cerr<<"Запрос GPU отклонён: "<<e.what()<<'\n';
            return sd_bus_error_set(error,SD_BUS_ERROR_FAILED,e.what());
        }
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
        if (px13::enabledAt(loggingPath))
            std::cerr<<(!strcmp(iface,power)?"event=power-source":"event=power-profile")<<'\n';
        static_cast<Daemon*>(ctx)->refresh();
        return 0;
    }
    void cancelSleepProbe() {
        sleepProbe=sd_event_source_unref(sleepProbe);
        probeAttempts=0;
    }
    void suspendControl(const char *reason) noexcept {
        if (sleeping) {
            // logind can confirm sleep after a wait. Update the reason
            // without repeating a release or covering an active rollback.
            if (recovery==Recovery::none) report({GpuState::sleeping,reason});
            return;
        }
        sleeping=true;
        retry=sd_event_source_unref(retry);
        fault(reason,Failure::sleep);
        uninhibit();
    }
    void wake() {
        sleeping=false;
        if (px13::enabledAt(loggingPath)) std::cerr<<"event=resume\n";
        if (recovery!=Recovery::none) recover();
        else refresh();
    }
    // Both startup and an owner change can miss either edge of a sleep.
    // Subscribe first, then reconcile with the current owner's property.
    void checkSleep() noexcept {
        int preparing=1;
        if (sd_bus_get_property_trivial(bus,login,loginPath,manager,"PreparingForSleep",nullptr,'b',&preparing)>=0) {
            cancelSleepProbe();
            if (preparing) suspendControl("Сон · управление приостановлено");
            else if (sleeping) wake();
            else refresh();
            return;
        }
        suspendControl("Ожидание подтверждения состояния сна от logind");
        // Keep this backoff independent of the GPU rollback budget. After
        // exhaustion a power event or the next logind signal can still help.
        constexpr unsigned delays[]={1,3,10};
        if (probeAttempts<std::size(delays)) {
            const auto delay=delays[probeAttempts++];
            if (sd_event_add_time_relative(loop,&sleepProbe,CLOCK_BOOTTIME,delay*1000000ULL,10000,
                [](sd_event_source *,uint64_t,void *ctx){
                    auto &d=*static_cast<Daemon*>(ctx);
                    d.sleepProbe=sd_event_source_unref(d.sleepProbe);
                    d.checkSleep();
                    return 0;
                },this)>=0) return;
        }
        report({GpuState::sleeping,"Не удалось проверить состояние сна в logind. Управление GPU приостановлено."},true);
    }
    static int owner(sd_bus_message *msg,void *ctx,sd_bus_error *) {
        auto &d=*static_cast<Daemon*>(ctx);
        const char *name,*old,*next;
        if (sd_bus_message_read(msg,"sss",&name,&old,&next)<=0) return 0;
        if (!strcmp(name,login)) {
            d.loginMissing=!*next;
            d.cancelSleepProbe();
            if (*old) d.suspendControl("Ожидание службы logind");
            if (*next) d.checkSleep();
            return 0;
        }
        if (*old && !d.sleeping && !d.paused) d.fault("Сервис питания перезапущен");
        if (*next) d.refresh();
        return 0;
    }
    static int sleepEvent(sd_bus_message *msg,void *ctx,sd_bus_error *) {
        auto &d=*static_cast<Daemon*>(ctx);
        int going;
        if (d.loginMissing || sd_bus_message_read(msg,"b",&going)<=0) return 0;
        d.cancelSleepProbe();
        if (going) d.suspendControl("Сон · управление приостановлено");
        else if (d.sleeping) d.wake();
        else {
            // A wake without its matching start still expires a trial.
            d.cancel();
            d.refresh();
        }
        return 0;
    }
    static int quit(sd_event_source *,const signalfd_siginfo *,void *ctx) {
        return sd_event_exit(static_cast<Daemon*>(ctx)->loop,0);
    }
    int run() {
        try {control.release();} catch (const OwnershipLost &e) {lost(e);}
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
        checkSleep();
        int rc=sd_event_loop(loop);
        stop(false);
        report({GpuState::stopped,"Служба остановлена"});
        return rc ? 1 : 0;
    }
};

#ifndef PX13_TEST
int main(int argc,char **argv) {
    try {
        require(geteuid()==0,"Нужна авторизация администратора");
        Daemon<Device> d;
        if (argc==4 || argc==3) {
            const std::string action=argv[1];
            std::string cmd,value;
            if (argc==4 && action=="--request") {
                cmd=argv[2];
                require(cmd=="save" || cmd=="trial" || cmd=="trial-battery","Недопустимый запрос GPU");
                value=argv[3];
            } else if (argc==3 && action=="--logging") {
                cmd="logging";
                value=argv[2];
            } else if (argc==4 && action=="--save-with-logging") {
                cmd=px13::loggingMode(argv[2]) ? "save-log-on" : "save-log-off";
                value=argv[3];
            } else throw std::runtime_error("Недопустимый вызов");
            check(sd_bus_open_system(&d.bus));
            Error error;
            int rc=sd_bus_call_method(d.bus,service,object,service,"Apply",&error.e,nullptr,"ss",cmd.c_str(),value.c_str());
            if (rc<0 && error.e.message) throw std::runtime_error(error.e.message);
            check(rc);
            return 0;
        }
        require(argc==1 || (argc==2 && std::string(argv[1])=="--restore"),"Недопустимый вызов");
        int lock=open("/run/px13-gpu/lock",O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
        require(lock>=0 && !flock(lock,LOCK_EX|LOCK_NB),"Служба уже запущена или нет каталога /run");
        if (argc==2) { d.stop(false); d.report({GpuState::stopped,"Служба остановлена"}); return 0; }
        return d.run();
    } catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
#endif
