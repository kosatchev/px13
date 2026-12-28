#include "protocol.h"
#include "sessionmonitor.h"
#include "focus.h"
#include "profiles.h"
#include <QDBusContext>
#include "portal.h"
#include "scroll.h"
#include "desktop.h"
#include <memory>
#ifndef PX13_TEST
#include "JournalEvents.h"
#endif
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QFileInfo>
#include <QProcess>
#include <QSocketNotifier>
#include <QTimer>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstring>

using Wire::State;

class Agent final : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface","org.px13.DialPad")
    Settings base,settings;
    std::unique_ptr<Focus> focus;
    QString profileId;
    bool focusReady=false;
    int pendingProfiles=0;
    void changeWindow(const QString &id) {
        if (id=="px13-dial-menu") return;
        // Never keep an unknown application's identifier. A change of focus
        // cancels the gesture even between two windows of the same app.
        const auto nextId=base.apps.contains(id) ? id : QString{};
        const bool same=nextId==profileId && state==State::Active;
        profileId=nextId;
        settings=base.forApp(profileId);
        settings.perApp=true;
        hideMenu();
        const int index=menu.focusChanged(settings,same);
        if (fd<0) return;
        if (++pendingProfiles>64 || !sendProfile(index)) reconnect(300);
    }
    int fd=-1;
    QSocketNotifier *watch=nullptr;
    SessionMonitor monitor;
    State state=State::Failed;
    bool reported=false;
    bool negotiated=false;
    Menu::Model menu;
    InputPortal portal;
    std::unique_ptr<DesktopActions> desktop;
    QProcess *overlay=nullptr;
    void hideMenu() {
        if (!overlay) return;
        auto *child=overlay;
        overlay=nullptr;
        child->closeWriteChannel();
        child->kill();
    }
    void motion(Event e) {
        // The worker alone sends media keys. Only the agent owns the portal.
        auto action=menu.consume(settings,e);
        auto scroll=scrollCommand(settings,action);
        if (focusReady) {
            if (scroll.steps) portal.scroll(scroll.axis,scroll.steps);
            if (auto key=action.shortcut(settings)) portal.shortcut(key);
        }
        if (desktop && action.action>=Action::NextWindow && action.action<=Action::PreviousDesktop)
            desktop->invoke(action);
        if (!menu.visible()) {hideMenu();return;}
        if (!overlay) {
            overlay=new QProcess(this);
            auto *child=overlay;
            auto finish=[this,child] {
                if (overlay==child) {
                    overlay=nullptr;
                    update(State::DeviceError);
                    reconnect();
                }
                child->deleteLater();
            };
            connect(child,&QProcess::finished,this,finish);
            connect(child,&QProcess::errorOccurred,this,[finish](QProcess::ProcessError error){
                if (error==QProcess::FailedToStart) finish();
            });
            child->start(QCoreApplication::applicationDirPath()+"/px13-dial-menu",QStringList{});
        }
        auto view=menu.view();
        QByteArray packet;
        packet.append(char(view.size));
        packet.append(char(view.index));
        for (auto item:view.items) packet.append(char(item));
        if (overlay && (overlay->bytesToWrite()>4096 || overlay->write(packet)!=packet.size()))
            reconnect();
    }
    bool receive() {
        Wire::Motion packet{};
        auto n=recv(fd,packet.data(),packet.size(),MSG_TRUNC);
        if (n==1 && packet[0]<=uint8_t(State::ProfileApplied)) {
            auto next=State(packet[0]);
            if (next==State::ProfileApplied) {
                if (!negotiated || !pendingProfiles) return false;
                --pendingProfiles;
                return true;
            }
            if (next==State::MenuReady) {
                if (!settings.relay() || negotiated) return false;
                negotiated=true;
                return true;
            }
            if (settings.relay() && !negotiated && (next==State::Active || next==State::Waiting)) return false;
            update(next);
            return true;
        }
        if (n!=ssize_t(packet.size()) || !negotiated || state!=State::Active) return false;
        auto event=Wire::readMotion(packet);
        if (!event) return false;
        if (!pendingProfiles) motion(*event);
        return true;
    }
    void update(State next) {
        if (next!=State::Active && next!=State::Waiting) portal.close();
        if (next!=State::Active) {hideMenu();menu.reset();}
        if (reported && next==state) return;
        // Report availability only. A gesture that opens or closes the
        // ring must not generate a broadcast on the session bus.
        auto availability=[](State s){return s==State::Active ? State::Waiting : s;};
        const bool changed=!reported || availability(state)!=availability(next);
        reported=true;
        state=next;
        if (changed) Q_EMIT AvailabilityChanged(int(availability(next)));
#ifndef PX13_TEST
        // Only state transitions. Never log coordinates, gestures or key sequences.
        switch (state) {
        case State::Waiting: px13::userEvent("dial","Ожидание активации кольца"); break;
        case State::Active: px13::userEvent("dial","Кольцо активно"); break;
        case State::Inactive: px13::userEvent("dial","Сеанс неактивен"); break;
        case State::Locked: px13::userEvent("dial","Экран заблокирован"); break;
        case State::Sleeping: px13::userEvent("dial","Переход в сон"); break;
        default: px13::userEvent("dial",QString("Ошибка обработчика DialPad, код %1").arg(int(state)),true);
        }
#endif
    }
    void closeSocket() {
        portal.close();
        hideMenu();
        menu.reset();
        negotiated=false;
        pendingProfiles=0;
        if (watch) {
            watch->setEnabled(false);
            watch->deleteLater();
            watch=nullptr;
        }
        if (fd>=0) close(fd);
        fd=-1;
    }
    void reconnect(int delay=4000) {
        closeSocket();
        if (settings.enabled) monitor.checkAfter(delay);
    }
    bool sendProfile(int selection=0) {
        auto packet=Wire::encode(settings,selection);
        return send(fd,packet.data(),Wire::bytes(packet),MSG_NOSIGNAL)==ssize_t(Wire::bytes(packet));
    }
    void attach() {
        if (!settings.enabled || fd>=0) return;
        if (!QFileInfo::exists(QCoreApplication::applicationFilePath())) {
            QCoreApplication::quit();
            return;
        }
        fd=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
        sockaddr_un addr{};
        addr.sun_family=AF_UNIX;
        std::strcpy(addr.sun_path,Wire::path);
        if (fd<0 || ::connect(fd,reinterpret_cast<sockaddr *>(&addr),sizeof(addr))<0 || !sendProfile()) {
            update(State::Failed);
            reconnect();
            return;
        }
        watch=new QSocketNotifier(fd,QSocketNotifier::Read,this);
        connect(watch,&QSocketNotifier::activated,this,[this] {
            if (!receive()) {
                if (state==State::Waiting || state==State::Active) update(State::DeviceError);
                closeSocket();
                if (state==State::Locked || state==State::Inactive || state==State::Sleeping)
                    monitor.waitForSession();
                else monitor.checkAfter(10000);
                return;
            }
        });
    }
public:
    Agent() {
        connect(&monitor,&SessionMonitor::ready,this,&Agent::attach);
        connect(&monitor,&SessionMonitor::interrupted,this,[this](State reason){
            closeSocket();
            update(reason);
        });
        QDBusConnection::sessionBus().connect({},"/org/freedesktop/DBus/Local",
            "org.freedesktop.DBus.Local","Disconnected",qApp,SLOT(quit()));
    }
    ~Agent() override { closeSocket(); }
signals:
    Q_SCRIPTABLE void AvailabilityChanged(int state);
public slots:
#ifdef PX13_TEST
    qlonglong OverlayPid() const { return overlay ? overlay->processId() : 0; }
#endif
    int Status() const { return int(state); }
    int MenuStatus() const { return int(state); }
    int InputStatus() const { return int(state) | (int(portal.status())<<8); }
    int ProfileStatus() const { return InputStatus() | (int(focusReady)<<16); }
    void ToggleInput() {
        if (portal.status()==InputPortal::Granted || portal.status()==InputPortal::Pending) portal.close();
        else if (base.requiredDevices() && state==State::Waiting && negotiated && fd>=0)
            portal.request(base.requiredDevices());
    }
    int FocusStatus() const { return ProfileStatus(); }
    void AppChanged(const QString &id) {
        if (focus && calledFromDBus() && focus->accepts(message().service())) {
            focusReady=true;
            changeWindow(id.size()<=136 ? Profiles::normalize(id) : QString{});
        }
    }
    void Reload() {
        base=Settings::load();
        const bool profiles=!base.apps.isEmpty();
        const bool watchFocus=base.enabled && (profiles || base.requiredDevices());
        if (!watchFocus || (focus && focus->withProfiles!=profiles)) {
            focus.reset();
            profileId.clear();
            focusReady=false;
        }
        if (watchFocus && !focus)
            focus=std::make_unique<Focus>(profiles,[this]{focusReady=false;changeWindow({});});
        auto next=base.forApp(profileId);
        next.perApp=watchFocus;
        bool reopen=needsReopen(settings,next);
        settings=next;
        if (!base.requiresDesktop() || !settings.enabled) desktop.reset();
        else if (!desktop) desktop=std::make_unique<DesktopActions>();
#ifndef PX13_TEST
        px13::userEvent("dial",settings.enabled ? "Профиль DialPad загружен" : "DialPad выключен");
#endif
        if (!settings.enabled) {
            monitor.stop();
            closeSocket();
            QTimer::singleShot(0,qApp,&QCoreApplication::quit);
            return;
        }
        if (fd>=0 && !reopen && sendProfile()) return;
        reconnect(fd>=0 ? 300 : 0);
    }
};

int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    const auto args=app.arguments().mid(1);
    if (!getuid() || !geteuid() || qEnvironmentVariableIsSet("PX13_DIAL_CONFIG")) return 2;
    auto s=Settings::load();
    if (args==QStringList{"--login"}) {
        if (!s.enabled || !s.autoStart) return 0;
    } else if (args!=QStringList{"--apply"}) return 2;
    auto bus=QDBusConnection::sessionBus();
    Agent agent;
    if (!bus.registerObject("/DialPad",&agent,QDBusConnection::ExportAllSlots |
                            QDBusConnection::ExportScriptableSignals)) return 1;
    if (!bus.registerService(Wire::service)) {
        auto reload=QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,"Reload");
        return bus.call(reload,QDBus::Block,1500).type()==QDBusMessage::ReplyMessage?0:1;
    }
    if (!s.enabled) return 0;
    agent.Reload();
    return app.exec();
}
#include "session.moc"
