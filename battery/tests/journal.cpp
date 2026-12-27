// SPDX-License-Identifier: GPL-2.0-or-later
#include "JournalPanel.h"
#include <systemd/sd-bus.h>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusError>
#include <QApplication>
#include <QElapsedTimer>
#include <QThread>
#include <iostream>

#define CHECK(x) do { if (!(x)) {fprintf(stderr,"Line %d: %s\n",__LINE__,#x); std::_Exit(1);} } while (false)
using namespace px13;
int main(int argc,char **argv) {
    CHECK(qgetenv("DBUS_SYSTEM_BUS_ADDRESS")=="unix:path=./socket");
    QApplication app(argc,argv);
    // D-Bus destination rules apply to all names owned by a connection.
    // The two actual daemons have distinct connections.
    sd_bus *server=nullptr,*gpuServer=nullptr;
    CHECK(sd_bus_open_system(&server)>=0 && sd_bus_open_system(&gpuServer)>=0);
    CHECK(sd_bus_request_name(server,"org.px13.Battery",0)>=0);
    CHECK(sd_bus_request_name(gpuServer,"org.px13.GPU",0)>=0);
    for (QString name:{"Battery","GPU"}) {
        auto msg=QDBusMessage::createMethodCall("org.px13."+name,"/org/px13/"+name+"/Logging",
                                              "org.px13."+name,"SetLogging");
        msg<<true;
        QDBusError denied(QDBusConnection::systemBus().call(msg,QDBus::Block,1000));
        CHECK(denied.type()==QDBusError::AccessDenied);
    }
    JournalPanel a("battery","BAT0",true),g("gpu","GPU",true);
    auto *one=a.findChild<QCheckBox *>("logging");
    auto *two=g.findChild<QCheckBox *>("logging");
    CHECK(one && two && !one->isChecked() && !two->isChecked());
    int updates=0;
    g.changed=[&]{++updates;};
    for (bool on:{true,false}) {
        g.freeze(true);
        diagnosticsAt("gpu-diagnostics",on);
        app.processEvents();
        CHECK(two->isChecked()!=on && !g.dirty());
        g.freeze(false);
        CHECK(two->isChecked()==on && !g.dirty());
        app.processEvents();
    }
    CHECK(updates==2);
    {
        const auto dir=QDir::current().filePath("settings/px13");
        const auto marker=dir+"/keyboard-logging";
        JournalPanel first("keyboard","Keyboard",false,marker),second("keyboard","Keyboard",false,marker);
        auto *toggle=second.findChild<QCheckBox *>("logging");
        CHECK(toggle && !first.requested() && !QDir(dir).exists());
        int notifications=0;
        first.changed=[&]{++notifications;};
        auto expect=[&](bool on) {
            QElapsedTimer clock;
            clock.start();
            while ((first.requested()!=on || first.dirty()) && clock.elapsed()<1000) {
                app.processEvents();
                QThread::msleep(5);
            }
            CHECK(first.requested()==on && !first.dirty());
        };
        for (bool on:{true,false}) {
            toggle->click();
            CHECK(second.saveUser());
            expect(on);
        }
        CHECK(notifications==2);
        CHECK(QDir().rmdir(dir));
        app.processEvents();
        toggle->click();
        CHECK(second.saveUser());
        expect(true);
        CHECK(notifications==3);
        first.defaults();
        CHECK(first.dirty() && !first.requested());
        diagnosticsAt((dir+"/unrelated").toStdString(),true);
        app.processEvents();
        CHECK(first.dirty() && !first.requested() && notifications==3);
        toggle->click();
        CHECK(second.saveUser());
        expect(false);
        CHECK(notifications==4);
        first.load();
        CHECK(!first.dirty() && !first.requested());
    }
    two->click();
    g.freeze(true);
    g.freeze(false);
    CHECK(g.dirty() && two->isChecked() && !enabledAt("gpu-diagnostics"));
    g.load();
    CHECK(a.findChild<QPushButton *>("openJournal")->isEnabled());
    CHECK(g.findChild<QPushButton *>("exportJournal")->isEnabled());
    one->click();
    CHECK(a.dirty() && one->isChecked() && !g.dirty() && !enabledAt("battery-diagnostics"));
    CHECK(!a.saveUser() && !enabledAt("battery-diagnostics"));
    CHECK(!a.confirm() && a.dirty());
    a.load();
    CHECK(!a.dirty() && !one->isChecked());
    one->click();
    diagnosticsAt("battery-diagnostics",true);
    CHECK(a.confirm() && !a.dirty());
    JournalPanel reopened("battery","BAT0",true);
    CHECK(reopened.requested() && !reopened.dirty());
    reopened.defaults();
    CHECK(reopened.dirty() && !reopened.requested() && enabledAt("battery-diagnostics"));
    auto apply=QDBusMessage::createMethodCall("org.px13.GPU","/org/px13/GPU","org.px13.GPU","Apply");
    apply<<"save"<<"test";
    QDBusError denied(QDBusConnection::systemBus().call(apply));
    CHECK(denied.type()==QDBusError::AccessDenied);
    sd_bus_close_unref(server);
    sd_bus_close_unref(gpuServer);
    CHECK(!QFile::exists("battery.conf") && !QFile::exists("gpu.conf"));
    for (QString id:{"battery","gpu","dial","keyboard"}) {
        auto args=journalArgs(id);
        CHECK(args.contains("SYSLOG_IDENTIFIER=px13-"+id) && args.contains("--lines=500"));
        CHECK(args.contains("_TRANSPORT=kernel")==(id=="battery"));
    }
    QByteArray data("События питания\nстрока 2\n");
    CHECK(saveLog("journal.txt",data));
    QFile f("journal.txt");
    CHECK(f.open(QIODevice::ReadOnly) && f.readAll()==data);
    struct stat s{};
    CHECK(!stat("journal.txt",&s) && (s.st_mode&0777)==0600);
    CHECK(!saveLog("missing/out.txt",data));
    std::cout<<"PASS restricted bus methods, independent toggles, persistence, filtered export and file permissions\n";
}
