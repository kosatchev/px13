#include "portal.h"
#include "shortcut.h"
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QUuid>

namespace {
constexpr auto service="org.freedesktop.portal.Desktop";
constexpr auto path="/org/freedesktop/portal/desktop";
constexpr auto remote="org.freedesktop.portal.RemoteDesktop";
constexpr auto requestInterface="org.freedesktop.portal.Request";
constexpr auto sessionInterface="org.freedesktop.portal.Session";
QString token() {return "px13"+QUuid::createUuid().toString(QUuid::Id128);}
}
InputPortal::InputPortal(QObject *parent,QDBusConnection connection):QObject(parent),bus(connection) {
    timeout.setSingleShot(true);
    connect(&timeout,&QTimer::timeout,this,[this]{finish(Failed);});
    auto *watch=new QDBusServiceWatcher(service,bus,QDBusServiceWatcher::WatchForUnregistration,this);
    connect(watch,&QDBusServiceWatcher::serviceUnregistered,this,[this] {
        if (state==Pending || state==Granted) finish(Failed);
    });
}
InputPortal::~InputPortal() { blockSignals(true); close(); }
void InputPortal::clearRequest() {
    if (pending.isEmpty()) return;
    bus.disconnect(service,pending,requestInterface,"Response",this,SLOT(response(uint,QVariantMap)));
    pending.clear();
}
void InputPortal::finish(Status result) {
    timeout.stop();
    if (!pending.isEmpty()) {
        bus.call(QDBusMessage::createMethodCall(service,pending,requestInterface,"Close"),QDBus::NoBlock);
        clearRequest();
    }
    if (!session.isEmpty()) {
        bus.disconnect(service,session,sessionInterface,"Closed",this,SLOT(closed(QVariantMap)));
        bus.call(QDBusMessage::createMethodCall(service,session,sessionInterface,"Close"),QDBus::NoBlock);
        session.clear();
    }
    mask=0;
    state=result;
    emit changed();
}
void InputPortal::closed(const QVariantMap &) {finish(Idle);}
void InputPortal::close() {if (state!=Idle) finish(Idle);}
void InputPortal::request(uint devices) {
    if (state==Pending || state==Granted || !devices || (devices & ~3u)) return;
    mask=devices;
    state=Pending;
    timeout.start(90000);
    begin(Create);
}
void InputPortal::begin(Phase next) {
    phase=next;
    const auto id=token();
    const auto sender=bus.baseService().mid(1).replace('.', '_');
    pending=QString(path)+"/request/"+sender+"/"+id;
    if (!bus.connect(service,pending,requestInterface,"Response",this,SLOT(response(uint,QVariantMap)))) {
        finish(Failed);
        return;
    }
    auto msg=QDBusMessage::createMethodCall(service,path,remote,
        phase==Create ? "CreateSession" : phase==Select ? "SelectDevices" : "Start");
    QVariantMap options{{"handle_token",id}};
    if (phase==Create) options["session_handle_token"]=token();
    else {
        msg << QVariant::fromValue(QDBusObjectPath(session));
        if (phase==Select) options["types"]=mask;
        else msg << QString();
    }
    msg << options;
    auto *call=new QDBusPendingCallWatcher(bus.asyncCall(msg,5000),this);
    connect(call,&QDBusPendingCallWatcher::finished,this,[this,expected=pending](auto *w){
        QDBusPendingReply<QDBusObjectPath> reply=*w;
        w->deleteLater();
        if (expected==pending && (reply.isError() || reply.value().path()!=expected)) finish(Failed);
    });
}
void InputPortal::response(uint code,const QVariantMap &data) {
    if (state!=Pending) return;
    clearRequest();
    if (code) {finish(code==1 ? Denied : Failed);return;}
    if (phase==Create) {
        auto handle=data.value("session_handle");
        session=handle.toString();
        if (session.isEmpty()) session=handle.value<QDBusObjectPath>().path();
        if (!session.startsWith(QString(path)+"/session/") ||
            !bus.connect(service,session,sessionInterface,"Closed",this,SLOT(closed(QVariantMap)))) {
            session.clear();
            finish(Failed);
            return;
        }
        begin(Select);
    } else if (phase==Select) begin(Start);
    else {
        if ((data.value("devices").toUInt()&mask)!=mask) {finish(Denied);return;}
        timeout.stop();
        state=Granted;
        emit changed();
    }
}
bool InputPortal::send(const QString &method,const QVariantList &args) {
    auto msg=QDBusMessage::createMethodCall(service,path,remote,method);
    msg << QVariant::fromValue(QDBusObjectPath(session)) << QVariantMap{};
    for (const auto &arg:args) msg << arg;
    auto *watch=new QDBusPendingCallWatcher(bus.asyncCall(msg,1500),this);
    ++inFlight;
    connect(watch,&QDBusPendingCallWatcher::finished,this,[this,current=session](auto *w) {
        --inFlight;
        QDBusPendingReply<> reply=*w;
        w->deleteLater();
        if (reply.isError() && session==current) finish(Failed);
    });
    return true;
}
bool InputPortal::scroll(uint axis,int steps) {
    if (state!=Granted || !(mask&Pointer) || inFlight>=32 || axis>1 || !steps || steps < -4 || steps > 4) return false;
    return send("NotifyPointerAxisDiscrete",{axis,steps});
}

bool InputPortal::shortcut(int value) {
    if (state!=Granted || !(mask&Keyboard)) return false;
    const auto chord=Shortcut::parse(value);
    if (!chord.size || inFlight+2*chord.size>32) return false;
    // Submit down/up together, with no timer, retry, or held state between gestures.
    for (int i=0;i<chord.size;++i) send("NotifyKeyboardKeycode",{chord.codes[i],1u});
    for (int i=chord.size-1;i>=0;--i) send("NotifyKeyboardKeycode",{chord.codes[i],0u});
    return true;
}
