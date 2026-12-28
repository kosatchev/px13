// SPDX-License-Identifier: GPL-2.0-or-later
#include "health.h"
#include "../../battery/src/control.h"
#include "../../driver/steps.h"
#include "../../keyboard/src/profile.h"
#include "../../gpu/src/device.h"
#include "../../dial/src/sessionstatus.h"
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>

namespace notify {
namespace {
#ifdef PX13_FIXTURE
const QString root="fixture";
#else
const QString root;
#endif
const QString module=root+"/sys/module/asus_wmi/parameters/";
const QString bat=root+"/sys/class/power_supply/BAT0/";
const QString ac=root+"/sys/class/power_supply/AC0/online";
const QString led=root+"/sys/class/leds/asus::kbd_backlight/";
const QString settings=root+"/etc/px13/battery.conf";
const QString temporary=root+"/run/px13-battery.full";
const QString profile=root+"/var/lib/px13-keyboard/profile";
const QString driver=root+"/usr/share/doc/px13-driver/README.md";
const QString keyboard=root+"/usr/libexec/px13-keyboard-control";
const QString batteryTool=root+"/usr/libexec/px13-battery";
const QString gpuTool=root+"/usr/libexec/px13-gpud";
const QString gpuConfig=root+"/etc/px13/gpu.conf";
const QString gpuStatus=root+"/run/px13-gpu/status";
const QString dialTool=root+"/usr/libexec/px13-dial-session";
QString dialConfig() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)+"/px13dialrc";
}

QByteArray readValue(const QString &path,int maximum=128) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    auto bytes=f.read(maximum+1);
    if (f.error()!=QFile::NoError || bytes.size()>maximum || bytes.contains('\0')) return {};
    if (bytes.endsWith('\n')) bytes.chop(1);
    return bytes;
}
int percent(const QString &file) {
    try { return battery::percent(readValue(file).toStdString()); }
    catch (const std::runtime_error &) { return -1; }
}
bool validSteps(const QByteArray &csv,px13_steps &out) {
    return !csv.contains('\n') && !parse_steps(csv.constData(),csv.size(),&out);
}
bool validProfile(const QList<QByteArray> &lines) {
    px13_steps steps{};
    if (lines.size()!=2 || !validSteps(lines.first(),steps)) return false;
    const auto &s=lines.last();
    const int value=px13_parse_byte(s.constData(),s.size());
    if (!steps.count) return value==33 || value==67 || value==100;
    for (unsigned i=0;i<steps.count;i++) if (steps.percent[i]==value) return true;
    return false;
}

void checkGpu(Report &r,const Evidence &e) {
    if (!QFileInfo::exists(gpuTool)) return;
    const auto page=QStringLiteral("Откройте «Параметры системы → PX13 → Производительность GPU» и проверьте состояние службы.");
    bool configured=false;
    if (QFileInfo::exists(gpuConfig)) {
        try {
            const auto c=px::decode(readValue(gpuConfig,512).toStdString());
            configured=c.mains.enabled || c.battery.enabled;
        } catch (const std::exception &) {
            r.issues.append({"gpu-config","Профиль GPU не читается","Служба не сможет выбрать сохранённые пределы.",page});
            return;
        }
    }
    if (configured && e.gpuAbsent) {
        r.issues.append({"gpu-offline","Служба GPU недоступна",
            "Включено ограничение частоты, но у org.px13.GPU нет владельца в D-Bus. Прежний статус мог устареть.",page,15000});
        return;
    }
    const auto raw=readValue(gpuStatus,4096);
    if (raw.isEmpty()) {
        if (configured)
            r.issues.append({"gpu-offline","Нет статуса службы GPU","Сохранено управление частотой. Статус px13-gpud недоступен.",page,15000});
        return;
    }
    const auto status=px::GpuStatus::decode(raw.toStdString());
    const auto text=QString::fromStdString(status.text).simplified().left(480);
    r.facts << "GPU · "+text;
    using S=px::GpuState;
    switch (status.state) {
    case S::ready: case S::recovering: case S::sleeping: return;
    case S::stopped: if (!configured) return; break;
    case S::paused: case S::conflict: case S::error: break;
    }
    r.issues.append({"gpu-"+QString::number(int(status.state)),
        status.state==S::error ? "Ошибка управления GPU" : "Управление GPU приостановлено",text,page,
        status.state==S::stopped ? 15000 : 5000});
}

void checkDial(Report &r,const Evidence &e) {
    if (!QFileInfo::exists(dialTool)) return;
    QSettings config(dialConfig(),QSettings::IniFormat);
    if (!config.value("DialPad/Enabled",false).toBool()) {
        r.facts << "DialPad · выключен в настройках";
        return;
    }
    const auto page=QStringLiteral("Откройте «Параметры системы → PX13 → DialPad» и проверьте подключение.");
    if (e.dial<0) {
        if (config.value("DialPad/AutoStart",false).toBool() || e.dialWasRunning)
            r.issues.append({"dial-agent","Агент DialPad недоступен","Нет ответа от агента в сеансе KDE.",page,15000});
        else r.facts << "DialPad · автозапуск выключен";
        return;
    }
    using Wire::State;
    const auto state=e.dial<int(State::MenuReady) ? State(e.dial) : State::Failed;
    if (state==State::Active || state==State::Waiting) {
        r.facts << "DialPad · подключён";
        return;
    }
    const auto text=sessionStatus(state,Settings{});
    r.facts << "DialPad · "+text;
    if (state!=State::Locked && state!=State::Sleeping && state!=State::Inactive)
        r.issues.append({"dial-device","DialPad недоступен",text,page,15000});
}

void checkKeyboard(Report &r,const Evidence &e) {
    const auto steps=readValue(led+"px13_steps",320);
    const auto maximum=readValue(led+"max_brightness");
    px13_steps parsed{};
    const auto page=QStringLiteral("Откройте «Параметры системы → PX13 → Подсветка клавиатуры».");
    if (maximum!="255" || !validSteps(steps,parsed)) {
        r.issues.append({"pwm-unavailable","Пользовательские уровни Fn недоступны",
            maximum=="3" ? "Активна штатная шкала 0–3. Драйвер не включил точную регулировку яркости."
                         : "Не удалось подтвердить шкалу 0–255 и прочитать список px13_steps.",
            "Проверьте версию BIOS и сообщения PX13 о проверке подсветки при загрузке."});
        return;
    }
    r.facts << (steps=="factory" ? "Клавиатура · заводские ступени Fn" :
        "Клавиатура · ступени Fn "+QString::fromLatin1(steps)+" %");
    if (e.pwmFault) {
        r.issues.append({"pwm-fault","Изменение яркости заблокировано",
            "Драйвер не смог подтвердить значение в контроллере и остановил запись до повторной инициализации.",
            "Сохраните работу и перезагрузите ноутбук. При повторении проверьте журнал ядра."});
        return;
    }
    if (!QFileInfo::exists(keyboard) || !QFileInfo::exists(profile)) return;
    auto lines=readValue(profile,PX13_OVERSIZE-1).split('\n');
    if (!validProfile(lines)) {
        r.issues.append({"steps-invalid","Профиль подсветки не читается",
            "В сохранённом профиле отсутствует корректный список или выбранный уровень.",page});
    } else if (lines.first()!=steps) {
        r.issues.append({"steps-changed","Ступени Fn отличаются от сохранённых",
            "Список в драйвере отличается от профиля подсветки. Это возможно после перезагрузки или изменения извне.",
            page+" Сравните списки и выберите нужный."});
    }
}

void checkBattery(Report &r,const Evidence &e,bool extension,bool app) {
    const auto page=QStringLiteral("Сверьте порог в настройках питания KDE и профиль в «PX13 → Заряд батареи».");
    battery::Config saved;
    if (app && QFileInfo::exists(settings)) {
        try { saved=battery::Config::parse(readValue(settings).toStdString()); }
        catch (const std::runtime_error &) {
            r.issues.append({"battery-config","Профиль зарядки не читается",
                "Не удалось прочитать сохранённый порог PX13.",page});
        }
    }
    const bool full=app && QFileInfo::exists(temporary);
    const battery::ChargeTarget target{saved,full};
    if (saved.enabled && e.batteryInactive)
        r.issues.append({"battery-watch","Синхронизация порога остановлена",
            "Служба px13-battery-watch не активна. Изменения порога из KDE могут не сохраниться.",page,15000});
    if (!extension && !saved.enabled) return;
    const int current=percent(bat+"charge_control_end_threshold");
    if (current<0 || readValue(bat+"present")!="1" || readValue(bat+"type")!="Battery") {
        r.issues.append({"battery-missing","Порог зарядки не подтверждён",
            "Не удалось получить порог BAT0. Батарея может быть недоступна или драйвер не подтвердил запись.",
            "Проверьте наличие BAT0 и сообщения драйвера при загрузке."});
        return;
    }
    r.facts << QString("Батарея · порог драйвера %1%").arg(current);
    if (saved.enabled) r.facts << QString("Профиль PX13 · %1%").arg(saved.limit);
    if (full) r.facts << "Выбрана временная зарядка до 100%";
    QString fallback;
    if (extension && current==100 && !full) {
        switch (e.fallback) {
        case Evidence::Firmware: fallback="Проверка прошивки или контроллера не пройдена."; break;
        case Evidence::Method: fallback="В прошивке недоступен метод чтения REBC."; break;
        case Evidence::Unstable: fallback="Два чтения контроллера дали недопустимые или разные значения."; break;
        case Evidence::None: break;
        }
    }
    if (!fallback.isEmpty()) {
        r.issues.append({"battery-fallback","Драйвер установил штатный порог 100%",
            fallback+" Восстановление порога из контроллера пропущено.",
            "Проверьте желаемый порог в настройках питания KDE."});
    } else if (!target.aligned(current)) {
        r.issues.append({"battery-mismatch","Порог зарядки отличается от ожидаемого",
            QString("Ожидалось %1%, драйвер сообщает %2%.").arg(target.expected()).arg(current),page});
    }
    if (current>0 && current<100 && readValue(ac)=="1" && readValue(bat+"status")=="Charging") {
        const int level=percent(bat+"capacity");
        if (level>current)
            r.issues.append({"charging-above","Зарядка продолжается выше порога",
                QString("Порог %1%, заряд %2%. BAT0 по-прежнему сообщает о зарядке.").arg(current).arg(level),
                "Проверьте статус и изменение заряда. Показание порога само по себе не подтверждает остановку зарядки."});
    }
}
}

QStringList watchedFiles() {
    return {settings,profile,temporary,bat+"charge_control_end_threshold",led+"px13_steps",
        gpuTool,gpuConfig,gpuStatus,dialTool,dialConfig(),
        module+"px13_charge",module+"px13_pwm",driver,keyboard,batteryTool};
}

Report inspect(const Evidence &e) {
    Report r;
    const bool app=QFileInfo::exists(batteryTool);
    const auto charge=readValue(module+"px13_charge"), pwm=readValue(module+"px13_pwm");
    const bool expected=QFileInfo::exists(driver) || QFileInfo::exists(keyboard);
    const bool present=!charge.isEmpty() || !pwm.isEmpty();
    if (expected || present) {
#ifdef PX13_FIXTURE
        const auto kernel=QString::fromLatin1(readValue(root+"/kernel"));
#else
        const auto kernel=QSysInfo::kernelVersion();
#endif
        r.facts << "Ядро · "+kernel;
        if (charge.isEmpty() && pwm.isEmpty()) {
            const bool other=kernel!=PX13_KERNEL;
            r.issues.append({"driver","Расширения PX13 не активны",
                other ? QString("Загружено ядро %1. Пакет драйвера рассчитан на %2.").arg(kernel,PX13_KERNEL)
                      : "У загруженного ядра недоступны параметры PX13 модуля asus_wmi.",
                other ? "Проверьте наличие сборки PX13 для текущего ядра." :
                        "После установки драйвера требуется перезагрузка. Проверьте выбор модуля и параметры загрузки."});
        } else {
            if ((pwm=="Y" || charge=="Y") && readValue(root+"/sys/class/dmi/id/bios_version")!=PX13_BIOS)
                r.issues.append({"firmware","Не подтверждена совместимость BIOS",
                    "Для точного управления требуется прошивка " PX13_BIOS ".",
                    "Проверьте совместимость сборки драйвера с текущей прошивкой."});
            else if (pwm=="Y") checkKeyboard(r,e);
            for (const auto &name:{"px13_charge","px13_pwm"}) {
                const auto flag=qstrcmp(name,"px13_charge")==0 ? charge : pwm;
                if (flag=="N") r.facts << QString("Отключено параметром asus_wmi.%1=0").arg(name);
                else if (flag!="Y") r.issues.append({name,"Не удалось проверить расширение PX13",
                    QString("Параметр asus_wmi.%1 недоступен.").arg(name),"Проверьте версию драйвера."});
            }
            if (!e.kernelVisible) r.facts << "Нет доступных сообщений ядра. Сведения о причинах могут быть неполными.";
        }
    }
    checkBattery(r,e,charge=="Y",app);
    checkGpu(r,e);
    checkDial(r,e);
    if (!expected && !present && !app) r.facts << "Модули PX13 для батареи и подсветки не обнаружены.";
    return r;
}

bool Evidence::consume(const QByteArray &line) {
    kernelVisible=true;
    const auto old=fallback;
    const bool previous=pwmFault;
    if (line.contains("PX13 EC verification failed, PWM writes disabled")) pwmFault=true;
    if (line.contains("PX13: BAT0 stage=stock bat0=1 reason=")) {
        if (line.contains("reason=firmware-or-controller ")) fallback=Firmware;
        else if (line.contains("reason=missing-REBC ")) fallback=Method;
        else if (line.contains("reason=invalid-or-inconsistent ")) fallback=Unstable;
        else fallback=None;
    } else if (line.contains("PX13: BAT0 stage=first ") || line.contains("PX13: verified BAT0 threshold ") ||
               (line.contains("PX13: BAT0 stage=sysfs ") && line.contains(" ret=0 ack=1 "))) {
        fallback=None;
    }
    return previous!=pwmFault || old!=fallback;
}

Episodes::Result Episodes::update(const Report &r,qint64 now) {
    Result out;
    const auto active=r.keys();
    delivered.intersect(active);
    since.removeIf([&](auto it){return !active.contains(it.key());});
    for (const auto &i:r.issues) {
        if (delivered.contains(i.key)) continue;
        if (!since.contains(i.key)) since.insert(i.key,now);
        const auto due=qMax(since.value(i.key)+i.grace,last.value(i.key,-60000)+60000);
        const auto delay=due-now;
        if (delay<=0) out.ready.append(i);
        else if (out.checkIn<0 || delay<out.checkIn) out.checkIn=int(delay);
    }
    return out;
}
void Episodes::acknowledge(const QList<Issue> &issues,qint64 now) {
    for (const auto &issue:issues) if (since.contains(issue.key)) {
        delivered.insert(issue.key);
        last[issue.key]=now;
    }
}
}
