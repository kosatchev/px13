// SPDX-License-Identifier: GPL-2.0-or-later
#include "health.h"
#include "../../dial/src/protocol.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#define CHECK(v) do { if (!(v)) qFatal("line %d: %s",__LINE__,#v); } while (false)
using namespace notify;
static void write(const QString &path,QByteArray bytes="") {
    QFile f("fixture/"+path);
    CHECK(QDir().mkpath(QFileInfo(f).absolutePath()));
    CHECK(f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size());
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    QTemporaryDir dir;
    CHECK(dir.isValid() && QDir::setCurrent(dir.path()));
    qputenv("XDG_CONFIG_HOME",(dir.path()+"/fixture/config").toUtf8());
    Evidence e;
    auto expect=[&](QSet<QString> keys){
        const auto actual=inspect(e).keys();
        if (actual!=keys) qFatal("wanted %s, got %s",qPrintable(QStringList(keys.values()).join(',')),
                                qPrintable(QStringList(actual.values()).join(',')));
    };
    expect({});
    const QString params="sys/module/asus_wmi/parameters/", bat="sys/class/power_supply/BAT0/";
    const QString steps="sys/class/leds/asus::kbd_backlight/px13_steps";
    write("usr/share/doc/px13-driver/README.md");
    write("kernel","7.0.0-60-generic");
    expect({"driver"});
    CHECK(inspect(e).issues.first().reason.contains("7.0.0-60"));
    write("kernel",PX13_KERNEL);
    write(params+"px13_pwm","N\n");
    write(params+"px13_charge","N\n");
    write("sys/class/dmi/id/bios_version",PX13_BIOS);
    expect({});
    write(params+"px13_pwm","Y");
    write(params+"px13_charge","Y");
    expect({"pwm-unavailable","battery-missing"});
    write(bat+"present","1");
    write(bat+"type","Battery\n");
    write(bat+"charge_control_end_threshold","100\n");
    write("sys/class/leds/asus::kbd_backlight/max_brightness","255");
    write(steps,"factory\n");
    expect({});
    CHECK(!e.consume("unrelated log"));
    CHECK(e.consume("asus_wmi: PX13: BAT0 stage=stock bat0=1 reason=invalid-or-inconsistent target=100"));
    expect({"battery-fallback"});
    CHECK(!e.consume("PX13: BAT0 stage=sysfs before=100 target=80 ret=-5 ack=0 pid=100"));
    expect({"battery-fallback"});
    CHECK(e.consume("PX13: BAT0 stage=sysfs before=100 target=100 ret=0 ack=1 pid=100"));
    expect({});
    write("usr/libexec/px13-keyboard-control");
    write("var/lib/px13-keyboard/profile","1,5,30\n5\n");
    expect({"steps-changed"});
    write(steps,"1,5,30\n");
    expect({});
    write("var/lib/px13-keyboard/profile","1,5,30\n6\n");
    expect({"steps-invalid"});
    write("var/lib/px13-keyboard/profile","1,5,30\n5\n");
    CHECK(e.consume("asus_wmi: PX13 EC verification failed, PWM writes disabled"));
    expect({"pwm-fault"});
    e={};
    write("usr/libexec/px13-battery");
    write("etc/px13/battery.conf","off 80\n");
    expect({});
    write("etc/px13/battery.conf","on 80\n");
    expect({"battery-mismatch"});
    write("run/px13-battery.full");
    expect({});
    e.batteryInactive=true;
    expect({"battery-watch"});
    e.batteryInactive=false;
    CHECK(QFile::remove("fixture/run/px13-battery.full"));
    write(bat+"charge_control_end_threshold","80\n");
    write(bat+"status","Not charging");
    write(bat+"capacity","85");
    write("sys/class/power_supply/AC0/online","1");
    expect({});
    write(bat+"status","Charging");
    expect({"charging-above"});
    Episodes episodes;
    auto tick=[&](int t){return episodes.update(inspect(e),t);};
    CHECK(tick(0).checkIn==5000);
    CHECK(tick(4999).ready.empty());
    write(bat+"capacity","86");
    auto warning=tick(5000);
    CHECK(warning.ready.size()==1 && warning.ready.first().reason.contains("86%"));
    episodes.acknowledge(warning.ready,5000);
    CHECK(tick(7000).ready.empty() && tick(9000).checkIn==-1);
    write(bat+"status","Discharging");
    expect({});
    CHECK(tick(9100).checkIn==-1);
    write(bat+"status","Charging");
    CHECK(tick(9300).checkIn==55700);
    episodes.suspend();
    CHECK(tick(64000).ready.empty() && tick(69000).ready.size()==1);
    write(bat+"status","Full");
    expect({});
    write("usr/libexec/px13-gpud");
    write("etc/px13/gpu.conf","v2 1 1500 2000 0 0 0 0 0 0 0\n");
    expect({"gpu-offline"});
    const QString gpu="run/px13-gpu/status";
    for (QByteArray code:{"sleeping","recovering","ready"}) {
        write(gpu,"px13-v1 "+code+"\nok");
        expect({});
    }
    e.gpuAbsent=true;
    expect({"gpu-offline"});
    e.gpuAbsent=false;
    for (QByteArray code:{"error","paused","conflict","stopped"}) {
        write(gpu,"px13-v1 "+code+"\nexample detail\n");
        auto r=inspect(e);
        CHECK(r.issues.size()==1 && r.issues.first().reason=="example detail");
    }
    write("etc/px13/gpu.conf","0 1500 2000 0 0\n");
    expect({});
    write("usr/libexec/px13-dial-session");
    write("config/px13dialrc","[DialPad]\nEnabled=true\nAutoStart=false\n");
    expect({});
    e.dialWasRunning=true;
    expect({"dial-agent"});
    using Wire::State;
    for (auto s:{State::Locked,State::Sleeping,State::Inactive,State::Active,State::Waiting}) {
        e.dial=int(s);
        expect({});
    }
    for (auto s:{State::Missing,State::KeysFailed,State::SeatError,State::Busy,State::DeviceError}) {
        e.dial=int(s);
        expect({"dial-device"});
    }
    write("config/px13dialrc","[DialPad]\nEnabled=false\n");
    expect({});
    e.dial=-1;
    e.dialWasRunning=false;
    write("config/px13dialrc","[DialPad]\nEnabled=true\nAutoStart=true\n");
    expect({"dial-agent"});
    write("sys/class/dmi/id/bios_version","HN7306EA.999");
    expect({"firmware","dial-agent"});
    CHECK(QDir::setCurrent(dir.path()+"/.."));
}
