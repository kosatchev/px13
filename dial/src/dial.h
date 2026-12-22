#pragma once
#include <QString>

struct Settings {
    int step = 45, tapMs = 20, holdMs = 1000, idleSec = 30;
    int x = 524, y = 492, diameter = 905, center = 358;
    bool operator==(const Settings &) const = default;
    bool valid() const;
    static Settings load();
    bool save() const;
};

QString deviceName();
QString devicePath();

class Dial {
public:
    explicit Dial(Settings config) : s(config) {}
    QString sample(int x, int y, bool down, qint64 ms);
    bool active() const { return on; }
private:
    Settings s;
    enum Phase { Up, Ignore, Corner, Center, Ring } phase = Up;
    bool on = false;
    qint64 start = 0, last = 0;
    double angle = 0, remainder = 0;
};
