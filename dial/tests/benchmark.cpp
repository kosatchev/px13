// Run only via tests/session.sh. A private agent and a real offscreen Qt menu,
// with synthetic frames and no input, HID, uinput, or portal access.
#include "capture.h"
#include "protocol.h"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QProcess>
#include <sys/socket.h>
#include <sys/un.h>
#include <poll.h>
#include <unistd.h>
#include <chrono>
#include <thread>
#include <numbers>
#include <cmath>
#include <cstring>

#define CHECK(v) do { if (!(v)) qFatal("benchmark failed at line %d",__LINE__); } while(false)
using namespace std::chrono;
static int peer;
static int packets;
static bool relay(Event e) {
    auto packet=Wire::motion(e);
    ++packets;
    return send(peer,packet.data(),packet.size(),MSG_NOSIGNAL)==ssize_t(packet.size());
}
static void state(Wire::State s) {CHECK(send(peer,&s,1,MSG_NOSIGNAL)==1);}
static double cpu(pid_t pid) {
    clockid_t id;
    timespec t;
    CHECK(!clock_getcpuclockid(pid,&id) && !clock_gettime(id,&t));
    return t.tv_sec*1000.+t.tv_nsec/1.e6;
}
struct Device {
    int presses=0;
    bool grab(bool) {return true;}
    bool report(Report) {return true;}
    bool press(int) {++presses;return true;}
};
static void measure(const QString &exe,int listener,int factor,int mode) {
    Settings s;
    s.enabled=s.autoStart=s.menu=true;
    s.acceleration=factor;
    CHECK(s.save());
    QProcess agent;
    agent.start(exe,{"--login"});
    pollfd ready{listener,POLLIN,0};
    CHECK(agent.waitForStarted() && poll(&ready,1,3000)>0);
    peer=accept4(listener,nullptr,nullptr,SOCK_CLOEXEC);
    Wire::Profile packet;
    CHECK(peer>=0 && recv(peer,packet.data(),sizeof(packet),MSG_TRUNC)==sizeof(packet));
    CHECK(packet==Wire::encode(s));
    auto workerSettings=Wire::decode(packet);
    CHECK(workerSettings);
    Device device;
    Capture worker(device,*workerSettings,relay);
    state(Wire::State::MenuReady);
    state(Wire::State::Waiting);
    if (mode>=2) {
        CHECK(worker.frame(3800,100,true,false,0) && worker.frame(0,0,false,false,1000));
        state(Wire::State::Active);
    }
    if (mode==3) CHECK(worker.frame(s.x,s.y,true,false,1050) && worker.frame(0,0,false,false,1100));
    std::this_thread::sleep_for(milliseconds(300));
    auto query=QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,"OverlayPid");
    QDBusReply<qlonglong> result=QDBusConnection::sessionBus().call(query,QDBus::Block,1000);
    CHECK(result.isValid() && ((result.value()>0)==(mode==3)));
    pid_t overlay=result.value();
    auto renderer=[&] {return overlay ? cpu(overlay) : 0.;};
    packets=0;
    const auto a=cpu(agent.processId()),r=renderer(),w=cpu(0);
    const auto start=steady_clock::now();
    constexpr int hz=120, seconds=5;
    for (int i=0;mode && i<hz*seconds;i++) {
        std::this_thread::sleep_until(start+microseconds(i*1000000LL/hz));
        int t=1400+i*1000/hz;
        if (mode==1) {
            CHECK(worker.frame(1700+i%120*10,1200,i%120!=119,false,t));
        } else {
            // 2.5 turns/s, 20 steps/s at 45 degrees per step.
            const double angle=i*5*std::numbers::pi/hz;
            CHECK(worker.frame(s.x+std::lround(300*std::cos(angle)),s.y+std::lround(300*std::sin(angle)),true,false,t));
        }
    }
    std::this_thread::sleep_until(start+std::chrono::seconds(seconds));
    auto elapsed=duration<double>(steady_clock::now()-start).count();
    const auto workerMs=cpu(0)-w,agentMs=cpu(agent.processId())-a,renderMs=renderer()-r;
    CHECK(mode<2 ? !packets : packets>=98 && packets<=100);
    CHECK(mode==2 ? device.presses>=98 : !device.presses);
    std::printf("%d %s %.3f %.3f %.3f %.3f %d %d\n",factor,
        mode==0 ? "idle" : mode==1 ? "touch" : mode==2 ? "ring" : "menu",
        elapsed,workerMs,agentMs,renderMs,packets,device.presses);
    std::fflush(stdout);
    s.enabled=false;
    CHECK(s.save() && QProcess::execute(exe,{"--apply"})==0 && agent.waitForFinished(2000));
    close(peer);
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    CHECK(argc==2 && qEnvironmentVariable("QT_QPA_PLATFORM")=="offscreen" &&
          qEnvironmentVariable("DBUS_SESSION_BUS_ADDRESS").startsWith("unix:path="+qEnvironmentVariable("HOME")+"/bus"));
    int listener=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0);
    sockaddr_un addr{};
    addr.sun_family=AF_UNIX;
    std::strcpy(addr.sun_path,"fixture.sock");
    CHECK(!bind(listener,reinterpret_cast<sockaddr *>(&addr),sizeof(addr)) && !listen(listener,1));
    std::puts("factor mode seconds worker_ms agent_ms menu_ms packets media");
    for (int mode=0;mode<4;++mode)
        for (int limit:{1,4}) measure(app.arguments()[1],listener,limit,mode);
    close(listener);
}
