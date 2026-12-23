#include "protocol.h"
#ifndef PX13_TEST
#include "JournalEvents.h"
#endif
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QFileInfo>
#include <QSocketNotifier>
#include <QTimer>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstring>

using Wire::State;

class Agent final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface","org.px13.DialPad")
    Settings settings;
    int fd=-1;
    QSocketNotifier *watch=nullptr;
    QTimer retry;
    State state=State::Failed;
    bool reported=false;
    void update(State next) {
        if (reported && next==state) return;
        reported=true;
        state=next;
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
    bool sleeping=false;
    void closeSocket() {
        if (watch) {
            watch->setEnabled(false);
            watch->deleteLater();
            watch=nullptr;
        }
        if (fd>=0) close(fd);
        fd=-1;
        retry.stop();
    }
    void reconnect(int delay=4000) {
        closeSocket();
        if (!sleeping && settings.enabled) retry.start(delay);
    }
    bool sendProfile() {
        auto packet=Wire::encode(settings);
        return send(fd,packet.data(),sizeof(packet),MSG_NOSIGNAL)==sizeof(packet);
    }
    void attach() {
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
            State incoming{};
            if (recv(fd,&incoming,sizeof(incoming),MSG_TRUNC)!=sizeof(incoming)) {
                if (state==State::Waiting || state==State::Active) update(State::DeviceError);
                reconnect(state==State::Locked || state==State::Inactive ? 4000 : 10000);
                return;
            }
            update(incoming);
        });
    }
private slots:
    void sleepChanged(bool sleep) {
        sleeping=sleep;
        if (sleep) {closeSocket();update(State::Sleeping);}
        else reconnect(600);
    }
public:
    Agent() {
        retry.setSingleShot(true);
        connect(&retry,&QTimer::timeout,this,&Agent::attach);
        QDBusConnection::systemBus().connect("org.freedesktop.login1","/org/freedesktop/login1",
            "org.freedesktop.login1.Manager","PrepareForSleep",this,SLOT(sleepChanged(bool)));
        QDBusConnection::sessionBus().connect({},"/org/freedesktop/DBus/Local",
            "org.freedesktop.DBus.Local","Disconnected",qApp,SLOT(quit()));
    }
    ~Agent() override { closeSocket(); }
public slots:
    int Status() const { return int(state); }
    void Reload() {
        auto next=Settings::load();
        bool reopen=needsReopen(settings,next);
        settings=next;
#ifndef PX13_TEST
        px13::userEvent("dial",settings.enabled ? "Профиль DialPad загружен" : "DialPad выключен");
#endif
        if (!settings.enabled) {
            closeSocket();
            QTimer::singleShot(0,qApp,&QCoreApplication::quit);
            return;
        }
        if (sleeping) return;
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
    if (!bus.registerObject("/DialPad",&agent,QDBusConnection::ExportAllSlots)) return 1;
    if (!bus.registerService(Wire::service)) {
        auto reload=QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,"Reload");
        return bus.call(reload,QDBus::Block,1500).type()==QDBusMessage::ReplyMessage?0:1;
    }
    if (!s.enabled) return 0;
    agent.Reload();
    return app.exec();
}
#include "session.moc"
