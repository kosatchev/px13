#include "dial.h"
#include <KConfig>
#include <KConfigGroup>
#include <QDir>
#include <QFile>
#include <cmath>
#include <numbers>

namespace {
QString configPath()
{
    return qEnvironmentVariable("PX13_DIAL_CONFIG", QStringLiteral("px13dialrc"));
}
struct Field { const char *name; int Settings::*member; };
constexpr Field fields[] = {
    {"StepDegrees", &Settings::step}, {"TapMs", &Settings::tapMs},
    {"ActivationMs", &Settings::holdMs}, {"IdleSeconds", &Settings::idleSec},
    {"X", &Settings::x}, {"Y", &Settings::y},
    {"Diameter", &Settings::diameter}, {"CenterDiameter", &Settings::center}
};
}

bool Settings::valid() const
{
    return step >= 5 && step <= 180 && tapMs >= 0 && tapMs <= 1000 &&
        holdMs >= 100 && holdMs <= 5000 && idleSec >= 0 && idleSec <= 600 &&
        diameter >= 400 && diameter <= 1600 && center >= 80 && center < diameter &&
        x >= 200 && x <= 1800 && y >= 200 && y <= 1500 &&
        2*x >= diameter && 2*y >= diameter;
}

Settings Settings::load()
{
    KConfig file(configPath(), KConfig::SimpleConfig);
    KConfigGroup group(&file, "DialPad");
    Settings s;
    for (auto f : fields)
        s.*f.member = group.readEntry(f.name, s.*f.member);
    return s.valid() ? s : Settings{};
}

bool Settings::save() const
{
    if (!valid()) return false;
    KConfig file(configPath(), KConfig::SimpleConfig);
    KConfigGroup group(&file, "DialPad");
    for (auto f : fields)
        group.writeEntry(f.name, this->*f.member);
    return file.syncNow();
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

QString Dial::sample(int x, int y, bool down, qint64 ms)
{
    if (phase == Up && on && s.idleSec && ms-last >= s.idleSec*1000)
        on = false;
    const bool corner = x >= 3911-246 && y <= 246;
    const double r = std::hypot(x-s.x, y-s.y);
    const double a = std::atan2(y-s.y, x-s.x)*180/std::numbers::pi;
    if (!down) {
        const auto previous = phase;
        phase = Up;
        if (previous == Up) return {};
        last = ms;
        if (previous == Center && ms-start >= s.tapMs) return "Центр";
        if (previous == Corner && ms-start >= s.holdMs) {
            on = !on;
            return on ? "Включено" : "Выключено";
        }
        return {};
    }
    last = ms;
    if (phase == Up) {
        start = ms;
        remainder = 0;
        angle = a;
        if (corner) phase = Corner;
        else if (!on || 2*r > s.diameter) phase = Ignore;
        else phase = 2*r < s.center ? Center : Ring;
    }
    if ((phase == Corner && !corner) || (phase == Center && 2*r >= s.center))
        phase = Ignore;
    if (phase != Ring) return {};
    if (2*r < s.center || 2*r > s.diameter) {
        phase = Ignore;
        return {};
    }
    remainder += std::remainder(a-angle, 360.);
    angle = a;
    int steps = int(remainder / s.step);
    remainder -= steps*s.step;
    if (!steps) return {};
    return QString(steps > 0 ? "По часовой × %1" : "Против часовой × %1").arg(std::abs(steps));
}
