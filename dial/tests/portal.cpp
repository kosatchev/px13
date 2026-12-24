#include "portal.h"
#include "protocol.h"
#include "scroll.h"
#include <QCoreApplication>
#include <QDBusMessage>
#include <QDBusContext>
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
public slots:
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
    portal.close();
    CHECK(!portal.scroll(1,1));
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
    Dial d(s);
    d.sample(3800,100,true,0);
    CHECK(d.sample(3800,100,false,1000).gesture==Gesture::Enabled);
    d.sample(s.x+300,s.y,true,1100);
    CHECK(d.sample(s.x+260,s.y+150,true,1200).gesture==Gesture::None);
    CHECK(d.sample(s.x+260,s.y-150,true,1300).gesture==Gesture::Counter);
}
#include "portal.moc"
