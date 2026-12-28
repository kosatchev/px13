// SPDX-License-Identifier: GPL-2.0-or-later
#include "sources.h"
#include "../../dial/src/protocol.h"
#include <QApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <unistd.h>

namespace {
using namespace notify;
constexpr auto service="org.px13.Notify";
constexpr auto desktop="org.freedesktop.Notifications";
constexpr auto endpoint="/org/freedesktop/Notifications";
constexpr auto login="org.freedesktop.login1";
constexpr auto loginPath="/org/freedesktop/login1";
constexpr auto loginManager="org.freedesktop.login1.Manager";
constexpr auto gpu="org.px13.GPU";
constexpr auto init="org.freedesktop.systemd1";
constexpr auto batteryUnit="/org/freedesktop/systemd1/unit/px13_2dbattery_2dwatch_2eservice";

QString describe(const QList<Issue> &issues) {
    QStringList text;
    for (const auto &i:issues) text << i.title+"\n"+i.reason+"\n"+i.next;
    return text.join("\n\n");
}

class Agent final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface","org.px13.Notify")
    QDBusConnection bus=QDBusConnection::sessionBus();
    QDBusConnection system=QDBusConnection::systemBus();
    QDBusServiceWatcher owners;
    QDBusServiceWatcher gpuOwner{gpu,system,QDBusServiceWatcher::WatchForOwnerChange};
    QFileSystemWatcher installed;
    QTimer check,retry;
    QElapsedTimer clock;
    Files files;
    Evidence evidence;
    Kernel kernel{evidence};
    Episodes episodes;
    bool watch,suspended=false,locked=false,pending=false;
    bool dialPending=false;
    qint64 dialReadAt=-60000;
    int failures=0;
    uint id=0;
    quint64 generation=0,dialQuery=0,gpuQuery=0,batteryQuery=0;
    QSet<QString> shown;
    QString last;
    std::unique_ptr<QDialog> dialog;
    QPlainTextEdit *content=nullptr;
    QLabel *headline=nullptr;
    qint64 now() const {
#ifdef PX13_FIXTURE
        return clock.elapsed()*20;
#else
        return clock.elapsed();
#endif
    }
    void schedule(int delay=300) {
        if (suspended || locked) return;
#ifdef PX13_FIXTURE
        delay=(delay+19)/20;
#endif
        if (!check.isActive() || check.remainingTime()>delay) check.start(delay);
    }
    void readDial() {
        dialPending=true;
        auto msg=QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,"Status");
        msg.setAutoStartService(false);
        auto *request=new QDBusPendingCallWatcher(bus.asyncCall(msg,1500),this);
        connect(request,&QDBusPendingCallWatcher::finished,this,[this,token=++dialQuery](auto *call){
            QDBusPendingReply<int> answer=*call;
            call->deleteLater();
            if (token!=dialQuery) return;
            dialPending=false;
            dialReadAt=now();
            evidence.dial=answer.isError() ? -1 : answer.value();
            if (evidence.dial>=0) evidence.dialWasRunning=true;
            schedule();
        });
    }
    void readServices() {
        // Ask the bus for ownership. Never call a privileged PX13 method.
        auto msg=QDBusMessage::createMethodCall("org.freedesktop.DBus","/org/freedesktop/DBus",
                                                "org.freedesktop.DBus","NameHasOwner");
        auto *owner=new QDBusPendingCallWatcher(system.asyncCall(msg<<QString(gpu),1500),this);
        connect(owner,&QDBusPendingCallWatcher::finished,this,[this,token=++gpuQuery](auto *call){
            QDBusPendingReply<bool> reply=*call;
            call->deleteLater();
            if (token!=gpuQuery) return;
            evidence.gpuAbsent=!reply.isError() && !reply.value();
            schedule();
        });
        auto unit=QDBusMessage::createMethodCall(init,batteryUnit,"org.freedesktop.DBus.Properties","Get");
        unit.setAutoStartService(false);
        unit<<QString("org.freedesktop.systemd1.Unit")<<QString("ActiveState");
        auto *state=new QDBusPendingCallWatcher(system.asyncCall(unit,1500),this);
        connect(state,&QDBusPendingCallWatcher::finished,this,[this,token=++batteryQuery](auto *call){
            QDBusPendingReply<QDBusVariant> reply=*call;
            call->deleteLater();
            if (token!=batteryQuery) return;
            const auto value=reply.isError()?QString{}:reply.value().variant().toString();
            evidence.batteryInactive=value=="failed" || value=="inactive";
            schedule();
        });
    }
    void send(const QList<Issue> &issues) {
        if (pending || retry.isActive() || failures>=4) return;
        auto message=QDBusMessage::createMethodCall(desktop,endpoint,desktop,"Notify");
        const QString title=issues.size()==1 ? "PX13 · "+issues.first().title :
            QString("PX13 · Обнаружено проблем: %1").arg(issues.size());
        QStringList titles;
        for (const auto &i:issues) titles<<i.title;
        const QString body=issues.size()==1 ? issues.first().reason : titles.join("\n");
        const QVariantMap hints{{"desktop-entry",QStringLiteral("org.px13.Notify")},
                                {"urgency",QVariant::fromValue(uchar(1))}};
        message.setAutoStartService(false);
        message << QString("PX13") << id << QString("dialog-warning") << title << body.toHtmlEscaped()
                << QStringList{"default","Подробнее","details","Подробнее"} << hints << int(-1);
        pending=true;
        auto *request=new QDBusPendingCallWatcher(bus.asyncCall(message,3000),this);
        connect(request,&QDBusPendingCallWatcher::finished,this,[this,issues,token=generation](auto *call){
            QDBusPendingReply<uint> answer=*call;
            call->deleteLater();
            if (token!=generation) return;
            pending=false;
            if (answer.isError() || !answer.value()) {
                constexpr int delays[]={1000,3000,10000};
                if (++failures<=3) retry.start(delays[failures-1]);
                return;
            }
            failures=0;
            id=answer.value();
            shown.clear();
            for (const auto &i:issues) shown.insert(i.key);
            last=QDateTime::currentDateTime().toString("dd.MM.yyyy HH:mm:ss")+"\n"+describe(issues);
            episodes.acknowledge(issues,now());
            schedule();
        });
    }
    void closeNotification() {
        if (!id) return;
        auto msg=QDBusMessage::createMethodCall(desktop,endpoint,desktop,"CloseNotification");
        msg.setAutoStartService(false);
        bus.send(msg<<id);
        id=0;
    }
    void showReport(const Report &r) {
        if (!dialog || !dialog->isVisible()) return;
        headline->setText(r.issues.empty() ? "Сейчас проблем не обнаружено" : "Требуют внимания");
        QStringList blocks;
        if (!r.issues.empty()) blocks<<describe(r.issues);
        if (!r.facts.empty()) blocks<<"Состояние модулей\n"+r.facts.join("\n");
        if (!last.isEmpty()) blocks<<"Последнее уведомление\n"+last;
        const auto text=blocks.join("\n\n");
        if (text!=content->toPlainText()) content->setPlainText(text);
    }
    void scan() {
        if (locked || suspended) return;
        auto report=inspect(evidence);
        if (!files.available()) report.facts<<"События файлов недоступны. Используйте «Обновить».";
        showReport(report);
        if (!watch) return;
        const auto next=episodes.update(report,now());
        if (id && !report.keys().contains(shown)) closeNotification();
        if (report.issues.empty()) {
            failures=0;
            retry.stop();
        }
        // A timeout or a lost recovery signal must not outlive the grace
        // period. Confirm from Status once, without starting an absent agent.
        if (!next.ready.empty()) {
            const bool dial=std::any_of(next.ready.cbegin(),next.ready.cend(),
                [](const Issue &i){ return i.key.startsWith("dial-"); });
            if (dial && (dialPending || now()-dialReadAt>=3000)) {
                if (!dialPending) readDial();
            } else send(next.ready);
        }
        if (next.checkIn>=0) schedule(next.checkIn);
    }
    void unpause() {
        if (locked || suspended) return;
        readDial();
        readServices();
        schedule(800);
    }
private slots:
    void unitChanged(const QString &iface,const QVariantMap &changed,const QStringList &invalidated) {
        if (iface=="org.freedesktop.systemd1.Unit" &&
            (changed.contains("ActiveState") || invalidated.contains("ActiveState"))) readServices();
    }
    void sleep(bool going) {
        suspended=going;
        if (going) {
            episodes.suspend();
            check.stop();
            // The wake signal can be lost when logind restarts.
            QTimer::singleShot(30000,this,[this] {
                if (suspended) {suspended=false;unpause();}
            });
        } else unpause();
    }
    void screen(bool active) {
        locked=active;
        if (!locked) { suspended=false;unpause(); }
        else { check.stop();episodes.suspend(); }
    }
    void power(const QString &iface,const QVariantMap &changed,const QStringList &invalidated) {
        if (iface!="org.freedesktop.UPower.Device") return;
        for (const auto *key:{"Online","State","Percentage","IsPresent","ChargeEndThreshold"})
            if (changed.contains(key) || invalidated.contains(key)) { schedule();return; }
    }
    void dialChanged(int state) {
        ++dialQuery;
        dialPending=false;
        dialReadAt=-60000;
        evidence.dial=state;
        evidence.dialWasRunning=true;
        schedule();
    }
    void action(uint key,const QString &name) {
        if (key && key==id && (name=="default" || name=="details")) Show();
    }
    void closed(uint key,uint) {
        if (key==id) id=0;
    }
public:
    explicit Agent(bool background):watch(background) {
        clock.start();
        check.setSingleShot(true);
        retry.setSingleShot(true);
        connect(&check,&QTimer::timeout,this,&Agent::scan);
        connect(&retry,&QTimer::timeout,this,&Agent::scan);
        connect(&files,&Files::changed,this,[this]{ schedule(); });
        connect(&files,&Files::keyboardRemoved,this,[this]{evidence.pwmFault=false;});
        connect(&kernel,&Kernel::changed,this,[this]{ schedule(); });
        installed.addPath(QCoreApplication::applicationFilePath());
        connect(&installed,&QFileSystemWatcher::fileChanged,this,[](const QString &file){
            if (!QFileInfo::exists(file)) QCoreApplication::quit();
        });
        connect(&gpuOwner,&QDBusServiceWatcher::serviceOwnerChanged,this,
                [this](const QString &,const QString &,const QString &next) {
            ++gpuQuery;
            evidence.gpuAbsent=next.isEmpty();
            schedule();
        });
        owners.setConnection(bus);
        owners.setWatchedServices({desktop,Wire::service,"org.freedesktop.ScreenSaver"});
        connect(&owners,&QDBusServiceWatcher::serviceOwnerChanged,this,
                [this](const QString &name,const QString &,const QString &next){
            if (name==Wire::service) {readDial();return;}
            if (name=="org.freedesktop.ScreenSaver") {if (locked) screen(false);return;}
            ++generation;
            pending=false;
            id=0;
            failures=0;
            retry.stop();
            if (!next.isEmpty()) schedule();
        });
        bus.connect(desktop,endpoint,desktop,"ActionInvoked",this,SLOT(action(uint,QString)));
        bus.connect(desktop,endpoint,desktop,"NotificationClosed",this,SLOT(closed(uint,uint)));
        bus.connect(Wire::service,"/DialPad",Wire::service,"AvailabilityChanged",this,SLOT(dialChanged(int)));
        bus.connect("org.freedesktop.ScreenSaver","/ScreenSaver","org.freedesktop.ScreenSaver",
                    "ActiveChanged",this,SLOT(screen(bool)));
        bus.connect({},"/org/freedesktop/DBus/Local","org.freedesktop.DBus.Local","Disconnected",qApp,SLOT(quit()));
        system.connect(login,loginPath,loginManager,"PrepareForSleep",this,SLOT(sleep(bool)));
        system.connect(init,batteryUnit,"org.freedesktop.DBus.Properties","PropertiesChanged",
                       this,SLOT(unitChanged(QString,QVariantMap,QStringList)));
        system.connect("org.freedesktop.UPower",{},"org.freedesktop.DBus.Properties","PropertiesChanged",
            QStringList{"org.freedesktop.UPower.Device"},"sa{sv}as",this,SLOT(power(QString,QVariantMap,QStringList)));
        readDial();
        readServices();
        schedule();
    }
public slots:
    Q_SCRIPTABLE void Show() {
        if (!dialog) {
            dialog=std::make_unique<QDialog>();
            dialog->setWindowTitle("PX13 · Состояние модулей");
            dialog->resize(580,420);
            auto *layout=new QVBoxLayout(dialog.get());
            headline=new QLabel;
            auto font=headline->font();
            font.setBold(true);
            headline->setFont(font);
            layout->addWidget(headline);
            content=new QPlainTextEdit;
            content->setReadOnly(true);
            layout->addWidget(content);
            auto *buttons=new QDialogButtonBox(QDialogButtonBox::Close);
            auto *refresh=buttons->addButton("Обновить",QDialogButtonBox::ActionRole);
            connect(refresh,&QPushButton::clicked,this,[this]{readDial();readServices();schedule(0);});
            connect(buttons,&QDialogButtonBox::rejected,dialog.get(),&QDialog::close);
            layout->addWidget(buttons);
        }
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
        readDial();
        readServices();
        schedule(0);
    }
#ifdef PX13_FIXTURE
    Q_SCRIPTABLE QString VisibleText() const {
        return dialog && dialog->isVisible() ? content->toPlainText() : QString{};
    }
    Q_SCRIPTABLE void KernelEvent(const QString &line) {
        if (evidence.consume(line.toUtf8())) schedule();
    }
#endif
};
}

int main(int argc,char **argv) {
    if (!getuid() || !geteuid() || argc!=2) return 2;
    const QByteArray mode(argv[1]);
    if (mode!="--watch" && mode!="--details") return 2;
    QApplication app(argc,argv);
    app.setDesktopFileName(service);
    auto bus=QDBusConnection::sessionBus();
    const bool watch=mode=="--watch";
    if (!bus.isConnected()) return 1;
    if (watch && !bus.registerService(service)) return 0;
    if (!watch) {
        auto show=QDBusMessage::createMethodCall(service,"/Notify",service,"Show");
        show.setAutoStartService(false);
        if (bus.call(show,QDBus::Block,1500).type()==QDBusMessage::ReplyMessage) return 0;
    }
    app.setQuitOnLastWindowClosed(!watch);
    Agent agent(watch);
    if (watch && !bus.registerObject("/Notify",&agent,QDBusConnection::ExportScriptableSlots)) return 1;
    if (!watch) agent.Show();
    return app.exec();
}
#include "main.moc"
