// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "protocol.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QTimer>

// Schedule the agent's connections. Only the worker may authorize device
// access, using the active seat, session owner and lock state at that time.
class SessionMonitor final : public QObject {
    Q_OBJECT
    static constexpr auto login="org.freedesktop.login1";
    static constexpr auto path="/org/freedesktop/login1";
    static constexpr auto manager="org.freedesktop.login1.Manager";
    static constexpr auto properties="org.freedesktop.DBus.Properties";
    static constexpr auto session="org.freedesktop.login1.Session";
    static constexpr auto seat="org.freedesktop.login1.Seat";
    QDBusConnection bus=QDBusConnection::systemBus();
    QDBusServiceWatcher owner{login,bus,QDBusServiceWatcher::WatchForOwnerChange};
    QTimer retry;
    quint64 generation=0;
    bool waiting=false;

    void pause(Wire::State reason) {
        waitForSession();
        emit interrupted(reason);
    }
    void checkSleep() {
#ifdef PX13_TEST
        // The socket-only fixtures explicitly disable the system bus.
        if (qgetenv("DBUS_SYSTEM_BUS_ADDRESS")=="disabled:") {emit ready();return;}
#endif
        auto msg=QDBusMessage::createMethodCall(login,path,properties,"Get");
        msg.setAutoStartService(false);
        msg << QString(manager) << QString("PreparingForSleep");
        auto *call=new QDBusPendingCallWatcher(bus.asyncCall(msg,1200),this);
        connect(call,&QDBusPendingCallWatcher::finished,this,[this,id=generation](auto *watch) {
            QDBusPendingReply<QDBusVariant> reply=*watch;
            watch->deleteLater();
            if (id!=generation) return; // A sleep edge, new owner or reload superseded this read.
            if (reply.isError() || reply.value().variant().typeId()!=QMetaType::Bool) {
                pause(Wire::State::BusError);
            } else if (reply.value().variant().toBool()) {
                pause(Wire::State::Sleeping);
            } else {
                waiting=false;
                emit ready();
            }
        });
    }
private slots:
    void sleepChanged(bool going) {
        pause(Wire::State::Sleeping);
        if (!going) checkAfter(600);
    }
    void sessionChanged() {
        if (waiting) checkAfter(100);
    }
    void propertiesChanged(const QString &iface,const QVariantMap &changed,const QStringList &invalidated) {
        if (iface==session && (invalidated.contains("LockedHint") ||
            (changed.contains("LockedHint") && !changed.value("LockedHint").toBool())))
            sessionChanged();
        if (iface==seat && (changed.contains("ActiveSession") || invalidated.contains("ActiveSession")))
            sessionChanged();
    }
public:
    SessionMonitor() {
        retry.setSingleShot(true);
        connect(&retry,&QTimer::timeout,this,&SessionMonitor::checkSleep);
        connect(&owner,&QDBusServiceWatcher::serviceOwnerChanged,this,
                [this](const QString &,const QString &,const QString &next) {
            pause(Wire::State::BusError);
            if (!next.isEmpty()) checkAfter(0);
        });
        bus.connect(login,path,manager,"PrepareForSleep",this,SLOT(sleepChanged(bool)));
        bus.connect(login,{},session,"Unlock",this,SLOT(sessionChanged()));
        auto watchProperties=[this](const QString &object,const QString &iface) {
            bus.connect(login,object,properties,"PropertiesChanged",QStringList{iface},"sa{sv}as",
                        this,SLOT(propertiesChanged(QString,QVariantMap,QStringList)));
        };
        watchProperties({},session);
        watchProperties("/org/freedesktop/login1/seat/seat0",seat);
    }
    void stop() {
        ++generation;
        retry.stop();
        waiting=false;
    }
    void checkAfter(int delay) {
        stop();
        retry.start(delay);
    }
    void waitForSession() {
        // Catch a missed wake or unlock without starting a worker every four seconds.
        checkAfter(30000);
        waiting=true;
    }
signals:
    void ready();
    void interrupted(Wire::State reason);
};
