#define PX13_TEST
#include "../src/daemon.cpp"
#include <sys/socket.h>
#include <thread>
#include <atomic>
#define CHECK(...) require((__VA_ARGS__), "Ошибка проверки " #__VA_ARGS__)
#include "fake.h"

std::atomic<bool> battery=false,conflict=false;
std::atomic<int> selected=1;
int property(sd_bus*,const char*,const char*,const char *name,sd_bus_message *out,void*,sd_bus_error*) {
    if (!strcmp(name,"OnBattery")) return sd_bus_message_append(out,"b",int(battery));
    if (!strcmp(name,"ActiveProfile")) {
        const char *profilesList[]={"power-saver","balanced","performance"};
        return sd_bus_message_append(out,"s",profilesList[selected]);
    }
    return sd_bus_message_append(out,"aa{sv}",1,2,"Action","s","amdgpu_dpm","Enabled","b",int(conflict));
}
int inhibitMock(sd_bus_message *msg,void*,sd_bus_error*) {
    return sd_bus_reply_method_return(msg,"h",STDOUT_FILENO);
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
        SD_BUS_VTABLE_END
    };
    static const sd_bus_vtable up[]={
        SD_BUS_VTABLE_START(0),
        SD_BUS_PROPERTY("OnBattery","b",property,0,0),
        SD_BUS_VTABLE_END
    };
    static const sd_bus_vtable logind[]={
        SD_BUS_VTABLE_START(0),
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
    d.apply("save","1 1500 2000 0 0");
    CHECK(d.dev.s.high==2000 && config()==d.settings);
    d.apply("trial","1850");
    CHECK(d.dev.s.high==1850 && d.timer);
    check(sd_event_source_set_time(d.timer,1));
    check(sd_event_run(d.loop,1000000));
    CHECK(!d.timer && d.dev.s.high==2000);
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
    d.sleeping=true;
    d.refresh();
    CHECK(d.dev.s==stock);
    d.sleeping=false;
    d.refresh();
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
    d.stop();
    CHECK(d.dev.s==stock);
    std::cout<<"PASS private sd-bus, profiles, sleep, battery, conflict, timer\n";
}
