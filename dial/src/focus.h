#pragma once
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <functional>

// Created for application profiles or input sent through the portal. KWin loads this file
// for the current session, without enabling a plugin in kwinrc.
class Focus final : public QObject {
    QDBusConnection bus=QDBusConnection::sessionBus();
    const QString service="org.kde.KWin", plugin="px13-dial-focus";
    QDBusServiceWatcher watcher{service,bus,QDBusServiceWatcher::WatchForOwnerChange};
    QString owner;
    std::function<void()> fallback;
    QDBusMessage method(QString name) const {
        return QDBusMessage::createMethodCall(owner,"/Scripting","org.kde.kwin.Scripting",name);
    }
    void unload() {
        if (!owner.isEmpty()) bus.send(method("unloadScript") << plugin);
    }
    void start(QString current) {
        owner=current;
        if (owner.isEmpty()) return;
#ifdef PX13_TEST
        if (!qEnvironmentVariableIsSet("PX13_TEST_PROFILES")) return;
#endif
        unload(); // Remove a stale instance left by a crashed agent.
        auto load=method("loadScript");
        load << QString("/usr/share/px13-dial/") + (withProfiles ? "active.js" : "focus-only.js") << plugin;
        auto *pending=new QDBusPendingCallWatcher(bus.asyncCall(load,2000),this);
        connect(pending,&QDBusPendingCallWatcher::finished,this,[this,current,pending] {
            QDBusPendingReply<int> id=*pending;
            pending->deleteLater();
            if (owner!=current || id.isError() || id.value()<0) return;
            bus.asyncCall(QDBusMessage::createMethodCall(owner,QString("/Scripting/Script%1").arg(id.value()),
                                                         "org.kde.kwin.Script","run"));
        });
    }
public:
    const bool withProfiles;
    Focus(bool profiles,std::function<void()> lost):fallback(std::move(lost)),withProfiles(profiles) {
        connect(&watcher,&QDBusServiceWatcher::serviceOwnerChanged,this,
                [this](const QString &,const QString &,const QString &next) {
            fallback();
            start(next);
        });
        start(bus.interface()->serviceOwner(service).value());
    }
    bool accepts(const QString &sender) const {return !owner.isEmpty() && sender==owner;}
    ~Focus() override {unload();}
};
