#include "dial.h"
#include <QCoreApplication>
#include <QTextStream>
#include <libevdev/libevdev.h>
#include <fcntl.h>
#include <unistd.h>
#include <memory>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTextStream out(stdout), err(stderr);
    const auto path = devicePath();
    const auto s = Settings::load();
    out << "PX13 DialPad 0.1 · " << (path.isEmpty() ? "Устройство не найдено" : path)
        << "\nЦентр (" << s.x << ", " << s.y << "), диаметры " << s.diameter << "/" << s.center
        << ", шаг " << s.step << "°, касание " << s.tapMs << " мс, активация "
        << s.holdMs << " мс, таймер " << s.idleSec << " с" << Qt::endl;
    if (argc == 1 || app.arguments().mid(1) == QStringList{"--status"}) return path.isEmpty();
    if (app.arguments().mid(1) != QStringList{"--monitor"} || path.isEmpty()) {
        err << "px13-dial [--status|--monitor]\n";
        return 2;
    }
    int fd = open(qPrintable(path), O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if (fd < 0) { perror(qPrintable(path)); return 1; }
    libevdev *raw = nullptr;
    if (libevdev_new_from_fd(fd, &raw) < 0) return 1;
    std::unique_ptr<libevdev, decltype(&libevdev_free)> dev(raw, libevdev_free);
    if (libevdev_get_id_vendor(raw) != 0x093a || libevdev_get_id_product(raw) != 0x3034 ||
        QString::fromUtf8(libevdev_get_name(raw)) != deviceName() ||
        libevdev_get_abs_maximum(raw, ABS_X) != 3911 || libevdev_get_abs_maximum(raw, ABS_Y) != 2382)
        return 1;
    Dial dial(s);
    out << "Только чтение. Удерживайте верхний правый угол и отпустите. Выход Ctrl+C." << Qt::endl;
    input_event e{};
    auto key = [&](int code){ return libevdev_get_event_value(raw, EV_KEY, code); };
    while (libevdev_next_event(raw, LIBEVDEV_READ_FLAG_BLOCKING|LIBEVDEV_READ_FLAG_NORMAL, &e) == 0) {
        if (e.type != EV_SYN || e.code != SYN_REPORT) continue;
        if (key(BTN_TOOL_DOUBLETAP) || key(BTN_TOOL_TRIPLETAP) || key(BTN_TOOL_QUADTAP)) {
            dial = Dial(s);
            continue;
        }
        auto event = dial.sample(libevdev_get_event_value(raw, EV_ABS, ABS_X),
                                 libevdev_get_event_value(raw, EV_ABS, ABS_Y),
                                 key(BTN_TOUCH), e.time.tv_sec*1000LL + e.time.tv_usec/1000);
        if (!event.isEmpty()) out << event << Qt::endl;
    }
    err << "Поток событий прерван. Перезапустите диагностику.\n";
    return 1;
}
