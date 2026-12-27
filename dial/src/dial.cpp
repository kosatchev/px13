#include "profiles.h"
#include "shortcut.h"
#include <KConfig>
#include <KConfigGroup>
#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <cmath>
#include <numbers>

namespace {
QString configPath()
{
    return qEnvironmentVariable("PX13_DIAL_CONFIG", QStringLiteral("px13dialrc"));
}
QString localConfigFile() {
    const auto path=configPath();
    if (QDir::isAbsolutePath(path)) return path;
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)).filePath(path);
}

QByteArray snapshot() {
    QFile f(localConfigFile());
    if (!f.exists()) return "absent";
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!f.open(QIODevice::ReadOnly) || !hash.addData(&f) || f.error()!=QFile::NoError) return {};
    return hash.result();
}
struct Field { const char *name; int Settings::*member; };
constexpr Field fields[] = {
    {"Acceleration",&Settings::acceleration}, {"StepDegrees", &Settings::step}, {"TapMs", &Settings::tapMs},
    {"ActivationMs", &Settings::holdMs}, {"IdleSeconds", &Settings::idleSec},
    {"ExitHoldMs", &Settings::exitHoldMs},
    {"X", &Settings::x}, {"Y", &Settings::y},
    {"Diameter", &Settings::diameter}, {"CenterDiameter", &Settings::center},
    {"LongTapMs", &Settings::longMs}
};
struct Binding { const char *name; Action Settings::*member; };
constexpr Binding bindings[] = {
    {"Clockwise", &Settings::clockwise}, {"Counterclockwise", &Settings::counter},
    {"Tap", &Settings::tap}, {"LongTap", &Settings::longTap}
};
struct Choice { const char *id; const char *label; };
constexpr Choice choices[] = {
    {"none","Без действия"}, {"volume-up","Громче"}, {"volume-down","Тише"},
    {"mute","Включить / выключить звук"}, {"play","Воспроизведение / пауза"},
    {"next","Следующий трек"}, {"previous","Предыдущий трек"},
    {"brightness-up","Экран ярче"}, {"brightness-down","Экран темнее"},
    {"scroll-up","Прокрутить вверх"}, {"scroll-down","Прокрутить вниз"},
    {"scroll-left","Прокрутить влево"}, {"scroll-right","Прокрутить вправо"},
    {"window-next","Следующее окно"}, {"window-previous","Предыдущее окно"},
    {"desktop-next","Следующий рабочий стол"}, {"desktop-previous","Предыдущий рабочий стол"},
    {"shortcut","Сочетание клавиш"}
};
static_assert(std::size(choices)==size_t(Action::Count));
constexpr Choice exitAreas[] = {
    {"outside","Вне кольца, включая угол"},
    {"corner","Только в правом верхнем углу"},
    {"anywhere","В любой области тачпада"},
    {"gesture","Выключать жестом"}
};
static_assert(std::size(exitAreas)==size_t(ExitArea::Count));
constexpr int exitMinMs=20, exitSlop=60;
}

QString exitAreaName(ExitArea area) {
    return QString::fromUtf8(exitAreas[int(area)].label);
}

QString actionName(Action a) {
    return QString::fromUtf8(choices[int(a)].label);
}

QString Event::text() const {
    QString label;
    switch (gesture) {
    case Gesture::None: return {};
    case Gesture::MenuTimeout: return "Меню закрыто";
    case Gesture::Enabled: return "Кольцо включено";
    case Gesture::Disabled: return "Кольцо выключено";
    case Gesture::Timeout: return "Таймер истёк";
    case Gesture::Clockwise: label="По часовой"; break;
    case Gesture::Counter: label="Против часовой"; break;
    case Gesture::Tap: label="Касание"; break;
    case Gesture::LongTap: label="Удержание"; break;
    }
    return label + " · " + actionName(action) + (count>1 ? QString(" × %1").arg(count) : QString());
}

bool Settings::valid() const
{
    for (auto b : bindings)
        if (this->*b.member < Action::None || this->*b.member >= Action::Count) return false;
    if (!apps.isEmpty() && !Profiles::valid(*this)) return false;
    return acceleration>=1 && acceleration<=4 && scrollStep>=1 && scrollStep<=4 && layout.valid() && exitArea>=ExitArea::Outside && exitArea<ExitArea::Count &&
        step >= 5 && step <= 180 && tapMs >= 0 && tapMs <= 1000 &&
        longMs >= 100 && longMs <= 5000 && (!hasCenterHold() || longMs>tapMs) &&
        (!holdForMenu() || longMs>exitTapMaxMs) &&
        holdMs >= 100 && holdMs <= 5000 && exitHoldMs >= 100 && exitHoldMs <= 5000 &&
        idleSec >= 0 && idleSec <= 600 &&
        diameter >= 400 && diameter <= 1600 && center >= 80 && center <= 1500 && center < diameter &&
        x >= 200 && x <= 1800 && y >= 200 && y <= 1500 &&
        2*x >= diameter && 2*y >= diameter;
}

Settings Settings::load(bool *damagedApps,QByteArray *revision)
{
    if (revision) *revision=snapshot();
    KConfig file(configPath(), KConfig::SimpleConfig);
    KConfigGroup group(&file, "DialPad");
    Settings s;
    for (auto f : fields)
        s.*f.member = group.readEntry(f.name, s.*f.member);
    // Older profiles shared one duration for activation and exit.
    if (!group.hasKey("ExitHoldMs")) s.exitHoldMs=s.holdMs;
    s.swipeToActivate=group.readEntry("SwipeToActivate",false);
    s.menu=group.readEntry("RadialMenu",false);
    s.scrollStep=qBound(1,group.readEntry("ScrollStep",1),4);
    s.invertVertical=group.readEntry("InvertVertical",false);
    s.invertHorizontal=group.readEntry("InvertHorizontal",false);
    for (int i=0;i<4;i++) s.shortcuts[i]=group.readEntry(QString("Shortcut%1").arg(i),0);
    bool damaged=!s.layout.decode(group.readEntry("MenuLayout",s.layout.encode()));
    s.light=group.readEntry("Light",s.light);
    s.enabled=group.readEntry("Enabled",false);
    s.autoStart=group.readEntry("AutoStart",false);
    auto area=group.readEntry("ExitTapArea",QString{});
    for (int i=0;i<int(ExitArea::Count);++i)
        if (area==QLatin1String(exitAreas[i].id)) s.exitArea=ExitArea(i);
    for (auto b : bindings) {
        const auto id=group.readEntry(b.name,QString::fromLatin1(choices[int(s.*b.member)].id));
        s.*b.member=Action::None;
        for (int i=0;i<int(Action::Count);++i)
            if (id==QLatin1String(choices[i].id)) s.*b.member=Action(i);
    }
    s.shortcuts=Profile::from(s).shortcuts;
    // Validate common settings independently so a bad shortcut cannot
    // silently discard unrelated application assignments.
    if (!Profile::from(s).valid()) {
        damaged=true;
        const Settings defaults;
        int i=0;
        for (auto b:bindings) {
            if (s.*b.member==Action::Shortcut && !Shortcut::parse(s.shortcuts[i]).size) {
                s.*b.member=defaults.*b.member;
                s.shortcuts[i]=0;
            }
            ++i;
        }
    }
    if (!s.valid()) {
        damaged=true;
        auto common=Profile::from(s);
        s=Settings{};
        common.apply(s);
    }
    damaged|=group.hasKey("ApplicationsV1") &&
        !Profiles::loadApps(s,group.readEntry("ApplicationsV1",QByteArray{}));
    if (revision && *revision!=snapshot()) revision->clear();
    if (damagedApps) *damagedApps=damaged;
    if (damaged) s.enabled=false; // Never silently run common bindings for every app.
    return s;
}

bool Settings::save(bool replaceDamaged,QByteArray *revision,bool *conflict) const
{
    if (conflict) *conflict=false;
    QLockFile lock(localConfigFile()+".px13-lock");
    if (!lock.tryLock(0) || (revision && (revision->isEmpty() || *revision!=snapshot()))) {
        if (conflict) *conflict=true;
        return false;
    }
    auto profile=Profile::from(*this);
    if (!valid() || !profile.valid()) return false;
    bool damaged=false;
    Settings::load(&damaged);
    if (damaged!=replaceDamaged) return false;
    KConfig file(configPath(), KConfig::SimpleConfig);
    KConfigGroup group(&file, "DialPad");
    for (auto f : fields)
        group.writeEntry(f.name, this->*f.member);
    for (auto b : bindings)
        group.writeEntry(b.name,QString::fromLatin1(choices[int(this->*b.member)].id));
    if (apps.isEmpty()) group.deleteEntry("ApplicationsV1");
    else group.writeEntry("ApplicationsV1",Profiles::saveApps(*this));
    group.writeEntry("Light",light);
    group.writeEntry("SwipeToActivate",swipeToActivate);
    group.writeEntry("RadialMenu",menu);
    group.writeEntry("ScrollStep",scrollStep);
    group.writeEntry("InvertVertical",invertVertical);
    group.writeEntry("InvertHorizontal",invertHorizontal);
    for (int i=0;i<4;i++) group.writeEntry(QString("Shortcut%1").arg(i),profile.shortcuts[i]);
    group.writeEntry("MenuLayout",layout.encode());
    group.writeEntry("Enabled",enabled);
    group.writeEntry("AutoStart",autoStart);
    group.writeEntry("ExitTapArea",QString::fromLatin1(exitAreas[int(exitArea)].id));
    if (!file.syncNow()) return false;
    if (revision) {
        *revision=snapshot();
        if (revision->isEmpty()) return false;
    }
    return true;
}

QString deviceName() { return QStringLiteral("ASCP1A03:00 093A:3034 Touchpad"); }

QString devicePath()
{
    QDir dir("/sys/class/input");
    QString result;
    for (const auto &name : dir.entryList({"event*"}, QDir::Dirs)) {
        QFile file(dir.filePath(name + "/device/name"));
        if (file.open(QFile::ReadOnly) && file.readLine().trimmed() == deviceName().toUtf8()) {
            if (!result.isEmpty()) return {};
            result = "/dev/input/" + name;
        }
    }
    return result;
}

double Dial::holdProgress(qint64 ms) const
{
    if (toggleReady(ms)) return 1.;
    int total=phase==Corner ? (s.swipeToActivate ? s.holdMs : cornerDelay()) :
              phase==Center && s.hasCenterHold() ? s.longMs : 0;
    return total ? std::min(1.,double(ms-start)/total) : -1;
}

static bool isCorner(int x,int y) {
    return x >= 3911-246 && x<=3911 && y>=0 && y <= 246;
}

Event Dial::sample(int x, int y, bool down, qint64 ms)
{
    if (auto idle=idleDeadline(); idle && ms>=*idle) {
        on = false;
        phase = down ? Ignore : Up;
        return {Gesture::Timeout};
    }
    inCorner = isCorner(x,y);
    if (!on && phase!=Corner && (phase!=Up || !down || !inCorner)) {
        phase=down ? Ignore : Up;
        return {};
    }
    if (down && (x<0 || x>3911 || y<0 || y>2382)) {
        cancelTouch();
        return {};
    }
    const double r = std::hypot(x-s.x, y-s.y);
    // A stroke that returns to its starting point is still a stroke.
    if (phase!=Up && tapCandidate && std::hypot(x-startX,y-startY)>exitSlop)
        tapCandidate=false;
    if (!down) {
        const auto previous = phase;
        const bool toggle=toggleReady(ms);
        phase = Up;
        if (previous == Up) return {};
        last = ms;
        if (previous == Ignore) return {};
        const auto elapsed=ms-start;
        const bool shortTap=tapCandidate && elapsed>=exitMinMs && elapsed<=Settings::exitTapMaxMs;
        if (toggle || (previous==Corner && on && inCorner && shortTap)) {
            on = !on;
            return {on ? Gesture::Enabled : Gesture::Disabled};
        }
        if (previous == Center && 2*r < s.center && ms-start >= s.tapMs) {
            if (s.hasCenterHold() && ms-start>=s.longMs)
                return {Gesture::LongTap,s.longTap};
            if (s.exitArea!=ExitArea::Anywhere) return {Gesture::Tap,s.tap};
        }
        if ((previous==Outside && s.exitArea==ExitArea::Outside) ||
            (s.exitArea==ExitArea::Anywhere && shortTap)) {
            on=false;
            return {Gesture::Disabled};
        }
        return {};
    }
    last = ms;
    if (phase == Up) {
        start = ms;
        startX=x;
        startY=y;
        swipe=Swipe::Waiting;
        tapCandidate=on && s.exitArea!=ExitArea::GestureOnly;
        direction=0;
        remainder = 0;
        if (inCorner) phase = Corner;

        else if (2*r > s.diameter) phase = Outside;
        else if (2*r < s.center) phase = Center;
        else {
            phase=Ring;
            angle=std::atan2(y-s.y,x-s.x)*180/std::numbers::pi;
            return {};
        }
    }
    if (phase==Corner && s.swipeToActivate) {
        // Both directions use the same delay before motion. A stationary
        // exit still has its own timer. Distances are absolute pad units.
        const int dx=startX-x,dy=y-startY;
        constexpr int drift=120, distance=200;
        if (std::abs(dx)<=drift && std::abs(dy)<=drift) {
            if (swipe!=Swipe::Waiting) phase=Ignore; // returned to origin
        } else if (ms-start<s.holdMs || dx < -drift || dy < -drift) {
            phase=Ignore;
        } else if (swipe!=Swipe::Ready) {
            // Allow a curved approach and keep a completed diagonal through lift.
            const bool diagonal=dx>=distance && dy>=distance && std::max(dx,dy)<=2*std::min(dx,dy);
            swipe=diagonal ? Swipe::Ready : Swipe::Moving;
        }
        return {};
    }
    // Leaving the starting zone ends its hold or rotation. A small
    // displacement can still be a tap anywhere until the finger lifts.
    if ((phase==Corner && !inCorner) || (phase==Center && 2*r>=s.center) ||
        (phase==Ring && (2*r<s.center || 2*r>s.diameter)))
        phase = TapOnly;
    if (phase != Ring) return {};
    const double a=std::atan2(y-s.y,x-s.x)*180/std::numbers::pi;
    const double delta=std::remainder(a-angle,360.);
    if (s.acceleration>1 && delta!=0) {
        const int sign=delta>0 ? 1 : -1;
        if (sign!=direction || ms-lastMove>=150 || ms<lastMove) {
            lastStep=-1;
            travel=0;
        }
        direction=sign;
        travel+=std::abs(delta);
        lastMove=ms;
    }
    if (s.scrolls() && delta*remainder<0) remainder=0;
    remainder += delta;
    angle = a;
    int steps = int(remainder / s.step);
    remainder -= steps*s.step;
    if (!steps) return {};
    tapCandidate=false;
    Event event{steps>0 ? Gesture::Clockwise : Gesture::Counter,
                steps>0 ? s.clockwise : s.counter,std::abs(steps)};
    if (s.acceleration>1) {
        if (lastStep>=0 && ms>lastStep) {
            const double speed=1000*travel/(ms-lastStep);
            event.factor=std::min(s.acceleration,speed>=720 ? 4 : speed>=540 ? 3 : speed>=360 ? 2 : 1);
        }
        lastStep=ms;
        travel=0;
    }
    // A menu can replace the binding. Scale only once its sector is known.
    return s.menu ? event : event.scaled();
}
