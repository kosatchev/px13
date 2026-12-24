#include "desktop.h"
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>

namespace {
constexpr auto service="org.kde.kglobalaccel";
QDBusMessage call(const QString &method) {
    auto message=QDBusMessage::createMethodCall(service,"/component/kwin",
                                               "org.kde.kglobalaccel.Component",method);
    message.setAutoStartService(false);
    return message;
}
}
QString DesktopActions::id(Action a) {
    switch (a) {
    case Action::NextWindow: return "Walk Through Windows";
    case Action::PreviousWindow: return "Walk Through Windows (Reverse)";
    case Action::NextDesktop: return "Switch to Next Desktop";
    case Action::PreviousDesktop: return "Switch to Previous Desktop";
    default: return {};
    }
}
DesktopActions::DesktopActions(QObject *parent,QDBusConnection connection):QObject(parent),bus(connection) {
    auto *watch=new QDBusServiceWatcher(service,bus,QDBusServiceWatcher::WatchForOwnerChange,this);
    watch->addWatchedService("org.kde.KWin");
    bus.connect("org.kde.KWin","/VirtualDesktopManager","org.kde.KWin.VirtualDesktopManager",
                "countChanged",this,SLOT(countChanged(uint)));
    connect(watch,&QDBusServiceWatcher::serviceOwnerChanged,this,[this]{refresh();});
    refresh();
}
void DesktopActions::countChanged(uint value) {
    count=value;
    emit changed();
}
void DesktopActions::refresh() {
    names.clear();
    count=0;
    emit changed();
    auto *watch=new QDBusPendingCallWatcher(bus.asyncCall(call("shortcutNames"),1200),this);
    connect(watch,&QDBusPendingCallWatcher::finished,this,[this,n=++revision](auto *w){
        QDBusPendingReply<QStringList> reply=*w;
        w->deleteLater();
        if (n!=revision || reply.isError()) return;
        names=reply.value();
        emit changed();
    });
    auto query=QDBusMessage::createMethodCall("org.kde.KWin","/VirtualDesktopManager",
                                             "org.freedesktop.DBus.Properties","Get");
    query.setAutoStartService(false);
    query << QString("org.kde.KWin.VirtualDesktopManager") << QString("count");
    auto *property=new QDBusPendingCallWatcher(bus.asyncCall(query,1200),this);
    connect(property,&QDBusPendingCallWatcher::finished,this,[this,n=revision](auto *w){
        QDBusPendingReply<QDBusVariant> reply=*w;
        w->deleteLater();
        if (n==revision && !reply.isError()) countChanged(reply.value().variant().toUInt());
    });
}
bool DesktopActions::invoke(Event event) {
    if (!supports(event.action) || event.count<1) return false;
    auto msg=call("invokeShortcut");
    msg << id(event.action);
    // One KWin command per detent. Never synthesize Alt/Meta or retry a transition.
    for (int i=0;i<qMin(event.count,4);++i) {
        auto *watch=new QDBusPendingCallWatcher(bus.asyncCall(msg,1200),this);
        connect(watch,&QDBusPendingCallWatcher::finished,this,[this,n=revision](auto *w){
            QDBusPendingReply<> reply=*w;
            w->deleteLater();
            if (n==revision && reply.isError()) refresh();
        });
    }
    return true;
}
