// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "diagnostics.h"
#include <systemd/sd-event.h>
#ifndef PX13_FIXTURE
#include <systemd/sd-bus.h>
#include <systemd/sd-device.h>
#include <syslog.h>
#endif
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/file.h>
#include <csignal>
#include <iostream>
#include <optional>
#include <vector>
#include <cstring>

namespace battery {
class Watch {
    sd_event *loop=nullptr;
    sd_event_source *timer=nullptr,*retry=nullptr;
    int fd=-1,threshold=-1,config=-1;
    bool enabled=false,paused=false;
    Timeline timeline;
    ImportResult (*import)(WriteNotice &);
    bool (*aligned)();
    bool continuous=false;
    int syncFile=-1,syncWatch=-1;
    std::optional<WriteNotice> pending;
    sd_event_source *importRetry=nullptr;
    unsigned failures=0;
#ifndef PX13_FIXTURE
    sd_device_monitor *monitor=nullptr;
    sd_bus *bus=nullptr;
#else
    int acFixture=-1,batFixture=-1;
#endif
    static void report(const std::string &text,bool warning=false) {
#ifdef PX13_FIXTURE
        std::fprintf(stderr,"PX13: BAT0 %s%s\n",warning?"WARNING ":"",text.c_str());
#else
        syslog(warning?LOG_WARNING:LOG_NOTICE,"PX13: BAT0 %s",text.c_str());
#endif
    }
    static void check(int r) {
        if (r<0) throw std::runtime_error(std::strerror(-r));
    }
    static uint64_t now() {
        timespec t{};
        clock_gettime(CLOCK_MONOTONIC,&t);
        return uint64_t(t.tv_sec)*1000000+t.tv_nsec/1000;
    }
    void sample(const char *event="",bool ec=true) noexcept {
        if (!enabled || paused || !enabledAt(diagnosticPath)) return;
        try {
            auto s=readPower();
            auto events=timeline.observe(s,now(),event);
            if (!events.empty())
                report("event="+events+details(s,ec && events!="charge-level"),
                       events.find("charging-above-limit")!=std::string::npos);
            const auto deadline=timeline.due();
            check(sd_event_source_set_enabled(timer,SD_EVENT_OFF));
            if (deadline!=Timeline::never) {
                check(sd_event_source_set_time(timer,deadline));
                check(sd_event_source_set_enabled(timer,SD_EVENT_ONESHOT));
            }
        } catch (const std::exception &e) {
            report(std::string("event=diagnostic-error reason=")+e.what(),true);
        }
    }
    void transition(bool sleep,bool entering) {
        if (entering) {
            sample(sleep?"sleep":"shutdown-or-reboot",false);
            paused=true;
            timeline=Timeline{};
            sd_event_source_set_enabled(timer,SD_EVENT_OFF);
        } else {
            paused=false;
            timeline=Timeline{};
            timeline.arm(now());
            sample(sleep?"resume":"shutdown-cancelled",false);
        }
    }
#ifndef PX13_FIXTURE
    static int powerChanged(sd_device_monitor *,sd_device *dev,void *ctx) {
        const char *name=nullptr;
        if (sd_device_get_sysname(dev,&name)>=0 && (!strcmp(name,"AC0") || !strcmp(name,"BAT0")))
            static_cast<Watch *>(ctx)->sample();
        return 0;
    }
    static int prepare(sd_bus_message *msg,void *ctx,sd_bus_error *) {
        int going=0;
        if (sd_bus_message_read(msg,"b",&going)>0)
            static_cast<Watch *>(ctx)->transition(!strcmp(sd_bus_message_get_member(msg),"PrepareForSleep"),going);
        return 0;
    }
    void subscribe() {
        if (sd_device_monitor_new(&monitor)<0 ||
            sd_device_monitor_filter_add_match_subsystem_devtype(monitor,"power_supply",nullptr)<0 ||
            sd_device_monitor_attach_event(monitor,loop)<0 ||
            sd_device_monitor_start(monitor,powerChanged,this)<0) {
            monitor=sd_device_monitor_unref(monitor);
            report("event=power-monitor-unavailable",true);
        }
        constexpr auto login="org.freedesktop.login1",path="/org/freedesktop/login1";
        constexpr auto iface="org.freedesktop.login1.Manager";
        if (sd_bus_open_system(&bus)<0 || sd_bus_attach_event(bus,loop,0)<0 ||
            sd_bus_match_signal(bus,nullptr,login,path,iface,"PrepareForSleep",prepare,this)<0 ||
            sd_bus_match_signal(bus,nullptr,login,path,iface,"PrepareForShutdown",prepare,this)<0) {
            bus=sd_bus_close_unref(bus);
            report("event=logind-unavailable",true);
        }
    }
    void unsubscribe() {
        monitor=sd_device_monitor_unref(monitor);
        bus=sd_bus_close_unref(bus);
    }
#else
    // An isolated test directory replaces udev and logind. No host power events.
    void subscribe() {
        acFixture=inotify_add_watch(fd,"AC0",IN_CLOSE_WRITE);
        batFixture=inotify_add_watch(fd,"BAT0",IN_CLOSE_WRITE);
    }
    void unsubscribe() {
        for (auto *wd:{&acFixture,&batFixture}) {
            if (*wd>=0) inotify_rm_watch(fd,*wd);
            *wd=-1;
        }
    }
#endif
    void configure() {
        const bool requested=enabledAt(diagnosticPath);
        if (enabled==requested) return;
        enabled=requested;
        paused=false;
        timeline=Timeline{};
        if (enabled) {
            subscribe();
            sample("diagnostics-on");
        } else {
            sd_event_source_set_enabled(timer,SD_EVENT_OFF);
            unsubscribe();
            report("event=diagnostics-off");
        }
    }
    bool attachThreshold() {
        // A new watch cannot see writes from before it was registered.
        // Exclude helpers until stale guards have been removed, so a new
        // write cannot lose its guard. Keep verified temporary charging.
        Lock lock;
        threshold=inotify_add_watch(fd,thresholdPath.c_str(),IN_MODIFY|IN_DELETE_SELF|IN_MOVE_SELF);
        if (threshold<0 && errno==ENOENT) return false;
        require(threshold>=0,"Ошибка наблюдения за BAT0");
        Device device;
        device.stageSave(0);
        device.clearPendingFull();
        return true;
    }
    void attach() {
        if (!attachThreshold()) {
            // As in the original watcher, retry only while the driver attribute is missing.
            check(sd_event_add_time_relative(loop,&retry,CLOCK_MONOTONIC,5000000,100000,
                [](sd_event_source *,uint64_t,void *ctx) {
                    auto &w=*static_cast<Watch *>(ctx);
                    w.retry=sd_event_source_unref(w.retry);
                    try {w.attach();} catch (...) {sd_event_exit(w.loop,1);}
                    return 0;
                },this));
            return;
        }
        continuous=aligned();
        if (!continuous) report("op=watch stage=conflict action=watch-gap");
        std::cout<<"BAT0 watch ready"<<std::endl;
        report("op=watch stage=ready");
    }
    void adopt() {
        importRetry=sd_event_source_unref(importRetry);
        if (!pending) return;
        const auto result=import(*pending);
        if (result!=ImportResult::retry) {
            pending.reset();
            continuous=result==ImportResult::processed;
            return;
        }
        // Only retry a recorded write on the same watch. No idle polling.
        constexpr uint64_t delays[]={250000,1000000,3000000};
        if (failures>=std::size(delays)) return;
        check(sd_event_add_time_relative(loop,&importRetry,CLOCK_MONOTONIC,delays[failures++],10000,
            [](sd_event_source *,uint64_t,void *ctx) {
                auto &w=*static_cast<Watch *>(ctx);
                try { w.adopt(); } catch (...) { sd_event_exit(w.loop,1); }
                return 0;
            },this));
    }
    void receive() {
        std::vector<char> buffer;
        ssize_t n;
        {
            // Snapshot all queued records under the helper's lock. A fixed
            // buffer can split a guarded write from its completion marker.
            Lock lock;
            int bytes=0;
            require(ioctl(fd,FIONREAD,&bytes)==0 && bytes>=0 && bytes<=8*1024*1024,
                    "Ошибка определения размера очереди BAT0");
            if (!bytes) return;
            buffer.resize(bytes);
            n=read(fd,buffer.data(),buffer.size());
            if (n<0 && (errno==EINTR || errno==EAGAIN)) return;
        }
        require(n>0,"Ошибка чтения событий BAT0");
        bool modified=false,detached=false,settings=false,barrier=false;
        bool helperFinished=false,laterWrite=false;
        for (ssize_t pos=0;pos<n;) {
            auto *event=reinterpret_cast<const inotify_event*>(buffer.data()+pos);
            require(!(event->mask&IN_Q_OVERFLOW),"Переполнена очередь BAT0");
            if (event->wd==syncWatch && (event->mask&IN_CLOSE_WRITE)) barrier=true;
            if (event->wd==syncWatch && (event->mask&IN_CLOSE_NOWRITE)) {
                helperFinished=modified;
                laterWrite=false;
            }
            if (event->wd==threshold) {
                detached|=event->mask&(IN_DELETE_SELF|IN_MOVE_SELF|IN_IGNORED);
                if (event->mask&IN_MODIFY) {
                    modified=true;
                    laterWrite=helperFinished;
                }
            }
            if (event->wd==config && event->len && diagnosticPath.filename()==event->name)
                settings=true;
#ifdef PX13_FIXTURE
            if (event->len && (event->wd==acFixture || event->wd==batFixture)) {
                if (!strcmp(event->name,"sleep")) transition(true,true);
                else if (!strcmp(event->name,"resume")) transition(true,false);
                else if (!strcmp(event->name,"shutdown")) transition(false,true);
                else if (thresholdPath.filename()!=event->name) sample();
            }
#endif
            pos+=sizeof(inotify_event)+event->len;
        }
        if (settings) configure();
        if (detached) {
            importRetry=sd_event_source_unref(importRetry);
            pending.reset();
            inotify_rm_watch(fd,threshold);
            report("op=watch stage=detached");
            attach();
        } else if (modified) {
            // Only the latest value can still be read from BAT0.
            pending.emplace().superseded=laterWrite;
            failures=0;
            adopt();
            sample("threshold-write");
        }
        // Once the timed retries are spent, a wake request can retry the
        // outstanding write even if no further BAT0 event arrives.
        if (barrier && !modified && pending && threshold>=0) adopt();
        // Acknowledge only after prior BAT0 events on this same inotify queue.
        // Our descriptor stays open, so truncation does not signal CLOSE_WRITE.
        if (barrier && !pending && threshold>=0 && !detached) {
            if (!continuous) continuous=aligned();
            if (!continuous) report("op=watch stage=conflict action=skip-watch-gap");
            require(ftruncate(syncFile,continuous ? 0 : 1)==0,"Ошибка подтверждения синхронизации BAT0");
        }
    }
public:
    Watch(ImportResult (*adopt)(WriteNotice &),bool (*matches)()):import(adopt),aligned(matches) {}
    ~Watch() {
        unsubscribe();
        sd_event_source_unref(importRetry);
        sd_event_source_unref(retry);
        sd_event_source_unref(timer);
        sd_event_unref(loop);
        if (fd>=0) close(fd);
        if (syncFile>=0) close(syncFile);
    }
    void run() {
        check(sd_event_default(&loop));
        fd=inotify_init1(IN_CLOEXEC|IN_NONBLOCK);
        require(fd>=0,"Не удалось создать inotify");
        syncFile=open(syncPath.c_str(),O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
        require(syncFile>=0 && flock(syncFile,LOCK_EX|LOCK_NB)==0,"Ошибка блокировки наблюдателя BAT0");
        syncWatch=inotify_add_watch(fd,syncPath.c_str(),IN_CLOSE_WRITE|IN_CLOSE_NOWRITE);
        require(syncWatch>=0,"Ошибка синхронизации наблюдателя BAT0");
        config=inotify_add_watch(fd,configPath.parent_path().c_str(),IN_CREATE|IN_DELETE|IN_MOVED_TO|IN_MOVED_FROM);
        if (config<0) report("event=config-watch-unavailable",true);
        check(sd_event_add_io(loop,nullptr,fd,EPOLLIN,[](sd_event_source *,int,uint32_t,void *ctx){
            auto &w=*static_cast<Watch *>(ctx);
            try {w.receive();} catch (const std::exception &e) {
                report(std::string("op=watch stage=error reason=")+e.what(),true);
                sd_event_exit(w.loop,1);
            }
            return 0;
        },this));
        check(sd_event_add_time(loop,&timer,CLOCK_MONOTONIC,0,5000,
            [](sd_event_source *,uint64_t,void *ctx){static_cast<Watch *>(ctx)->sample();return 0;},this));
        check(sd_event_source_set_enabled(timer,SD_EVENT_OFF));
        for (int sig:{SIGTERM,SIGINT})
            check(sd_event_add_signal(loop,nullptr,sig|SD_EVENT_SIGNAL_PROCMASK,
                [](sd_event_source *,const signalfd_siginfo *,void *ctx) {
                    auto &w=*static_cast<Watch *>(ctx);
                    w.sample("watch-stop",false);
                    return sd_event_exit(w.loop,0);
                },this));
        attach();
        configure();
        require(sd_event_loop(loop)==0,"Наблюдение за BAT0 остановлено с ошибкой");
    }
};
}
