#include "seat.h"
#include <cassert>
#include <csignal>
using Wire::State;
#define CHECK(v) do { if (!(v)) qFatal("Guard check failed at %d: %s",__LINE__,#v); } while (false)

int main(int argc,char **argv) {
    if (argc==2 && !strcmp(argv[1],"--check-active-seat")) {
        // Explicit diagnostic only. This target never opens the input devices.
        if (!getuid() || getuid()!=geteuid()) return 2;
        Seat::Session session;
        auto initial=session.identify(getuid());
        if (initial!=State::Waiting) return 3;
        Seat::Guard guard;
        if (!guard.start(Seat::restrictProcess,[&]{return session.check();},&session)) return 4;
        for (int i=0;i<5;++i) {
            if (i) usleep(500000);
            auto state=guard.check();
            std::printf("seat0 request %d: state=%d\n",i+1,int(state));
            if (state!=State::Waiting) return 5;
        }
        return 0;
    }
    if (argc!=1) return 2;
    static_assert(int(State::Waiting)==0 && int(State::Active)==1 && int(State::Inactive)==7);
    Seat::Session invalid;
    CHECK(invalid.identify(0)==State::Inactive);
    CHECK(invalid.check()==State::PrivilegeError);
    auto ok=[] {return true;};
    {
        struct LockAfterFirstCheck {
            int calls=0;
            State waitRequest(int) { return calls++ ? State::Locked : State::Waiting; }
        } watch;
        Seat::Guard guard;
        CHECK(guard.start(ok,[]{return State::Waiting;},&watch));
        CHECK(guard.check()==State::Waiting);
        pollfd reply{guard.descriptor(),POLLIN,0};
        CHECK(poll(&reply,1,1000)>0);
        CHECK(guard.receive()==State::Locked);
    }
    for (auto terminal : {State::Locked,State::Inactive,State::BusError,State::LockError,State::SeatError}) {
        Seat::Guard guard;
        int n=0;
        CHECK(guard.start(ok,[&]{return ++n<=3?State::Waiting:terminal;}));
        CHECK(guard.check()==State::Waiting);
        CHECK(guard.check()==State::Waiting);
        CHECK(guard.check()==State::Waiting);
        CHECK(guard.check()==terminal);
        CHECK(guard.check()==State::GuardError);
    }
    Seat::Guard failed;
    CHECK(failed.start([]{return false;},[]{return State::Waiting;}));
    CHECK(failed.check()==State::PrivilegeError);
    Seat::Guard lost;
    CHECK(lost.start(ok,[]()->State{_exit(0);}));
    CHECK(lost.check()==State::GuardError);
    Seat::Guard slow;
    CHECK(slow.start(ok,[]{usleep(1250000);return State::Waiting;}));
    CHECK(slow.check()==State::GuardError);
    std::puts("PASS: fail closed on session change, lock, D-Bus error, missing reply and timeout");
}
