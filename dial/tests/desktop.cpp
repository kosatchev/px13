#include "desktop.h"
#include "protocol.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QDBusConnection>
#include <cstdio>
#define CHECK(v) do { if (!(v)) {fprintf(stderr,"desktop check failed at %d: %s\n",__LINE__,#v);abort();} } while(false)

static void waitUntil(auto done) {
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed()<2000) QCoreApplication::processEvents(QEventLoop::AllEvents,20);
    CHECK(done());
}
class Mock final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface","org.kde.kglobalaccel.Component")
public:
    QStringList invoked;
public slots:
    QStringList shortcutNames() {return {"Walk Through Windows","Switch to Next Desktop","Switch to Previous Desktop"};}
    void invokeShortcut(const QString &name) {invoked.append(name);}
};
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    Mock service;
    auto bus=QDBusConnection::sessionBus();
    auto client=QDBusConnection::connectToBus(QDBusConnection::SessionBus,"kwin-fixture");
    CHECK(bus.registerObject("/component/kwin",&service,QDBusConnection::ExportAllSlots));
    CHECK(bus.registerService("org.kde.kglobalaccel"));
    DesktopActions actions(nullptr,client);
    waitUntil([&]{return actions.supports(Action::NextWindow);});
    CHECK(!actions.invoke({Gesture::Tap,Action::PreviousWindow}));
    CHECK(!actions.invoke({Gesture::Tap,Action::Louder}));
    CHECK(actions.invoke({Gesture::Clockwise,Action::NextWindow}));
    CHECK(actions.invoke({Gesture::Clockwise,Action::NextDesktop,2}));
    CHECK(actions.invoke({Gesture::Counter,Action::PreviousDesktop}));
    waitUntil([&]{return service.invoked.size()>=4;});
    CHECK(service.invoked==QStringList({"Walk Through Windows","Switch to Next Desktop",
                                       "Switch to Next Desktop","Switch to Previous Desktop"}));
    CHECK(bus.unregisterService("org.kde.kglobalaccel"));
    waitUntil([&]{return !actions.supports(Action::NextWindow);});
    Settings s;
    s.menu=true;
    s.layout.order[0]=Menu::Item::Desktops;
    s.layout.order[1]=Menu::Item::Windows;
    CHECK(s.switches() && !s.scrolls() && Wire::decode(Wire::encode(s))==s);
    Menu::Model menu;
    CHECK(menu.consume(s,{Gesture::Clockwise}).action==Action::NextDesktop);
    menu.consume(s,{Gesture::Tap});
    CHECK(menu.consume(s,{Gesture::Clockwise}).action==Action::None);
    menu.consume(s,{Gesture::Tap});
    CHECK(menu.consume(s,{Gesture::Counter}).action==Action::PreviousWindow);
}
#include "desktop.moc"
