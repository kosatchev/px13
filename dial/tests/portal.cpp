#include "portal.h"
#include "protocol.h"
#include "scroll.h"
#include "shortcut.h"
#include <QCoreApplication>
#include <QDBusMessage>
#include <QDBusContext>
#include <QDBusReply>
#include <QProcess>
#include <QThread>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstring>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <cstdio>
#define CHECK(v) do { if (!(v)) {fprintf(stderr,"portal test failed at %d: %s\n",__LINE__,#v);abort();} } while(false)

static void waitUntil(auto done) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed()<2000) QCoreApplication::processEvents(QEventLoop::AllEvents,20);
    CHECK(done());
}
class Mock final : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface","org.freedesktop.portal.RemoteDesktop")
    QDBusObjectPath answer(const QVariantMap &options,QVariantMap result,uint code=0) {
        auto name=message().service().mid(1).replace('.', '_');
        auto target="/org/freedesktop/portal/desktop/request/"+name+"/"+options["handle_token"].toString();
        QTimer::singleShot(0,this,[target,result,code] {
            auto msg=QDBusMessage::createSignal(target,"org.freedesktop.portal.Request","Response");
            msg << code << result;
            CHECK(QDBusConnection::sessionBus().send(msg));
        });
        return QDBusObjectPath(target);
    }
public:
    bool denied=false;
    uint mask=0;
    int x=0,y=0;
    QList<int> keys;
public slots:
    void NotifyKeyboardKeycode(const QDBusObjectPath &,const QVariantMap &,int key,uint state) {
        keys.append(state ? key : -key);
    }
    QDBusObjectPath CreateSession(const QVariantMap &options) {
        return answer(options,{{"session_handle","/org/freedesktop/portal/desktop/session/test/mock"}});
    }
    QDBusObjectPath SelectDevices(const QDBusObjectPath &,const QVariantMap &options) {
        mask=options["types"].toUInt();
        CHECK(!options.contains("restore_token") && !options.contains("persist_mode"));
        return answer(options,{});
    }
    QDBusObjectPath Start(const QDBusObjectPath &,const QString &,const QVariantMap &options) {
        return answer(options,{{"devices",mask}},denied?1:0);
    }
    void NotifyPointerAxisDiscrete(const QDBusObjectPath &,const QVariantMap &,uint axis,int steps) {
        if (axis) x+=steps; else y+=steps;
    }
};
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    auto bus=QDBusConnection::sessionBus();
    Mock service;
    CHECK(bus.registerService("org.freedesktop.portal.Desktop"));
    CHECK(bus.registerObject("/org/freedesktop/portal/desktop",&service,QDBusConnection::ExportAllSlots));
    auto client=QDBusConnection::connectToBus(QDBusConnection::SessionBus,"dial-test-client");
    CHECK(client.isConnected());
    InputPortal portal(nullptr,client);
    CHECK(!portal.scroll(0,1));
    service.denied=true;
    portal.request(InputPortal::Pointer);
    waitUntil([&]{return portal.status()==InputPortal::Denied;});
    CHECK(!portal.scroll(0,1));
    service.denied=false;
    portal.request(InputPortal::Pointer);
    waitUntil([&]{return portal.status()==InputPortal::Granted;});
    CHECK(service.mask==2 && !portal.scroll(2,1) && !portal.scroll(0,5));
    CHECK(portal.scroll(0,-2) && portal.scroll(1,3));
    waitUntil([&]{return service.y==-2 && service.x==3;});
    const int chord=QKeyCombination(Qt::ShiftModifier,Qt::Key_F9).toCombined();
    CHECK(!portal.shortcut(chord));
    portal.close();
    CHECK(!portal.scroll(1,1));
    portal.request(InputPortal::Keyboard);
    waitUntil([&]{return portal.status()==InputPortal::Granted;});
    CHECK(!portal.scroll(1,1) && !portal.shortcut(Qt::Key_A) && !portal.shortcut(-1));
    CHECK(portal.shortcut(chord));
    waitUntil([&]{return service.keys.size()>=4;});
    CHECK(service.keys==QList<int>({KEY_LEFTSHIFT,KEY_F9,-KEY_F9,-KEY_LEFTSHIFT}));
    auto closed=QDBusMessage::createSignal("/org/freedesktop/portal/desktop/session/test/mock",
                                          "org.freedesktop.portal.Session","Closed");
    closed<<QVariantMap{};
    CHECK(bus.send(closed));
    waitUntil([&]{return portal.status()==InputPortal::Idle;});
    CHECK(!portal.shortcut(chord));
    Settings keys;
    keys.clockwise=keys.counter=keys.tap=keys.longTap=Action::Shortcut;
    auto before=Wire::encode(keys);
    keys.shortcuts={chord,chord+1,chord+2,chord+3};
    CHECK(Wire::encode(keys)==before && keys.inputDevices()==1);
    CHECK(keys.save() && Settings::load()==keys);
    int index=0;
    for (auto g:{Gesture::Clockwise,Gesture::Counter,Gesture::Tap,Gesture::LongTap}) {
        auto action=Menu::Model{}.consume(keys,{g,Action::None,4});
        CHECK(action.shortcut(keys)==keys.shortcuts[index++]);
    }
    Settings s;
    s.clockwise=Action::ScrollDown;
    s.counter=Action::ScrollUp;
    auto p=Wire::encode(s);
    CHECK(p[0]==5 && Wire::decode(p)==s);
    p[0]=3;
    CHECK(!Wire::decode(p));
    s.menu=true;
    s.layout.order[0]=Menu::Item::Horizontal;
    CHECK(Wire::decode(Wire::encode(s))==s);
    Menu::Model menu;
    CHECK(menu.consume(s,{Gesture::Clockwise}).action==Action::ScrollRight);
    s.invertVertical=true;
    s.scrollStep=3;
    CHECK(scrollCommand(s,{Gesture::Clockwise,Action::ScrollDown,2}).steps==-4);
    s.invertHorizontal=true;
    CHECK(scrollCommand(s,{Gesture::Tap,Action::ScrollLeft}).steps==3);
    CHECK(s.save() && Settings::load()==s);
    // Real agent, private session bus, fake worker. No system devices.
    CHECK(argc==2);
    int listener=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    sockaddr_un addr{};
    addr.sun_family=AF_UNIX;
    std::strcpy(addr.sun_path,"fixture.sock");
    CHECK(!bind(listener,reinterpret_cast<sockaddr *>(&addr),sizeof(addr)) && !listen(listener,1));
    CHECK(bus.registerService("org.kde.KWin"));
    keys.enabled=true;
    keys.shortcuts[1]=0;
    keys.counter=Action::ScrollDown;
    CHECK(keys.save());
    service.keys.clear();
    QProcess agent;
    agent.start(QString::fromLocal8Bit(argv[1]),{"--apply"});
    int fd=-1;
    waitUntil([&]{if (fd<0) fd=accept4(listener,nullptr,nullptr,SOCK_CLOEXEC);return fd>=0;});
    Wire::Profile packet{};
    CHECK(recv(fd,packet.data(),sizeof(packet),MSG_TRUNC)==sizeof(packet));
    auto effective=keys;
    effective.perApp=true;
    CHECK(packet[0]==6 && packet==Wire::encode(effective));
    auto publish=[&](Wire::State state){CHECK(send(fd,&state,1,MSG_NOSIGNAL)==1);};
    auto status=[&](const QString &method) {
        return bus.call(QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,method),QDBus::Block,300);
    };
    auto grant=[&]{
        QDBusReply<int> result=status("InputStatus");
        CHECK(result.isValid());
        return result.value()>>8;
    };
    publish(Wire::State::MenuReady);
    publish(Wire::State::Waiting);
    waitUntil([&]{return status("Status").arguments().value(0).toInt()==int(Wire::State::Waiting);});
    CHECK(grant()==InputPortal::Idle);
    CHECK(status("ToggleInput").type()==QDBusMessage::ReplyMessage);
    waitUntil([&]{return grant()==InputPortal::Granted;});
    CHECK(service.mask==3);
    publish(Wire::State::Active);
    auto step=Wire::motion({Gesture::Clockwise,Action::None,3});
    auto change=QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,"AppChanged");
    auto reset=[&] {
        bool received=false;
        waitUntil([&]{
            if (!received) received=recv(fd,packet.data(),sizeof(packet),MSG_TRUNC|MSG_DONTWAIT)==sizeof(packet);
            return received;
        });
        CHECK(packet==Wire::encode(effective));
        CHECK(send(fd,step.data(),step.size(),MSG_NOSIGNAL)==ssize_t(step.size()));
        publish(Wire::State::ProfileApplied);
    };
    CHECK(bus.call(change<<QString(""),QDBus::Block,600).type()==QDBusMessage::ReplyMessage);
    reset();
    CHECK(bus.unregisterService("org.kde.KWin"));
    reset();
    // Even after the worker acknowledged, wait for a new trusted KWin signal.
    CHECK(send(fd,step.data(),step.size(),MSG_NOSIGNAL)==ssize_t(step.size()));
    CHECK(bus.registerService("org.kde.KWin"));
    reset(); // New owner, before its first activation.
    CHECK(bus.call(change,QDBus::Block,600).type()==QDBusMessage::ReplyMessage);
    reset();
    CHECK(send(fd,step.data(),step.size(),MSG_NOSIGNAL)==ssize_t(step.size()));
    waitUntil([&]{return service.keys.size()>=4;});
    publish(Wire::State::Locked);
    waitUntil([&]{return grant()==InputPortal::Idle;});
    CHECK(service.keys==QList<int>({KEY_LEFTSHIFT,KEY_F9,-KEY_F9,-KEY_LEFTSHIFT}));
    close(fd);
    close(listener);
    keys.enabled=false;
    CHECK(keys.save() && QProcess::execute(QString::fromLocal8Bit(argv[1]),{"--apply"})==0);
    CHECK(agent.waitForFinished(2000) && !agent.exitCode());
    Dial d(s);
    d.sample(3800,100,true,0);
    CHECK(d.sample(3800,100,false,1000).gesture==Gesture::Enabled);
    d.sample(s.x+300,s.y,true,1100);
    CHECK(d.sample(s.x+260,s.y+150,true,1200).gesture==Gesture::None);
    CHECK(d.sample(s.x+260,s.y-150,true,1300).gesture==Gesture::Counter);
}
#include "portal.moc"
