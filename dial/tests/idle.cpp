// Exercise the worker loop with a silent pipe and an isolated session guard.
// Never run serve(), open input devices, or connect to a system bus.
#define main unusedWorkerMain
#include "worker.cpp"
#undef main
#include <sys/resource.h>
#include <thread>
#include <chrono>
#include <cstdlib>
#define CHECK(v) do { if (!(v)) {fprintf(stderr,"idle test failed at %d\n",__LINE__);return 1;} } while(false)

int main(int argc,char **argv) {
    const int seconds=argc==2 ? std::atoi(argv[1]) : 2;
    CHECK(seconds>0 && seconds<=120);
    int sockets[2],idle[2],queries[2];
    CHECK(!socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,sockets));
    CHECK(!pipe(idle) && !pipe2(queries,O_NONBLOCK|O_CLOEXEC));
    CHECK(dup2(sockets[0],STDIN_FILENO)==STDIN_FILENO);
    Seat::Guard guard;
    CHECK(guard.start([&]{close(sockets[1]);return true;},[&]{
        return write(queries[1],"q",1)==1 ? State::Waiting : State::GuardError;
    }));
    CHECK(guard.check()==State::Waiting);
    Sink sink;
    sink.input=idle[0];
    Evdev dev(libevdev_new(),libevdev_free);
    CHECK(dev);
    std::jthread stop([&]{
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        shutdown(sockets[1],SHUT_RDWR);
    });
    rusage before{},after{};
    getrusage(RUSAGE_THREAD,&before);
    const auto start=now();
    auto result=run(guard,dev.get(),sink,Settings{});
    alarm(0);
    auto elapsed=now()-start;
    getrusage(RUSAGE_THREAD,&after);
    CHECK(result==State::DeviceError && elapsed>=seconds*1000-100);
    char calls[1024];
    auto checks=read(queries[0],calls,sizeof(calls))-1;
    auto usec=[](rusage r) {
        return (r.ru_utime.tv_sec+r.ru_stime.tv_sec)*1000000+r.ru_utime.tv_usec+r.ru_stime.tv_usec;
    };
    printf("elapsed_ms=%lld voluntary_switches=%ld guard_checks=%zd worker_cpu_us=%ld\n",
           (long long)elapsed,after.ru_nvcsw-before.ru_nvcsw,checks,usec(after)-usec(before));
#ifdef PX13_OPTIMIZED
    CHECK(checks<=seconds/30 && after.ru_nvcsw-before.ru_nvcsw<=seconds/30+2);
#endif
}
