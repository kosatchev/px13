#define PX13_TEST
#include "../src/daemon.cpp"
#include <sys/socket.h>
#include <thread>
#include <atomic>
#define CHECK(...) require((__VA_ARGS__), "Ошибка проверки " #__VA_ARGS__)
#include "fake.h"

std::atomic<bool> battery=false,conflict=false;
std::atomic<int> selected=1;
std::atomic<int> preparingForSleep=0;
std::atomic<int> sleepReads=0;
enum class Api { current, unknownProperty, invalidArgs, denied, unavailable };
std::atomic<Api> api=Api::current;
std::atomic<int> legacyReads=0;
std::atomic<int> editDuringPowerQuery=-1;
std::atomic<const char *> timeoutProperty=nullptr;
std::atomic<const char *> inhibitError=nullptr;
int property(sd_bus*,const char*,const char*,const char *name,sd_bus_message *out,void*,sd_bus_error *error) {
    if (const char *key=timeoutProperty.load(); key && !strcmp(key,name))
        return sd_bus_error_set_const(error,SD_BUS_ERROR_TIMEOUT,"Power service timeout");
    if (!strcmp(name,"PreparingForSleep")) {
        ++sleepReads;
        int preparing=preparingForSleep;
        if (preparing<0) return sd_bus_error_set_const(error,SD_BUS_ERROR_FAILED,"Unavailable");
        return sd_bus_message_append(out,"b",preparing);
    }
    if (!strcmp(name,"OnBattery")) {
        int cap=editDuringPowerQuery.exchange(-1);
        if (cap>=0) {
            auto next=config();
            if (cap) next.mains.caps[1]=cap;
            else next.mains.enabled=false;
            atomicFile(configFile,encode(next));
        }
        return sd_bus_message_append(out,"b",int(battery));
    }
    if (!strcmp(name,"ActiveProfile")) {
        const char *profilesList[]={"power-saver","balanced","performance"};
        return sd_bus_message_append(out,"s",profilesList[selected]);
    }
    if (!strcmp(name,"Actions")) {
        ++legacyReads;
        if (api==Api::unavailable) return sd_bus_error_set_const(error,SD_BUS_ERROR_ACCESS_DENIED,"Denied");
        return sd_bus_message_append(out,"as",2,"trickle_charge",conflict ? "amdgpu_dpm" : "amdgpu_panel_power");
    }
    if (api==Api::denied) return sd_bus_error_set_const(error,SD_BUS_ERROR_ACCESS_DENIED,"Denied");
    if (api!=Api::current)
        return sd_bus_error_set_const(error,api==Api::unknownProperty ? SD_BUS_ERROR_UNKNOWN_PROPERTY :
                                      SD_BUS_ERROR_INVALID_ARGS,"No such property “ActionsInfo”");
    return sd_bus_message_append(out,"aa{sv}",1,2,"Action","s","amdgpu_dpm","Enabled","b",int(conflict));
}
int inhibitMock(sd_bus_message *msg,void*,sd_bus_error *error) {
    if (const char *name=inhibitError.exchange(nullptr))
        return sd_bus_error_set_const(error,name,"Inhibit failed");
    return sd_bus_reply_method_return(msg,"h",STDOUT_FILENO);
}
static void checkTransitions(Daemon<Fake> &d) {
    // Four policies, six starting states, six destinations. A state
    // combines the power source with one of the three KDE profiles.
    auto switchTo=[&](int state) {
        d.dev.ac=state<3;
        battery=!d.dev.ac;
        selected=state%3;
        d.refresh();
    };
    for (int mask=0;mask<4;++mask) {
        Config c;
        c.mains.enabled=mask&1;
        c.battery.enabled=mask&2;
        c.battery.caps={850,1250,1550};
        d.apply("save",saveRequest(c,d.settings));
        auto verify=[&](int state) {
            const auto &p=c.policy(state<3);
            const int cap=p.enabled ? p.caps[state%3] : 0;
            CHECK(d.dev.s==(cap ? State{"manual",600,cap} : stock));
            CHECK(!d.timer && !d.trial && !d.retry && !d.paused && (d.inhibitor>=0)==bool(cap));
        };
        for (int from=0;from<6;++from) for (int to=0;to<6;++to) {
            switchTo(from);
            verify(from);
            const int writes=d.dev.writes;
            switchTo(from);
            CHECK(writes==d.dev.writes);
            d.apply(from<3 ? "trial" : "trial-battery","1850");
            CHECK(d.timer && d.trial==1850 && d.dev.s.high==1850);
            switchTo(to);
            if (from==to) {
                CHECK(d.timer && d.trial==1850 && d.dev.s.high==1850);
                check(sd_event_source_set_time(d.timer,1));
                CHECK(sd_event_run(d.loop,1000000)>0);
            }
            verify(to);
            preparingForSleep=1;
            d.checkSleep();
            CHECK(d.dev.s==stock && d.inhibitor<0);
            preparingForSleep=0;
            d.checkSleep();
            verify(to);
            d.dev.ac=!d.dev.ac; // AC0 changes before UPower.
            d.refresh();
            CHECK(d.dev.s==stock);
            battery=!d.dev.ac;
            d.refresh();
            verify((to+3)%6);
        }
    }
}
int main() {
    int pair[2];
    CHECK(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair));
    sd_bus *server=nullptr;
    check(sd_bus_new(&server));
    check(sd_bus_set_fd(server,pair[0],pair[0]));
    sd_id128_t id;
    check(sd_id128_randomize(&id));
    check(sd_bus_set_server(server,1,id));
    check(sd_bus_set_trusted(server,1));
    const bool restricted=getenv("PX13_TEST_NO_FD")!=nullptr;
    if (restricted) check(sd_bus_set_anonymous(server,1));
    static const sd_bus_vtable pp[]={
        SD_BUS_VTABLE_START(0),
        SD_BUS_PROPERTY("ActiveProfile","s",property,0,0),
        SD_BUS_PROPERTY("ActionsInfo","aa{sv}",property,0,0),
        SD_BUS_PROPERTY("Actions","as",property,0,0),
        SD_BUS_VTABLE_END
    };
    static const sd_bus_vtable up[]={
        SD_BUS_VTABLE_START(0),
        SD_BUS_PROPERTY("OnBattery","b",property,0,0),
        SD_BUS_VTABLE_END
    };
    static const sd_bus_vtable logind[]={
        SD_BUS_VTABLE_START(0),
        SD_BUS_PROPERTY("PreparingForSleep","b",property,0,0),
        SD_BUS_METHOD("Inhibit","ssss","h",inhibitMock,SD_BUS_VTABLE_UNPRIVILEGED),
        SD_BUS_VTABLE_END
    };
    check(sd_bus_add_object_vtable(server,nullptr,ppPath,profiles,pp,nullptr));
    check(sd_bus_add_object_vtable(server,nullptr,powerPath,power,up,nullptr));
    check(sd_bus_add_object_vtable(server,nullptr,loginPath,manager,logind,nullptr));
    check(sd_bus_negotiate_fds(server,1));
    check(sd_bus_start(server));
    std::jthread peer([server](std::stop_token token){
        while (!token.stop_requested()) {
            int rc=sd_bus_process(server,nullptr);
            if(rc<0) std::cerr<<"server "<<strerror(-rc)<<"\n";
            if (rc<0 || (!rc && sd_bus_wait(server,20000)<0)) break;
        }
        sd_bus_close_unref(server);
    });
    Daemon<Fake> d;
    if (restricted) { d.inhibitor=dup(STDOUT_FILENO); CHECK(d.inhibitor>=0); }
    check(sd_event_default(&d.loop));
    check(sd_bus_new(&d.bus));
    check(sd_bus_set_fd(d.bus,pair[1],pair[1]));
    check(sd_bus_set_method_call_timeout(d.bus,1000000));
    check(sd_bus_negotiate_fds(d.bus,1));
    check(sd_bus_start(d.bus));
    // A one-shot trial from a fresh install must not enable or save automation.
    d.refresh();
    CHECK(!d.settings.mains.enabled && !d.dev.writes && !d.dev.r);
    fs::create_hard_link(statusPath,"previous-status");
    d.refresh();
    CHECK(fs::equivalent(statusPath,"previous-status"));
    fs::remove(statusPath);
    d.refresh();
    CHECK(readText(statusPath)==readText("previous-status"));
    CHECK(!px13::acOnline().has_value());
    fs::create_directory("AC0");
    for (auto v:{"","2","01","1\n0","0x"}) {
        atomicFile("AC0/online",v);
        CHECK(!px13::acOnline().has_value());
    }
    atomicFile("AC0/online","0\n");
    CHECK(px13::acOnline()==false);
    atomicFile("AC0/online","1\n");
    CHECK(px13::acOnline()==true);
    auto verifyTrial=[&](int limit) {
        d.apply("trial",std::to_string(limit));
        CHECK(d.timer && d.dev.s.high==limit && !d.settings.mains.enabled);
    };
    verifyTrial(2000);
    const int writes=d.dev.writes;
    d.apply("logging","on");
    CHECK(d.timer && d.trial==2000 && px13::enabledAt(loggingPath));
    d.apply("logging","off");
    CHECK(d.timer && d.dev.writes==writes && !fs::exists(configFile) && !px13::enabledAt(loggingPath));
    check(sd_event_source_set_time(d.timer,1));
    check(sd_event_run(d.loop,1000000));
    CHECK(!d.timer && !d.trial && !d.dev.r && d.dev.s==stock);
    CHECK(d.inhibitor<0);
    auto fire=[&](sd_event_source *source) {
        CHECK(source);
        check(sd_event_source_set_time(source,1));
        CHECK(sd_event_run(d.loop,1000000)>0);
    };
    for (int scenario:{0,1,2,3}) {
        verifyTrial(2000);
        d.dev.failures=scenario==1 ? 5 : 2;
        fire(d.timer);
        CHECK(!d.timer && d.retry && d.attempts==1 && d.dev.s.high==2000);
        const auto count=d.dev.writes;
        if (scenario==2) d.dev.s.high=1800;
        if (scenario==3) d.dev.s=stock;
        fire(d.retry);
        if (!scenario) CHECK(d.dev.s==stock && !d.paused && !d.dev.r);
        if (scenario==1) {
            CHECK(d.attempts==2);
            fire(d.retry);
            CHECK(d.attempts==3);
            fire(d.retry);
            CHECK(d.paused && d.dev.r && readText(statusPath).find("Не удалось снять")!=std::string::npos);
        }
        if (scenario>=2) CHECK(d.paused && !d.dev.r && count==d.dev.writes);
        CHECK(!d.retry && d.inhibitor<0);
        if (scenario==2) d.dev.s=stock;
        d.apply("save",saveRequest(Config{},d.settings));
        CHECK(d.dev.s==stock && !d.dev.r);
        fs::remove(configFile);
    }
    verifyTrial(1500);
    d.dev.ac=false;
    d.refresh();
    CHECK(!d.timer && !d.trial && !d.dev.r && d.dev.s==stock);
    auto rejectTrial=[&](const char *cap) {
        int writes=d.dev.writes;
        bool rejected=false;
        try {d.apply("trial",cap);} catch (const std::runtime_error &) {rejected=true;}
        CHECK(rejected && !d.timer && !d.trial && d.dev.writes==writes);
    };
    rejectTrial("2000");
    d.dev.ac=true;
    rejectTrial("2001");
    CHECK(!d.settings.mains.enabled && !fs::exists(configFile));
    std::cout<<"PASS default off, trial timeout, unplug, battery refusal, 50 MHz step\n";
    CHECK(!legacyReads);
    auto rejectSave=[&] {
        bool rejected=false;
        try {d.apply("save-log-on",saveRequest(decode("v2 1 1500 2000 0 0 0 0 0 0 0"),d.settings));}
        catch (const std::runtime_error &) {rejected=true;}
        CHECK(!px13::enabledAt(loggingPath) && rejected && d.settings==Config{} && !fs::exists(configFile) && d.dev.s==stock);
    };
    api=Api::denied;
    rejectSave();
    CHECK(!legacyReads);
    api=Api::unavailable;
    rejectSave();
    api=Api::unknownProperty;
    CHECK(clearDpm(d.bus));
    api=Api::invalidArgs;
    conflict=true;
    rejectSave();
    conflict=false;
    d.apply("save-log-on",saveRequest(decode("v2 1 1500 2000 0 0 0 0 0 0 0"),d.settings));
    CHECK(px13::enabledAt(loggingPath));
    d.apply("logging","off");
    CHECK(legacyReads==4 && config().mains.enabled && !config().battery.enabled);
    api=Api::current;
    CHECK(d.dev.s.high==2000 && config()==d.settings);
    {
        const auto initial=d.settings;
        auto newer=initial,stale=initial;
        newer.battery.enabled=true;
        newer.battery.caps[1]=1300;
        stale.mains.caps[1]=1800;
        d.apply("save",saveRequest(newer,initial));
        d.apply("trial","1850");
        const auto writesBefore=d.dev.writes;
        for (auto payload:{saveRequest(stale,initial),encode(stale)}) {
            bool refused=false;
            try { d.apply("save-log-on",payload); }
            catch (const std::runtime_error &) {refused=true;}
            CHECK(refused && !px13::enabledAt(loggingPath) && d.timer && d.trial==1850);
            CHECK(d.dev.writes==writesBefore && config()==newer && d.settings==newer);
        }
        d.apply("save",saveRequest(initial,newer));
    }
    d.apply("trial","1850");
    CHECK(d.dev.s.high==1850 && d.timer);
    check(sd_event_source_set_time(d.timer,1));
    check(sd_event_run(d.loop,1000000));
    CHECK(!d.timer && d.dev.s.high==2000);
    // Fail once in each reset/apply write at the end of a trial. No
    // external AC or profile notification should be needed to recover.
    for (int position=1;position<=6;++position) {
        d.apply("trial","1850");
        d.dev.fail=d.dev.writes+position;
        fire(d.timer);
        CHECK(d.dev.s==stock && d.retry && !d.timer && d.inhibitor<0);
        fire(d.retry);
        CHECK(!d.retry && !d.attempts && d.dev.s.high==2000 && d.dev.r && !d.paused);
    }
    for (int scenario:{0,1,2,3,4}) {
        d.apply("trial","1850");
        d.dev.fail=d.dev.writes+1;
        fire(d.timer);
        int before=d.dev.writes;
        if (scenario==0) selected=0;
        if (scenario==1) {d.dev.ac=false; battery=true;}
        if (scenario==2) d.dev.s={"manual",600,1700};
        if (scenario==4) atomicFile(configFile,encode(Config{}));
        if (scenario==3) {
            for (int n=1;n<=3;++n) {
                CHECK(d.attempts==unsigned(n));
                d.dev.fail=d.dev.writes+1;
                fire(d.retry);
            }
            CHECK(!d.retry && d.paused && d.dev.s==stock && d.inhibitor<0);
        } else fire(d.retry);
        if (scenario==0) CHECK(d.dev.s.high==1500);
        if (scenario==1) CHECK(d.dev.s==stock && d.dev.writes==before);
        if (scenario==2) CHECK(d.paused && d.dev.writes==before && d.dev.s.high==1700);
        if (scenario==2) d.dev.s=stock;
        if (scenario==4) {
            CHECK(d.paused && d.dev.s==stock && d.dev.writes==before);
            atomicFile(configFile,encode(d.settings));
        }
        selected=1; d.dev.ac=true; battery=false;
        d.apply("save",saveRequest(d.settings,d.settings));
        CHECK(!d.paused && d.dev.s.high==2000);
    }
    selected=0;
    auto profileSignal=[&](const char *name) {
        Message sig;
        check(sd_bus_message_new_signal(d.bus,&sig.p,ppPath,"org.freedesktop.DBus.Properties","PropertiesChanged"));
        check(sd_bus_message_append(sig.p,"sa{sv}as",profiles,1,name,"s","power-saver",0));
        check(sd_bus_message_seal(sig.p,42,0));
        check(sd_bus_message_rewind(sig.p,true));
        Daemon<Fake>::changed(sig.p,&d,nullptr);
    };
    profileSignal("Unrelated");
    CHECK(d.dev.s.high==2000);
    profileSignal("ActiveProfile");
    CHECK(d.dev.s.high==1500);
    d.refresh();
    CHECK(d.dev.s.high==1500);
    preparingForSleep=1;
    d.checkSleep();
    CHECK(d.dev.s==stock);
    preparingForSleep=0;
    d.checkSleep();
    CHECK(d.dev.s.high==1500);
    battery=true;
    d.refresh();
    CHECK(d.dev.s==stock);
    auto n=d.dev.writes;
    d.refresh();
    CHECK(n==d.dev.writes);
    battery=false;
    d.refresh();
    CHECK(d.dev.s.high==1500);
    conflict=true;
    d.refresh();
    CHECK(d.dev.s==stock);
    conflict=false;
    d.refresh();
    CHECK(d.dev.s.high==1500);
    for (int scenario:{0,1,2}) {
        if (scenario==2) {
            selected=2;
            d.refresh();
            d.apply("trial","1850");
        }
        d.dev.s=stock; // A different controller returned the GPU to auto.
        const int before=d.dev.writes;
        if (scenario==0) selected=2; // An unlimited profile.
        if (scenario==1) {d.dev.ac=false; battery=true;} // Disabled source.
        if (scenario==2) {
            check(sd_event_source_set_time(d.timer,1));
            check(sd_event_run(d.loop,1000000));
        } else d.refresh();
        CHECK(d.paused && !d.dev.r && !d.timer && d.inhibitor<0);
        selected=0;
        d.dev.ac=true;
        battery=false;
        d.refresh();
        CHECK(d.dev.writes==before && d.dev.s==stock);
        d.apply("save",saveRequest(d.settings,d.settings));
        CHECK(!d.paused && d.dev.s.high==1500);
    }
    auto sleepSignal=[&](bool going) {
        Message sig;
        check(sd_bus_message_new_signal(d.bus,&sig.p,loginPath,manager,"PrepareForSleep"));
        check(sd_bus_message_append(sig.p,"b",int(going)));
        check(sd_bus_message_seal(sig.p,42,0));
        check(sd_bus_message_rewind(sig.p,true));
        Daemon<Fake>::sleepEvent(sig.p,&d,nullptr);
    };
    auto loginOwner=[&](const char *old,const char *next) {
        Message sig;
        check(sd_bus_message_new_signal(d.bus,&sig.p,"/org/freedesktop/DBus","org.freedesktop.DBus","NameOwnerChanged"));
        check(sd_bus_message_append(sig.p,"sss",login,old,next));
        check(sd_bus_message_seal(sig.p,43,0));
        check(sd_bus_message_rewind(sig.p,true));
        Daemon<Fake>::owner(sig.p,&d,nullptr);
    };
    // Either edge can be lost. Power events can confirm the end of a
    // known sleep, but cannot override a missing owner or a pending probe.
    for (bool restart:{false,true}) {
        d.apply("trial","1850");
        preparingForSleep=1;
        if (restart) loginOwner(":1.2",":1.3");
        else sleepSignal(true);
        const auto count=d.dev.writes;
        profileSignal("ActiveProfile");
        CHECK(d.sleeping && !d.trial && !d.timer && d.dev.s==stock && d.dev.writes==count);
        preparingForSleep=0;
        profileSignal("Unrelated");
        CHECK(d.sleeping);
        profileSignal("ActiveProfile");
        CHECK(!d.sleeping && d.dev.s.high==1500 && !d.trial && !d.sleepProbe);
        const int reads=sleepReads;
        d.refresh();
        CHECK(sleepReads==reads);
    }
    loginOwner(":1.2","");
    const int reads=sleepReads;
    d.refresh();
    CHECK(d.sleeping && d.dev.s==stock && sleepReads==reads);
    preparingForSleep=-1;
    loginOwner("",":1.3");
    preparingForSleep=0;
    d.refresh();
    CHECK(d.sleeping && d.sleepProbe && sleepReads==reads+1);
    fire(d.sleepProbe);
    CHECK(!d.sleeping && d.dev.s.high==1500);
    // A temporary read error on wake has no write to roll back. Retry
    // the whole decision, including the legacy provider and current AC0.
    for (auto key:{"OnBattery","ActiveProfile","ActionsInfo","Actions"}) {
        sleepSignal(true);
        api=!strcmp(key,"Actions") ? Api::invalidArgs : Api::current;
        timeoutProperty=key;
        sleepSignal(false);
        CHECK(!d.sleeping && d.dev.s==stock && d.retry && d.attempts==1 && d.inhibitor<0);
        timeoutProperty=nullptr;
        selected=1;
        fire(d.retry);
        CHECK(!d.retry && !d.attempts && !d.paused && d.dev.s.high==2000);
        selected=0;
        api=Api::current;
        d.refresh();
    }
    // Read the same AC0 fixture as Device, including the final power check
    // after committing a limit. A failed check must also undo that limit.
    d.dev.readAc=[] { return Device{}.online(); };
    for (bool late:{false,true}) {
        sleepSignal(true);
        const auto count=d.dev.writes;
        if (late) d.dev.onActive=[] { atomicFile("AC0/online",""); };
        else atomicFile("AC0/online","");
        sleepSignal(false);
        CHECK(d.retry && d.attempts==1 && d.inhibitor<0 && d.dev.s==stock && !d.dev.r);
        CHECK((d.dev.writes!=count)==late);
        atomicFile("AC0/online",late ? "0\n" : "1\n");
        battery=late;
        selected=1;
        fire(d.retry);
        CHECK(!d.retry && !d.attempts && !d.paused);
        CHECK(d.dev.s==(late ? stock : State{"manual",600,2000}));
        atomicFile("AC0/online","1\n");
        battery=false;
        selected=0;
        d.refresh();
    }
    // Inhibit timeouts share the recovery budget. Permission errors must
    // stop immediately, even when a previous timeout was retryable.
    sleepSignal(true);
    const auto beforeInhibit=d.dev.writes;
    inhibitError=SD_BUS_ERROR_NO_REPLY;
    sleepSignal(false);
    CHECK(!inhibitError && d.retry && d.attempts==1 && d.inhibitor<0 && d.dev.writes==beforeInhibit);
    selected=1;
    fire(d.retry);
    CHECK(!d.retry && !d.attempts && d.inhibitor>=0 && d.dev.s.high==2000);
    sleepSignal(true);
    const auto beforeDenial=d.dev.writes;
    atomicFile("AC0/online","");
    sleepSignal(false);
    CHECK(d.retry && d.attempts==1);
    atomicFile("AC0/online","1\n");
    inhibitError=SD_BUS_ERROR_TIMEOUT;
    fire(d.retry);
    CHECK(!inhibitError && d.retry && d.attempts==2 && d.inhibitor<0);
    inhibitError=SD_BUS_ERROR_ACCESS_DENIED;
    fire(d.retry);
    CHECK(!inhibitError && !d.retry && !d.attempts && d.inhibitor<0 && d.dev.writes==beforeDenial);
    CHECK(GpuStatus::decode(readText(statusPath)).state==GpuState::error);
    d.dev.readAc=nullptr;
    selected=0;
    d.refresh();
    // On wake the PCI device can be known before its control files are
    // readable. Use the actual AMDGPU parser up to the first write.
    fs::create_directory("card");
    const auto table="OD_SCLK:\n0: 600Mhz\n1: 2900Mhz\nOD_RANGE:\nSCLK: 600Mhz 2900Mhz\n";
    enum class GpuRead { missing, empty, mode, invalid, exhausted, unplug, foreign };
    for (auto path:{GpuRead::missing,GpuRead::empty,GpuRead::mode,GpuRead::invalid,
                    GpuRead::exhausted,GpuRead::unplug,GpuRead::foreign}) {
        sleepSignal(true);
        const auto count=d.dev.writes;
        atomicFile("card/power_dpm_force_performance_level",path==GpuRead::mode ? "\n" : "auto\n");
        atomicFile("card/pp_od_clk_voltage",path==GpuRead::mode ? table :
            path==GpuRead::invalid ? "OD_SCLK:0:600Mhz1:2900MhzOD_RANGE:SCLK:600Mhz3000Mhz" : "");
        if (path==GpuRead::missing) fs::remove("card/pp_od_clk_voltage");
        d.dev.readState=[] {return Device::stateAt("card");};
        sleepSignal(false);
        CHECK(!d.sleeping && d.dev.s==stock && d.dev.writes==count && !d.dev.r && d.inhibitor<0);
        if (path==GpuRead::invalid || path==GpuRead::exhausted) {
            if (path==GpuRead::exhausted) {
                for (unsigned i=1;i<=3;i++) {
                    CHECK(d.retry && d.attempts==i);
                    timeoutProperty=i==1 ? "OnBattery" : nullptr;
                    fire(d.retry);
                }
            }
            CHECK(!d.retry && !d.attempts && !d.paused && d.dev.writes==count && d.inhibitor<0);
            CHECK(GpuStatus::decode(readText(statusPath)).state==GpuState::error);
            d.dev.readState=nullptr;
            d.refresh();
            continue;
        }
        CHECK(d.retry && d.attempts==1);
        atomicFile("card/pp_od_clk_voltage",table);
        atomicFile("card/power_dpm_force_performance_level","auto\n");
        CHECK(d.dev.state()==stock);
        d.dev.readState=nullptr;
        selected=1;
        if (path==GpuRead::unplug) {d.dev.ac=false;battery=true;}
        if (path==GpuRead::foreign) d.dev.s={"manual",600,1700};
        fire(d.retry);
        CHECK(!d.retry && !d.attempts && !d.trial);
        if (path==GpuRead::unplug || path==GpuRead::foreign) {
            CHECK(d.dev.writes==count && d.inhibitor<0 && !d.dev.r);
            CHECK(d.dev.s==(path==GpuRead::foreign ? State{"manual",600,1700} : stock));
            CHECK(bool(d.paused)==(path==GpuRead::foreign));
            d.dev.ac=true;
            battery=false;
            d.dev.s=stock;
        } else CHECK(!d.paused && d.dev.s.high==2000 && d.inhibitor>=0);
        selected=0;
        if (d.paused) d.apply("save",saveRequest(d.settings,config()));
        else d.refresh();
    }
    enum class DuringReadRetry { exhausted, dpm, denied, disagreement, unplug, sleep, edit, foreign };
    for (auto path:{DuringReadRetry::exhausted,DuringReadRetry::dpm,DuringReadRetry::denied,
                    DuringReadRetry::disagreement,DuringReadRetry::unplug,DuringReadRetry::sleep,
                    DuringReadRetry::edit,DuringReadRetry::foreign}) {
        sleepSignal(true);
        timeoutProperty="OnBattery";
        sleepSignal(false);
        CHECK(d.retry && d.dev.s==stock);
        const auto count=d.dev.writes;
        if (path==DuringReadRetry::exhausted) {
            for (unsigned i=1;i<=3;i++) {
                CHECK(d.attempts==i);
                fire(d.retry);
            }
            CHECK(GpuStatus::decode(readText(statusPath)).state==GpuState::error);
        } else {
            timeoutProperty=nullptr;
            if (path==DuringReadRetry::dpm) conflict=true;
            if (path==DuringReadRetry::denied) api=Api::denied;
            if (path==DuringReadRetry::disagreement) battery=true;
            if (path==DuringReadRetry::unplug) { d.dev.ac=false; battery=true; }
            if (path==DuringReadRetry::edit) atomicFile(configFile,encode(Config{}));
            if (path==DuringReadRetry::foreign) d.dev.s={"manual",600,1700};
            if (path==DuringReadRetry::sleep) sleepSignal(true);
            else fire(d.retry);
        }
        CHECK(!d.retry && !d.attempts && d.dev.writes==count);
        if (path==DuringReadRetry::edit || path==DuringReadRetry::foreign) {
            CHECK(d.paused && d.dev.s==(path==DuringReadRetry::edit ? stock : State{"manual",600,1700}));
            d.dev.s=stock;
            d.apply("save",saveRequest(d.settings,config()));
            CHECK(!d.paused && d.dev.s.high==1500);
            continue;
        }
        CHECK(!d.paused && d.dev.s==stock);
        timeoutProperty=nullptr;
        conflict=false;
        api=Api::current;
        battery=false;
        d.dev.ac=true;
        if (path==DuringReadRetry::sleep) sleepSignal(false);
        else profileSignal("ActiveProfile");
        CHECK(d.dev.s.high==1500 && !d.retry);
    }
    // The start signal can predate our subscription. Exercise the initial
    // property read, split/direct owner changes and a temporary read error.
    for (int path:{0,1,2,3}) {
        d.apply("trial","1850");
        preparingForSleep=path==3 ? -1 : 1;
        if (path==0) d.checkSleep();
        if (path==1) {
            loginOwner(":1.2","");
            profileSignal("ActiveProfile");
            CHECK(d.sleeping && d.dev.s==stock);
            rejectTrial("1650");
            loginOwner("",":1.3");
        }
        if (path==2) loginOwner(":1.2",":1.3");
        if (path==3) {
            d.checkSleep();
            CHECK(d.sleeping && d.sleepProbe && d.dev.s==stock);
            rejectTrial("1650");
            preparingForSleep=1;
            fire(d.sleepProbe);
        }
        CHECK(d.sleeping && !d.sleepProbe && !d.timer && !d.trial && d.inhibitor<0);
        CHECK(d.dev.s==stock && GpuStatus::decode(readText(statusPath)).state==GpuState::sleeping);
        CHECK(readText(statusPath).find("Сон ·")!=std::string::npos);
        rejectTrial("1650");
        preparingForSleep=0;
        sleepSignal(false);
        CHECK(!d.sleeping && d.dev.s.high==1500 && d.inhibitor>=0);
    }
    d.apply("trial","1850");
    sleepSignal(false);
    CHECK(!d.trial && !d.timer && d.dev.s.high==1500);
    for (int path:{0,1,2,3,4}) {
        sleepSignal(true);
        loginOwner(":1.2","");
        CHECK(d.sleeping && !d.sleepProbe && d.dev.s==stock && d.inhibitor<0);
        bool denied=false;
        try {d.apply("save",saveRequest(Config{},d.settings));}
        catch (const std::runtime_error &) {denied=true;}
        CHECK(denied && d.settings.mains.enabled && config()==d.settings);
        preparingForSleep=path<2 ? path : -1;
        loginOwner("",":1.3");
        if (path==1) {
            CHECK(d.sleeping && !d.sleepProbe && d.dev.s==stock);
            sleepSignal(false);
        } else if (path>=2) {
            CHECK(d.sleeping && d.sleepProbe && d.dev.s==stock);
            if (path==4) {
                for (int i=0;i<3;i++) fire(d.sleepProbe);
                CHECK(d.sleeping && !d.sleepProbe && d.dev.s==stock);
            }
            preparingForSleep=0;
            if (path==2) fire(d.sleepProbe);
            if (path==3) sleepSignal(false);
            if (path==4) profileSignal("ActiveProfile");
        }
        CHECK(!d.sleeping && !d.sleepProbe && !d.probeAttempts && d.dev.s.high==1500 && d.inhibitor>=0);
    }
    // A changed file is a configuration conflict even if the device is
    // ours. Neither a fresh trial nor sleep can authorize the old profile.
    selected=1;
    d.refresh();
    const auto original=d.settings;
    // Saving a stale draft can be the first event that reveals an
    // external edit. Do not wait for a later power or timer event.
    for (auto cmd:{"save","save-log-on","save-log-off"}) for (bool trial:{false,true}) {
        const bool logging=!strcmp(cmd,"save-log-off");
        d.apply("logging",logging?"on":"off");
        if (trial) d.apply("trial","1850");
        auto external=original;
        external.mains.enabled=false;
        atomicFile(configFile,encode(external));
        if (trial) d.dev.fail=d.dev.writes+1;
        bool refused=false;
        try {d.apply(cmd,saveRequest(original,original));}
        catch (const std::runtime_error &) {refused=true;}
        CHECK(refused && d.paused && !d.timer && !d.trial);
        CHECK(config()==external && d.settings==original && px13::enabledAt(loggingPath)==logging);
        if (trial) fire(d.retry);
        CHECK(!d.retry && !d.dev.r && d.dev.s==stock && d.inhibitor<0);
        CHECK(GpuStatus::decode(readText(statusPath)).state==GpuState::conflict);
        d.apply("save",saveRequest(original,external));
        CHECK(!d.paused && d.dev.s.high==2000);
    }
    d.apply("logging","off");
    atomicFile(configFile,"v2");
    bool invalid=false;
    try {d.apply("save",saveRequest(original,original));}
    catch (const std::runtime_error &) {invalid=true;}
    CHECK(invalid && d.paused && d.dev.s==stock && readText(configFile)=="v2");
    atomicFile(configFile,encode(original));
    d.apply("save",saveRequest(original,original));
    d.apply("trial","1850");
    d.dev.fail=d.dev.writes+1;
    fire(d.timer);
    atomicFile(configFile,"v2");
    fire(d.retry);
    CHECK(d.retry && d.attempts==2 && d.dev.s==stock);
    atomicFile(configFile,encode(original));
    fire(d.retry);
    CHECK(!d.retry && !d.attempts && !d.paused && d.dev.s.high==2000);
    for (bool duringQuery:{false,true}) for (int cap:{0,1300}) for (int path:{0,1,2,3}) {
        CHECK(d.dev.s.high==2000);
        d.apply("trial","1850");
        if (path<2) {
            d.dev.fail=d.dev.writes+1;
            fire(d.timer);
            CHECK(d.retry && d.dev.s==stock);
        }
        auto external=original;
        if (cap) external.mains.caps[1]=cap;
        else external.mains.enabled=false;
        if (duringQuery) editDuringPowerQuery=cap;
        else atomicFile(configFile,encode(external));
        const int before=d.dev.writes;
        if (path==0) fire(d.retry);
        if (path==1) { sleepSignal(true); sleepSignal(false); }
        if (path==2) fire(d.timer);
        if (path==3) {
            bool refused=false;
            try { d.apply("trial","1650"); } catch (const std::runtime_error &) {refused=true;}
            CHECK(refused);
        }
        // Only the three writes releasing a still active trial are allowed.
        CHECK(editDuringPowerQuery==-1 && d.dev.writes==before+(path<2 ? 0 : 3));
        CHECK(d.paused && !d.retry && !d.timer && !d.trial && !d.dev.r && d.inhibitor<0);
        CHECK(d.dev.s==stock && config()==external);
        rejectTrial("1650");
        sleepSignal(true);
        sleepSignal(false);
        CHECK(d.paused && d.dev.s==stock && config()==external);
        CHECK(readText(statusPath).find("изменён извне")!=std::string::npos);
        d.apply("save",saveRequest(external,external));
        d.apply("trial","1650");
        fire(d.timer);
        CHECK(!d.paused && d.dev.s==(cap ? State{"manual",600,cap} : stock));
        d.apply("save",saveRequest(original,external));
    }
    // A concurrent edit after the last preflight check must also be
    // noticed without waiting for another power notification.
    d.apply("trial","1850");
    d.dev.onActive=[] { atomicFile(configFile,encode(Config{})); };
    fire(d.timer);
    CHECK(d.paused && d.dev.s==stock && !d.dev.r && d.inhibitor<0 && config()==Config{});
    d.apply("save",saveRequest(original,Config{}));
    editDuringPowerQuery=1300;
    bool stale=false;
    const auto writesAtSave=d.dev.writes;
    auto other=original;
    other.mains.caps[1]=1450;
    try { d.apply("save",saveRequest(other,original)); }
    catch (const std::runtime_error &) {stale=true;}
    CHECK(stale && d.paused && d.dev.s==stock && d.dev.writes==writesAtSave+3);
    CHECK(config().mains.caps[1]==1300);
    d.apply("save",saveRequest(original,config()));
    // A previous file conflict forbids automatic reapplication, but not
    // releasing a new limit that the user explicitly tried to save.
    enum class DuringRollback { normal, wake, restart, foreign, exhausted };
    for (auto event:{DuringRollback::normal,DuringRollback::wake,DuringRollback::restart,
                    DuringRollback::foreign,DuringRollback::exhausted})
    for (int step=0;step<=3;++step) {
        if (!step && event!=DuringRollback::normal) continue;
        auto external=original,requested=original;
        external.mains.caps[1]=1300;
        requested.mains.caps[1]=1700;
        atomicFile(configFile,encode(external));
        d.refresh();
        CHECK(d.paused && d.dev.s==stock && !d.dev.r);
        const auto conflictStatus=readText(statusPath);
        CHECK(GpuStatus::decode(conflictStatus).state==GpuState::conflict);
        const int before=d.dev.writes;
        if (step) d.dev.fail=before+3+step;
        const auto tmp=configFile.string()+".new";
        CHECK(fs::create_directory(tmp));
        bool rejected=false;
        try {d.apply("save-log-on",saveRequest(requested,external));}
        catch (const std::runtime_error &) {rejected=true;}
        CHECK(fs::remove(tmp));
        CHECK(rejected && config()==external && d.settings==original && d.paused);
        CHECK(!px13::enabledAt(loggingPath) && !d.trial && !d.timer);
        if (step) {
            CHECK(d.retry && d.attempts==1 && d.inhibitor>=0 && d.dev.r);
            CHECK(GpuStatus::decode(readText(statusPath)).state==GpuState::recovering);
            const int count=d.dev.writes;
            d.refresh();
            CHECK(d.dev.writes==count && d.retry);
            if (event==DuringRollback::wake || event==DuringRollback::restart) {
                d.dev.failures=1;
                sleepSignal(true);
                CHECK(!d.retry && d.inhibitor<0);
                if (event==DuringRollback::restart) {
                    preparingForSleep=-1;
                    loginOwner(":1.3",":1.4");
                    CHECK(d.sleeping && d.sleepProbe && d.attempts==1 && d.dev.r);
                    preparingForSleep=0;
                    fire(d.sleepProbe);
                    CHECK(!d.sleeping && !d.sleepProbe);
                } else sleepSignal(false);
                if (d.retry) fire(d.retry);
            } else if (event==DuringRollback::foreign) {
                d.dev.s.high=1600;
                fire(d.retry);
                CHECK(d.dev.writes==count && d.dev.s.high==1600 && !d.dev.r);
                d.dev.s=stock;
            } else if (event==DuringRollback::exhausted) {
                d.dev.failures=3;
                for (int i=0;i<3;i++) fire(d.retry);
                CHECK(d.dev.r && !d.dev.failures && readText(statusPath).find("Не удалось снять")!=std::string::npos);
            } else fire(d.retry);
        }
        CHECK(!d.retry && !d.attempts && d.inhibitor<0 && d.paused);
        if (event==DuringRollback::normal || event==DuringRollback::wake || event==DuringRollback::restart)
            CHECK(d.dev.s==stock && !d.dev.r && readText(statusPath)==conflictStatus);
        const int released=d.dev.writes;
        d.refresh();
        CHECK(d.dev.writes==released && d.paused && config()==external);
        d.apply("save",saveRequest(original,external));
        CHECK(d.dev.s.high==2000 && !d.paused);
    }
    selected=0;
    d.refresh();
    for (auto cmd:{"trial","save","event"}) {
        d.dev.s=stock;
        int previous=d.dev.writes;
        std::string action=cmd;
        bool rejected=false;
        if (action=="event") d.refresh();
        else {
            try { d.apply(action,action=="trial" ? "1500" : saveRequest(d.settings,d.settings)); }
            catch (const std::runtime_error &) {rejected=true;}
            CHECK(rejected);
        }
        CHECK(d.dev.s==stock && d.dev.writes==previous && !d.timer && !d.dev.r);
        const auto reason=readText(statusPath);
        CHECK(reason.find("Стороннее управление")!=std::string::npos);
        sleepSignal(true);
        CHECK(d.sleeping && GpuStatus::decode(readText(statusPath)).state==GpuState::sleeping);
        sleepSignal(false);
        CHECK(!d.sleeping && d.paused && readText(statusPath)==reason);
        d.refresh();
        CHECK(d.dev.s==stock && d.dev.writes==previous && d.inhibitor<0);
        d.apply("save",saveRequest(d.settings,d.settings));
        CHECK(d.dev.s.high==1500 && d.inhibitor>=0);
    }
    d.dev.s.high=1800;
    d.refresh();
    CHECK(d.dev.s.high==1800 && !d.dev.r && d.inhibitor<0);
    d.dev.s=stock;
    d.refresh();
    CHECK(d.dev.s==stock);
    d.apply("save",saveRequest(d.settings,d.settings));
    CHECK(d.dev.s.high==1500 && d.inhibitor>=0);
    d.apply("save",saveRequest(Config{},d.settings));
    CHECK(d.inhibitor<0 && d.dev.s==stock);
    checkTransitions(d);
    d.stop();
    CHECK(d.dev.s==stock);
    std::cout<<"PASS private sd-bus, profiles, sleep, battery, conflict, timer\n";
}
