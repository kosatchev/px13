#pragma once
#include "protocol.h"
#include <systemd/sd-login.h>
#include <systemd/sd-bus.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <poll.h>
#include <grp.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace Seat {
using Wire::State;

inline State error(State state, const char *operation, int result) {
    std::fprintf(stderr,"DialPad: %s: %s (%d)\n",operation,std::strerror(-result),result);
    return state;
}

inline bool restrictProcess() {
    return prctl(PR_SET_DUMPABLE,0)==0 && prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0)==0;
}

inline bool dropTo(uid_t uid, gid_t gid) {
    return uid && gid && setgroups(0,nullptr)==0 && setresgid(gid,gid,gid)==0 &&
           setresuid(uid,uid,uid)==0 && restrictProcess();
}

class Session {
    char *id=nullptr,*path=nullptr;
    sd_bus *bus=nullptr;
    uid_t owner=0;
    bool changed=false,lockedSignal=false;
    static int invalidate(sd_bus_message *msg,void *ctx,sd_bus_error *) {
        auto &session=*static_cast<Session *>(ctx);
        session.changed=true;
        if (sd_bus_message_is_signal(msg,"org.freedesktop.login1.Session","Lock")>0)
            session.lockedSignal=true;
        return 0;
    }
public:
    Session()=default;
    Session(const Session &)=delete;
    ~Session() {sd_bus_flush_close_unref(bus); free(id); free(path);}

    State identify(uid_t peer) {
        if (!peer || id) return State::Inactive;
        int r=sd_seat_get_active("seat0",&id,&owner);
        if (r<0) return error(State::SeatError,"seat0",r);
        if (owner!=peer) return State::Inactive;
        r=sd_session_is_remote(id);
        if (r<0) return error(State::SeatError,"session remote",r);
        if (r) return State::Inactive;
        char *type=nullptr,*kind=nullptr;
        r=sd_session_get_type(id,&type);
        if (r>=0) r=sd_session_get_class(id,&kind);
        bool ok=r>=0 && (!strcmp(type,"wayland") || !strcmp(type,"x11")) && !strcmp(kind,"user");
        free(type); free(kind);
        if (r<0) return error(State::SeatError,"session type/class",r);
        if (!ok) return State::Inactive;
        r=sd_bus_path_encode("/org/freedesktop/login1/session",id,&path);
        return r<0 ? error(State::SeatError,"session path",r) : State::Waiting;
    }

    State check() {
        if (!path || !owner || geteuid()!=owner) return State::PrivilegeError;
        uid_t uid=0;
        char *current=nullptr;
        int r=sd_seat_get_active("seat0",&current,&uid);
        if (r<0) return error(State::SeatError,"active seat",r);
        bool same=uid==owner && !strcmp(current,id);
        free(current);
        if (!same) return State::Inactive;
        r=sd_session_is_active(id);
        if (r<0) return error(State::SeatError,"session active",r);
        if (!r) return State::Inactive;
        if (!bus) {
            r=sd_bus_open_system(&bus);
            if (r<0) return error(State::BusError,"system bus",r);
            r=sd_bus_set_method_call_timeout(bus,500000);
            if (r<0) return error(State::BusError,"system bus timeout",r);
            constexpr auto login="org.freedesktop.login1";
            constexpr auto props="org.freedesktop.DBus.Properties";
            if (sd_bus_match_signal(bus,nullptr,login,path,props,"PropertiesChanged",invalidate,this)<0 ||
                sd_bus_match_signal(bus,nullptr,login,path,"org.freedesktop.login1.Session","Lock",invalidate,this)<0 ||
                sd_bus_match_signal(bus,nullptr,login,"/org/freedesktop/login1/seat/seat0",props,"PropertiesChanged",invalidate,this)<0 ||
                sd_bus_add_match(bus,nullptr,"type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.freedesktop.login1'",invalidate,this)<0)
                return State::BusError;
        }
        int locked=1;
        r=sd_bus_get_property_trivial(bus,"org.freedesktop.login1",path,
             "org.freedesktop.login1.Session","LockedHint",nullptr,'b',&locked);
        if (r<0) return error(State::LockError,"logind LockedHint",r);
        return locked ? State::Locked : State::Waiting;
    }
    State waitRequest(int fd) {
        if (!bus) return State::Waiting; // Initial check opens the bus.
        for (;;) {
            int r;
            while ((r=sd_bus_process(bus,nullptr))>0)
                if (lockedSignal) return State::Locked;
            if (r<0) return State::BusError;
            if (changed) {
                changed=false;
                auto result=check();
                if (result!=State::Waiting) return result;
                continue;
            }
            int busFd=sd_bus_get_fd(bus),events=sd_bus_get_events(bus);
            if (busFd<0 || events<0) return State::BusError;
            pollfd fds[]={{fd,POLLIN,0},{busFd,short(events),0}};
            if (poll(fds,2,-1)<0) {
                if (errno==EINTR) continue;
                return State::GuardError;
            }
            if (fds[1].revents&(POLLHUP|POLLERR|POLLNVAL)) return State::BusError;
            if (fds[1].revents) continue;
            if (fds[0].revents) return State::Waiting;
        }
    }
};

// Fork before any input, hidraw or uinput handle is opened. Only this process
// talks to logind as the verified desktop user. The worker keeps its separate UID.
class Guard {
    int fd=-1;
    pid_t pid=-1;
public:
    Guard()=default;
    Guard(const Guard &)=delete;
    ~Guard() {
        if (fd>=0) close(fd);
        if (pid>0) waitpid(pid,nullptr,WNOHANG);
    }

    template<class Drop,class Query,class Watch=Session>
    bool start(Drop drop, Query query,Watch *session=nullptr) {
        int fds[2];
        if (fd>=0 || socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,fds)<0) return false;
        pid=fork();
        if (!pid) {
            close(fds[0]);
            if (fds[1]!=STDIN_FILENO) close(STDIN_FILENO);
            const bool restricted=drop();
            for (;;) {
                if (restricted && session) {
                    State event=session->waitRequest(fds[1]);
                    if (event!=State::Waiting) {
                        send(fds[1],&event,sizeof(event),MSG_NOSIGNAL|MSG_DONTWAIT);
                        _exit(0);
                    }
                }
                unsigned char request=0;
                if (recv(fds[1],&request,1,MSG_TRUNC)!=1 || request!=1) _exit(0);
                State state=restricted ? query() : State::PrivilegeError;
                if (send(fds[1],&state,1,MSG_NOSIGNAL)!=1 || state!=State::Waiting) _exit(0);
            }
        }
        close(fds[1]);
        if (pid<0) {close(fds[0]);return false;}
        fd=fds[0];
        return true;
    }

    int descriptor() const { return fd; }
    State receive() const {
        State result=State::GuardError;
        if (recv(fd,&result,1,MSG_TRUNC|MSG_DONTWAIT)!=1) return State::GuardError;
        return result;
    }
    State check() const {
        constexpr unsigned char request=1;
        if (fd<0 || send(fd,&request,1,MSG_NOSIGNAL|MSG_DONTWAIT)!=1)
            return State::GuardError;
        pollfd reply{fd,POLLIN,0};
        if (poll(&reply,1,1000)<=0 || !(reply.revents&POLLIN)) return State::GuardError;
        return receive();
    }
};
}
