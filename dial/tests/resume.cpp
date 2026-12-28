// SPDX-License-Identifier: GPL-2.0-or-later
#include "protocol.h"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVirtualObject>
#include <QElapsedTimer>
#include <QProcess>
#include <QThread>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define CHECK(v) do { if (!(v)) qFatal("line %d: %s",__LINE__,#v); } while (false)
using Wire::State;
constexpr auto login="org.freedesktop.login1";
constexpr auto path="/org/freedesktop/login1";
constexpr auto session="/org/freedesktop/login1/session/test";

class Listener final : public QObject {
    Q_OBJECT
public:
    QList<State> events;
public slots:
    void changed(int state) { events.append(State(state)); }
};

class Login final : public QDBusVirtualObject {
public:
    bool sleeping=true,delay=false,fail=false;
    int reads=0;
    QDBusMessage held;
    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &msg,const QDBusConnection &bus) override {
        if (msg.interface()!="org.freedesktop.DBus.Properties" || msg.member()!="Get" ||
            msg.arguments().value(1)!="PreparingForSleep") return false;
        ++reads;
        if (fail) return bus.send(msg.createErrorReply(QDBusError::Failed,"unavailable"));
        auto reply=msg.createReply(QVariant::fromValue(QDBusVariant(QVariant(sleeping))));
        if (!delay) return bus.send(reply);
        held=reply;
        return true;
    }
};

static bool ready(int fd) {
    pollfd f{fd,POLLIN,0};
    return poll(&f,1,0)>0;
}
static bool waitFor(auto condition,int ms=2200) {
    QElapsedTimer clock;
    clock.start();
    do {
        QCoreApplication::processEvents();
        if (condition()) return true;
        QThread::msleep(5);
    } while (clock.elapsed()<ms);
    return false;
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    auto address=qgetenv("DBUS_SESSION_BUS_ADDRESS");
    CHECK(address.startsWith("unix:path="+qgetenv("HOME")+"/bus"));
    qputenv("DBUS_SYSTEM_BUS_ADDRESS",address);
    Login service;
    auto bus=QDBusConnection::sessionBus();
    Listener observer;
    CHECK(bus.connect(Wire::service,"/DialPad",Wire::service,"AvailabilityChanged",
                      &observer,SLOT(changed(int))));
    auto next=QDBusConnection::connectToBus(QDBusConnection::SessionBus,"replacement");
    CHECK(next.baseService()!=bus.baseService());
    CHECK(bus.registerVirtualObject(path,&service) && next.registerVirtualObject(path,&service));
    CHECK(bus.registerService(login));
    int listener=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0);
    sockaddr_un addr{};
    addr.sun_family=AF_UNIX;
    std::strcpy(addr.sun_path,"fixture.sock");
    CHECK(!bind(listener,reinterpret_cast<sockaddr *>(&addr),sizeof(addr)) && !listen(listener,1));
    Settings s;
    s.enabled=s.autoStart=true;
    CHECK(s.save());
    auto exe=app.arguments().at(1);
    QProcess agent;
    agent.start(exe,{"--login"});
    CHECK(agent.waitForStarted());
    auto status=[&](State expected) {
        auto msg=QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,"Status");
        QDBusReply<int> reply=bus.call(msg,QDBus::Block,300);
        return reply.isValid() && reply.value()==int(expected);
    };
    auto connected=[&]{return ready(listener);};
    int fd=-1;
    auto openPad=[&] {
        CHECK(waitFor(connected));
        fd=accept4(listener,nullptr,nullptr,SOCK_CLOEXEC);
        CHECK(fd>=0 && waitFor([&]{return ready(fd);}));
        Wire::Profile packet{};
        CHECK(recv(fd,packet.data(),sizeof(packet),MSG_TRUNC)==ssize_t(Wire::bytes(Wire::encode(s))));
        CHECK(packet==Wire::encode(s));
        const auto state=State::Waiting;
        CHECK(send(fd,&state,1,MSG_NOSIGNAL)==1);
        CHECK(waitFor([&]{return status(state);}));
    };
    auto suspend=[&] {
        service.sleeping=true;
        auto msg=QDBusMessage::createSignal(path,"org.freedesktop.login1.Manager","PrepareForSleep");
        CHECK(bus.send(msg<<true) && waitFor([&]{return ready(fd);}));
        char byte;
        CHECK(recv(fd,&byte,1,0)==0);
        close(fd);
        CHECK(status(State::Sleeping));
    };
    auto blocked=[&](State reason) {
        CHECK(send(fd,&reason,1,MSG_NOSIGNAL)==1);
        close(fd);
        CHECK(waitFor([&]{return status(reason);}));
    };
    auto changed=[&](QString object,QString iface,QString key,bool value) {
        auto msg=QDBusMessage::createSignal(object,"org.freedesktop.DBus.Properties","PropertiesChanged");
        CHECK(bus.send(msg<<iface<<QVariantMap{{key,value}}<<QStringList{}));
    };
    // Missing sleep edge at startup. Manual retry must check logind, too.
    CHECK(waitFor([&]{return service.reads && status(State::Sleeping);}));
    CHECK(!connected());
    const auto reads=service.reads;
    CHECK(QProcess::execute(exe,{"--apply"})==0);
    CHECK(waitFor([&]{return service.reads>reads;}) && !waitFor(connected,150));
    service.sleeping=false;
    CHECK(QProcess::execute(exe,{"--apply"})==0);
    openPad();
    CHECK(waitFor([&]{return observer.events.contains(State::Waiting);}));
    observer.events.clear();
    for (const auto state:{State::Active,State::Waiting}) {
        CHECK(send(fd,&state,1,MSG_NOSIGNAL)==1);
        CHECK(waitFor([&]{return status(state);}));
    }
    suspend();
    CHECK(waitFor([&]{return observer.events.size()==1;}));
    CHECK(observer.events.first()==State::Sleeping);
    service.sleeping=false;
    auto wake=QDBusMessage::createSignal(path,"org.freedesktop.login1.Manager","PrepareForSleep");
    CHECK(bus.send(wake<<false));
    openPad();
    // The old four-second loop must not start a worker while locked.
    blocked(State::Locked);
    CHECK(waitFor([&]{return observer.events.contains(State::Locked);}));
    const auto before=service.reads;
    changed(session,"org.freedesktop.login1.Session","LockedHint",true);
    CHECK(!waitFor(connected,4500) && service.reads==before);
    changed(session,"org.freedesktop.login1.Session","LockedHint",false);
    openPad();
    blocked(State::Inactive);
    changed("/org/freedesktop/login1/seat/seat0","org.freedesktop.login1.Seat","ActiveSession",true);
    openPad();
    suspend();
    service.sleeping=false; // wake signal lost
    CHECK(bus.send(QDBusMessage::createSignal(session,"org.freedesktop.login1.Session","Unlock")));
    openPad();
    suspend();
    service.fail=true;
    CHECK(QProcess::execute(exe,{"--apply"})==0);
    CHECK(waitFor([&]{return status(State::BusError);}) && !connected());
    // A reply from a departed owner cannot authorize a connection.
    service.fail=false;
    service.sleeping=false;
    service.delay=true;
    CHECK(QProcess::execute(exe,{"--apply"})==0);
    CHECK(waitFor([&]{return service.held.type()==QDBusMessage::ReplyMessage;}));
    CHECK(bus.unregisterService(login));
    service.delay=false;
    service.sleeping=true;
    CHECK(next.registerService(login));
    CHECK(waitFor([&]{return status(State::Sleeping);}));
    CHECK(bus.send(service.held) && !waitFor(connected,180));
    CHECK(next.unregisterService(login));
    service.sleeping=false;
    CHECK(bus.registerService(login));
    openPad();
    s.enabled=false;
    CHECK(s.save() && QProcess::execute(exe,{"--apply"})==0 && agent.waitForFinished(2000));
    close(fd);
    close(listener);
}
#include "resume.moc"
