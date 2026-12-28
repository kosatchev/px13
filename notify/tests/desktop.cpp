// SPDX-License-Identifier: GPL-2.0-or-later
#include "../../dial/src/protocol.h"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDir>
#include <QElapsedTimer>
#include <QProcess>
#include <QSaveFile>
#include <QThread>

#define CHECK(v) do { if (!(v)) qFatal("line %d: %s",__LINE__,#v); } while (false)
constexpr auto desktop="org.freedesktop.Notifications";
constexpr auto agent="org.px13.Notify";
class Plasma final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface","org.freedesktop.Notifications")
public:
    QStringList titles,bodies;
    uint id=0,closed=0;
public slots:
    uint Notify(const QString &app,uint replaces,const QString &,const QString &summary,const QString &body,
                const QStringList &actions,const QVariantMap &hints,int timeout) {
        CHECK(app=="PX13" && (replaces==0 || replaces==id) && timeout==-1);
        CHECK(actions.contains("details") && hints.value("desktop-entry").toString()==agent);
        titles<<summary;
        bodies<<body;
        return ++id;
    }
    void CloseNotification(uint key) { closed=key; }
signals:
    void ActionInvoked(uint id,QString action);
};
class DialAgent final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface","org.px13.DialPad")
public:
    int state=int(Wire::State::Waiting);
    void change(Wire::State next) { state=int(next);emit AvailabilityChanged(state); }
public slots:
    int Status() const { return state; }
signals:
    void AvailabilityChanged(int);
};
static bool waitFor(auto condition,int ms=2600) {
    QElapsedTimer clock;
    clock.start();
    do {
        QCoreApplication::processEvents();
        if (condition()) return true;
        QThread::msleep(8);
    } while (clock.elapsed()<ms);
    return false;
}
static void put(const QString &file,QByteArray bytes="") {
    QSaveFile f(file);
    CHECK(QDir().mkpath(QFileInfo(file).absolutePath()));
    CHECK(f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size() && f.commit());
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    const auto address=qgetenv("DBUS_SESSION_BUS_ADDRESS");
    CHECK(address.startsWith("unix:path="+qgetenv("HOME")+"/bus"));
    qputenv("DBUS_SYSTEM_BUS_ADDRESS",address);
    auto bus=QDBusConnection::sessionBus();
    Plasma plasma;
    DialAgent dial;
    constexpr auto access=QDBusConnection::ExportAllSlots|QDBusConnection::ExportAllSignals;
    CHECK(bus.registerObject("/org/freedesktop/Notifications",&plasma,access));
    CHECK(bus.registerObject("/DialPad",&dial,access));
    CHECK(bus.registerService(Wire::service));
    CHECK(bus.registerService("org.px13.GPU"));
    CHECK(bus.registerService("org.freedesktop.login1"));
    CHECK(bus.registerService("org.freedesktop.UPower"));
    const QString status="fixture/run/px13-gpu/status";
    put("fixture/usr/libexec/px13-gpud");
    put("fixture/etc/px13/gpu.conf","1 1500 2000 0 0\n");
    put(status,"px13-v1 error\nTest <GPU> & profile\n");
    put("fixture/usr/libexec/px13-dial-session");
    put("config/px13dialrc","[DialPad]\nEnabled=true\nAutoStart=true\n");
    QProcess watcher;
    watcher.setProcessChannelMode(QProcess::ForwardedChannels);
    watcher.start(app.arguments().at(1),{"--watch"});
    CHECK(watcher.waitForStarted());
    auto text=[&] {
        auto msg=QDBusMessage::createMethodCall(agent,"/Notify",agent,"VisibleText");
        QDBusReply<QString> reply=bus.call(msg,QDBus::Block,300);
        return reply.isValid()?reply.value():QString("offline");
    };
    CHECK(waitFor([&]{return text().isEmpty();}));
    auto sent=[&](uint n,int ms=2600){return waitFor([&]{return plasma.id>=n;},ms);};
    CHECK(!sent(1,370)); // Plasma starts later than the observer.
    CHECK(bus.registerService(desktop));
    CHECK(sent(1) && plasma.titles.first().contains("GPU"));
    CHECK(plasma.bodies.first().contains("&lt;GPU&gt; &amp; profile"));
    emit plasma.ActionInvoked(999,"details");
    CHECK(!waitFor([&]{return !text().isEmpty();},120));
    emit plasma.ActionInvoked(1,"details");
    CHECK(waitFor([&]{return text().contains("Test <GPU> & profile") && text().contains("Последнее уведомление");}));
    for (int i=0;i<8;i++) put(status,"px13-v1 error\nSecond observation");
    CHECK(!sent(2,340));
    put(status,"px13-v1 ready\nАвто");
    CHECK(waitFor([&]{return plasma.closed==1;}));
    CHECK(text().contains("Авто") && text().contains("Test <GPU> & profile"));
    dial.change(Wire::State::Missing);
    CHECK(!sent(2,250));
    dial.change(Wire::State::Waiting);
    CHECK(!sent(2,720));
    // A previous agent can recover without delivering a new signal.
    dial.change(Wire::State::Missing);
    CHECK(waitFor([&]{return text().contains("Тачпад PX13 недоступен");}));
    dial.state=int(Wire::State::Waiting);
    CHECK(waitFor([&]{return text().contains("DialPad · подключён");},1300));
    CHECK(plasma.id==1);
    dial.change(Wire::State::Locked);
    CHECK(!sent(2,830));
    dial.change(Wire::State::Busy);
    CHECK(sent(2) && plasma.bodies.last().contains("занят"));
    dial.change(Wire::State::Waiting);
    CHECK(waitFor([&]{return plasma.closed==2;}));
    auto sleep=[&](bool going){
        auto sig=QDBusMessage::createSignal("/org/freedesktop/login1","org.freedesktop.login1.Manager","PrepareForSleep");
        CHECK(bus.send(sig<<going));
    };
    sleep(true);
    CHECK(!sent(3,120));
    put("fixture/usr/share/doc/px13-driver/README.md");
    put("fixture/kernel","7.0.0-57-generic");
    CHECK(!sent(3,420));
    sleep(false);
    CHECK(sent(3) && plasma.bodies.last().contains("7.0.0-57"));
    put("fixture/kernel",PX13_KERNEL);
    put("fixture/sys/class/dmi/id/bios_version",PX13_BIOS);
    const QString params="fixture/sys/module/asus_wmi/parameters/";
    const QString led="fixture/sys/class/leds/asus::kbd_backlight/";
    put(led+"max_brightness","255");
    put(led+"px13_steps","factory");
    put(params+"px13_pwm","Y");
    put(params+"px13_charge","N");
    CHECK(waitFor([&]{return plasma.closed==3;}));
    const auto kernel=[&](const QString &message){
        auto msg=QDBusMessage::createMethodCall(agent,"/Notify",agent,"KernelEvent");
        CHECK(bus.send(msg<<message));
    };
    kernel("PX13 EC verification failed, PWM writes disabled");
    CHECK(sent(4) && plasma.titles.last().contains("яркости"));
    put("fixture/usr/libexec/px13-battery");
    const QString bat="fixture/sys/class/power_supply/BAT0/";
    put(bat+"present","1");
    put(bat+"type","Battery");
    put(bat+"charge_control_end_threshold","80");
    put(bat+"capacity","84");
    put(bat+"status","Not charging");
    put("fixture/sys/class/power_supply/AC0/online","1");
    put("fixture/etc/px13/battery.conf","on 80");
    CHECK(!sent(5,400));
    put(bat+"status","Charging");
    auto power=QDBusMessage::createSignal("/org/freedesktop/UPower/devices/battery_BAT0",
                                    "org.freedesktop.DBus.Properties","PropertiesChanged");
    CHECK(bus.send(power<<QString("org.freedesktop.UPower.Device")<<QVariantMap{{"State",1u}}<<QStringList{}));
    CHECK(sent(5) && plasma.titles.last().contains("выше порога"));
    CHECK(text().contains("84%") && text().contains("80%"));
    // The status file can outlive a dead daemon.
    CHECK(bus.unregisterService("org.px13.GPU"));
    CHECK(sent(6) && plasma.bodies.last().contains("org.px13.GPU"));
    CHECK(bus.registerService("org.px13.GPU"));
    CHECK(waitFor([&]{return plasma.closed==6;}));
    watcher.terminate();
    CHECK(watcher.waitForFinished(2000));
    qInfo("PASS six desktop notifications, actions, delayed service, suppression, recovery, sleep, power and stopped GPU service");
}
#include "desktop.moc"
