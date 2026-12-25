#include "protocol.h"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVirtualObject>
#include <QElapsedTimer>
#include <QProcess>
#include <QThread>
#include <sys/socket.h>
#include <sys/un.h>
#include <poll.h>
#include <unistd.h>
#include <cstring>
#define CHECK(condition) do { if (!(condition)) qFatal("Failed at line %d: %s", __LINE__, #condition); } while (false)

class Scripts final : public QDBusVirtualObject {
public:
    bool ran=false;
    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &msg,const QDBusConnection &bus) override {
        if (msg.path()=="/Scripting" && msg.interface()=="org.kde.kwin.Scripting") {
            if (msg.member()=="unloadScript") return bus.send(msg.createReply(false));
            if (msg.member()=="loadScript" && msg.arguments().first()=="/usr/share/px13-dial/active.js")
                return bus.send(msg.createReply(42));
        }
        if (msg.path()=="/Scripting/Script42" && msg.interface()=="org.kde.kwin.Script" && msg.member()=="run") {
            ran=true;
            return bus.send(msg.createReply());
        }
        return false;
    }
};
static bool ready(int fd) {
    pollfd f{fd,POLLIN,0};
    return poll(&f,1,2000)>0;
}
static void expect(int fd,const Settings &s,int index=0) {
    Wire::Profile packet{};
    CHECK(ready(fd) && recv(fd,packet.data(),sizeof(packet),MSG_TRUNC)==ssize_t(Wire::bytes(Wire::encode(s))));
    CHECK(packet==Wire::encode(s,index));
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    QString exe=QString::fromLocal8Bit(argv[1]);
    int listener=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0);
    sockaddr_un addr{};
    addr.sun_family=AF_UNIX;
    std::strcpy(addr.sun_path,"fixture.sock");
    CHECK(!bind(listener,reinterpret_cast<sockaddr *>(&addr),sizeof(addr)));
    CHECK(!listen(listener,1));
    Settings s;
    s.enabled=true;
    CHECK(s.save());
    CHECK(QProcess::execute(exe,{"--login"})==0);
    s.autoStart=true;
    CHECK(s.save());
    QProcess agent;
    agent.setProcessChannelMode(QProcess::ForwardedChannels);
    agent.start(exe,{"--login"});
    CHECK(agent.waitForStarted() && ready(listener));
    int fd=accept4(listener,nullptr,nullptr,SOCK_CLOEXEC);
    expect(fd,s);
    auto call=QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,"Status");
    for (auto state : {Wire::State::LockError,Wire::State::Locked,Wire::State::Waiting,Wire::State::Active}) {
        CHECK(send(fd,&state,1,MSG_NOSIGNAL)==1);
        bool seen=false;
        for (int i=0;i<30 && !seen;++i) {
            QDBusReply<int> status=QDBusConnection::sessionBus().call(call,QDBus::Block,300);
            seen=status.isValid() && status.value()==int(state);
            QThread::msleep(10);
        }
        CHECK(seen);
    }
    s.step=30;
    s.swipeToActivate=true;
    s.holdMs=400;
    s.exitArea=ExitArea::Anywhere;
    CHECK(s.save() && QProcess::execute(exe,{"--apply"})==0);
    expect(fd,s);
    s.light=false;
    CHECK(s.save() && QProcess::execute(exe,{"--apply"})==0);
    char byte;
    CHECK(ready(fd) && recv(fd,&byte,1,0)==0);
    close(fd);
    CHECK(ready(listener));
    fd=accept4(listener,nullptr,nullptr,SOCK_CLOEXEC);
    expect(fd,s);
    s.menu=true;
    s.layout.grouped=true;
    std::swap(s.layout.order[0],s.layout.order[2]);
    CHECK(s.save() && QProcess::execute(exe,{"--apply"})==0);
    CHECK(ready(fd) && recv(fd,&byte,1,0)==0);
    close(fd);
    CHECK(ready(listener));
    fd=accept4(listener,nullptr,nullptr,SOCK_CLOEXEC);
    expect(fd,s);
    for (auto state:{Wire::State::MenuReady,Wire::State::Waiting,Wire::State::Active})
        CHECK(send(fd,&state,1,MSG_NOSIGNAL)==1);
    auto tap=Wire::motion({Gesture::Tap});
    CHECK(send(fd,tap.data(),tap.size(),MSG_NOSIGNAL)==ssize_t(tap.size()));
    QThread::msleep(150);
    QDBusReply<int> status=QDBusConnection::sessionBus().call(call,QDBus::Block,300);
    CHECK(status.isValid() && status.value()==int(Wire::State::Active));
    Wire::State lock=Wire::State::Locked;
    CHECK(send(fd,&lock,1,MSG_NOSIGNAL)==1);
    QThread::msleep(100);
    status=QDBusConnection::sessionBus().call(call,QDBus::Block,300);
    CHECK(status.isValid() && status.value()==int(lock));
    if (qEnvironmentVariableIsSet("PX13_TEST_PROFILES")) {
        auto bus=QDBusConnection::sessionBus();
        Scripts scripts;
        CHECK(bus.registerVirtualObject("/Scripting",&scripts,QDBusConnection::SubPath));
        CHECK(bus.registerService("org.kde.KWin"));
        auto specific=s;
        specific.menu=false;
        specific.layout={};
        specific.clockwise=Action::ScrollDown;
        s.apps.insert("firefox",Profile::from(specific));
        CHECK(s.save() && QProcess::execute(exe,{"--apply"})==0);
        CHECK(ready(fd) && recv(fd,&byte,1,0)==0);
        close(fd);
        CHECK(ready(listener));
        fd=accept4(listener,nullptr,nullptr,SOCK_CLOEXEC);
        auto common=s.forApp({});
        common.perApp=specific.perApp=true;
        expect(fd,common);
        for (auto state:{Wire::State::MenuReady,Wire::State::Waiting,Wire::State::Active})
            CHECK(send(fd,&state,1,MSG_NOSIGNAL)==1);
        QElapsedTimer timer;
        timer.start();
        while (!scripts.ran && timer.elapsed()<1200) {
            app.processEvents();
            QThread::msleep(5);
        }
        CHECK(scripts.ran);
        auto focus=[&](QString id) {
            auto msg=QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,"AppChanged");
            CHECK(bus.call(msg<<id,QDBus::Block,500).type()==QDBusMessage::ReplyMessage);
        };
        {
            auto other=QDBusConnection::connectToBus(QDBusConnection::SessionBus,"other");
            auto msg=QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,"AppChanged");
            CHECK(other.call(msg<<QString("unknown"),QDBus::Block,500).type()==QDBusMessage::ReplyMessage);
        }
        // Confirm the second sector in group one, then change window
        // without changing the common profile.
        for (auto g:{Gesture::Tap,Gesture::Tap,Gesture::Clockwise,Gesture::Tap}) {
            auto e=Wire::motion({g});
            CHECK(send(fd,e.data(),e.size(),MSG_NOSIGNAL)==ssize_t(e.size()));
        }
        QThread::msleep(150);
        focus("unknown");
        expect(fd,common,1);
        auto ack=Wire::State::ProfileApplied;
        CHECK(send(fd,&ack,1,MSG_NOSIGNAL)==1);
        focus("px13-dial-menu");
        focus("Firefox.desktop");
        expect(fd,specific);
        CHECK(send(fd,&ack,1,MSG_NOSIGNAL)==1);
        focus("firefox");
        expect(fd,specific);
        CHECK(send(fd,&ack,1,MSG_NOSIGNAL)==1);
        bus.unregisterObject("/Scripting");
        CHECK(bus.unregisterService("org.kde.KWin"));
        expect(fd,common);
        CHECK(send(fd,&ack,1,MSG_NOSIGNAL)==1);
    }
    s.enabled=false;
    CHECK(s.save() && QProcess::execute(exe,{"--apply"})==0);
    CHECK(ready(fd) && recv(fd,&byte,1,0)==0);
    CHECK(agent.waitForFinished(2000) && !agent.exitCode());
    close(fd);
    close(listener);
}
