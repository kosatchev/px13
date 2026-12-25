#include "capture.h"
#include "io.h"
#include "protocol.h"
#include "seat.h"
#include <sys/file.h>
#include <sys/socket.h>
#include <pwd.h>
#include <csignal>
#include <cstring>

namespace {
using Wire::State;
constexpr int peer=STDIN_FILENO;
volatile std::sig_atomic_t stopped=0;
void interrupt(int) { stopped=1; }
bool notify(State state) {
    return send(peer,&state,sizeof(state),MSG_NOSIGNAL|MSG_DONTWAIT)==sizeof(state);
}
std::optional<Settings> profile(int *selection=nullptr) {
    Wire::Profile packet{};
    const auto bytes=recv(peer,packet.data(),sizeof(packet),MSG_TRUNC|MSG_DONTWAIT);
    if (bytes<=0) return {};
    return Wire::decode(packet,size_t(bytes),selection);
}
qint64 now() {
    timespec ts{};
    clock_gettime(CLOCK_BOOTTIME,&ts);
    return ts.tv_sec*1000LL+ts.tv_nsec/1000000;
}
bool dropPrivileges() {
    auto *user=getpwnam("px13-dial");
    if (!user || !user->pw_uid || !user->pw_gid) return false;
    return Seat::dropTo(user->pw_uid,user->pw_gid);
}

State run(Seat::Guard &guard,libevdev *dev,Sink &sink,Settings settings) {
    Capture capture(sink,settings,[](Event e) {
        auto packet=Wire::motion(e);
        return send(peer,packet.data(),packet.size(),MSG_NOSIGNAL|MSG_DONTWAIT)==ssize_t(packet.size());
    });
    auto key=[dev](int code){return libevdev_get_event_value(dev,EV_KEY,code);};
    if (key(BTN_TOUCH)) capture.frame(0,0,true,true,now());
    State state=State::Waiting;
    if (settings.relay() && !notify(State::MenuReady)) return State::Failed;
    if (!notify(state)) return State::Failed;
    auto publish=[&] {
        const State next=capture.active()?State::Active:State::Waiting;
        if (next!=state && !notify(next)) return false;
        state=next;
        return true;
    };
    qint64 checked=now();
    State result=State::DeviceError;
    while (!stopped) {
        const auto before=now();
        const int timeout=capture.waitMs(before,checked);
        // Keep the five-second I/O watchdog throughout a gesture.
        alarm(5+timeout/1000);
        pollfd fds[]={{peer,POLLIN,0},{sink.input,POLLIN,0},{guard.descriptor(),POLLIN,0}};
        int rc=poll(fds,3,timeout);
        if (timeout>=1000) alarm(5);
        if (rc<0 && errno==EINTR) continue;
        if (fds[2].revents) {result=guard.receive();break;}
        if (rc<0 || (fds[1].revents&(POLLHUP|POLLERR|POLLNVAL))) break;
        if (fds[0].revents&(POLLHUP|POLLERR|POLLNVAL)) break;
        const auto ms=now();
        if (ms-checked>=500) {
            if (ms-before>timeout+3000) {result=State::Sleeping;break;}
            auto access=guard.check();
            if (access!=State::Waiting) {result=access;break;}
            checked=ms;
        }
        if (fds[0].revents&POLLIN) {
            int index=0;
            auto next=profile(&index);
            if (next && settings.perApp && next->perApp && next->light==settings.light) {
                capture.changeProfile(*next,index);
                if (!notify(State::ProfileApplied)) break;
            } else {
                if (!next || needsReopen(settings,*next)) {result=State::Invalid;break;}
                if (!capture.configure(*next)) break;
            }
            settings=*next;
        }
        bool ok=true;
        if (fds[1].revents&POLLIN) {
            for (;;) {
                input_event e{};
                int status=libevdev_next_event(dev,LIBEVDEV_READ_FLAG_NORMAL,&e);
                if (status==-EAGAIN) break;
                // A dropped frame can hide a release. Close and reconnect with fresh state.
                if (status!=LIBEVDEV_READ_STATUS_SUCCESS || stopped || now()-ms>100) {ok=false;break;}
                if (e.type!=EV_SYN || e.code!=SYN_REPORT) continue;
                bool extra=key(BTN_TOOL_DOUBLETAP)||key(BTN_TOOL_TRIPLETAP)||key(BTN_TOOL_QUADTAP)||
                           key(BTN_TOOL_QUINTTAP)||key(BTN_LEFT)||key(BTN_RIGHT);
                if (!capture.frame(libevdev_get_event_value(dev,EV_ABS,ABS_X),
                                   libevdev_get_event_value(dev,EV_ABS,ABS_Y),
                                   key(BTN_TOUCH),extra,e.time.tv_sec*1000LL+e.time.tv_usec/1000) || !publish()) {
                    ok=false;break;
                }
            }
        }
        // Process a queued release or cancellation before lighting a stationary hold.
        if (!ok || !capture.tick(now()) || !publish()) break;
    }
    if (!capture.stop() && !sink.lightFailed) return State::DeviceError;
    if (sink.lightFailed) return State::LightFailed;
    return result;
}
State serve() {
    ucred peerCred{};
    socklen_t len=sizeof(peerCred);
    if (geteuid()!=0 || getsockopt(peer,SOL_SOCKET,SO_PEERCRED,&peerCred,&len)<0 ||
        len!=sizeof(peerCred) || !peerCred.uid || !peerCred.gid) return State::PrivilegeError;
    Seat::Session session;
    auto access=session.identify(peerCred.uid);
    if (access!=State::Waiting) return access;
    pollfd request{peer,POLLIN,0};
    if (poll(&request,1,1500)<=0) return State::Invalid;
    auto s=profile();
    if (!s) return State::Invalid;
    Seat::Guard guard;
    if (!guard.start([&]{return Seat::dropTo(peerCred.uid,peerCred.gid);},
                     [&]{return session.check();},&session)) return State::GuardError;
    access=guard.check();
    if (access!=State::Waiting) return access;
    const auto path=devicePath();
    if (path.isEmpty()) return State::Missing;
    int fd=open(qPrintable(path),O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
    if (fd<0) return State::Missing;
    if (flock(fd,LOCK_EX|LOCK_NB)<0) return State::Busy;
    const int clockId=CLOCK_BOOTTIME;
    if (ioctl(fd,EVIOCSCLOCKID,&clockId)<0) return State::DeviceError;
    libevdev *raw=nullptr;
    if (libevdev_new_from_fd(fd,&raw)<0) return State::DeviceError;
    Evdev dev(raw,libevdev_free);
    if (!matchesPad(raw)) return State::DeviceError;
    Sink sink;
    sink.input=fd;
    if (!sink.init(path,*s)) return sink.openingLight?State::LightFailed:State::KeysFailed;
    if (!dropPrivileges()) return State::PrivilegeError;
    access=guard.check();
    if (access!=State::Waiting) return access;
    auto result=run(guard,raw,sink,*s);
    close(fd);
    return result;
}
}
int main() {
    for (int sig : {SIGINT,SIGTERM,SIGHUP}) std::signal(sig,interrupt);
    const auto state=serve();
    if (state==State::GuardError || state==State::PrivilegeError)
        std::fprintf(stderr,"DialPad: %s\n",state==State::GuardError ?
                     "session monitor failed or timed out" : "credential check or privilege drop failed");
    notify(state);
    return 0;
}
