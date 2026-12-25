#include "io.h"
#include "menu.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QTextStream>
#include <libevdev/libevdev.h>
#include <libevdev/libevdev-uinput.h>
#include <linux/hidraw.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <csignal>
#include <memory>

namespace {
volatile std::sig_atomic_t stopped=0;
void interrupt(int) { stopped=1; }
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTextStream out(stdout), err(stderr);
    const auto args=app.arguments().mid(1);
    bool trial=args==QStringList{"--trial"};
    if (trial && (geteuid()==0 || getuid()==0)) {
        err << "Проба запускается только от обычного пользователя.\n";
        return 2;
    }
    const auto s=Settings::load();
    out << "PX13 DialPad " PX13_VERSION " · " << s.step << "° · касание " << s.tapMs << " мс · удержание " << s.longMs
        << " мс · активация " << s.holdMs << " мс · таймер " << s.idleSec << " с\n"
        << "Центр (" << s.x << ", " << s.y << "), диаметры " << s.diameter << "/" << s.center
        << "\nПо часовой — " << actionName(s.clockwise) << "\nПротив часовой — " << actionName(s.counter)
        << "\nРежим — " << (s.menu ? "радиальное меню" : "прямое управление")
        << "\nКасание — " << (s.exitArea==ExitArea::Anywhere ? QString("Выключить кольцо") :
                              s.menu ? QString("Открыть меню или выбрать") : actionName(s.tap))
        << "\nУдержание — " << (s.holdForMenu() ? QString("Открыть меню или выбрать") : actionName(s.longTap))
        << (s.swipeToActivate ? "\nВключение и выход — удержание и жест вниз-влево" : "\nВключение — удержание угла")
        << "\nУдержание угла для выхода — " << s.exitDelay() << " мс"
        << "\nСпособ выключения — " << exitAreaName(s.exitArea)
        << "\nПодсветка — " << (s.light ? "при активации" : "отключена") << Qt::endl;
    if (args.empty() || args==QStringList{"--status"}) return 0;
    if (!trial && args!=QStringList{"--monitor"}) return 2;
    const auto path=devicePath();
    if (path.isEmpty()) {err << "Тачпад PX13 не найден.\n"; return 1;}
    int fd=open(qPrintable(path),O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
    if (fd<0) {perror(qPrintable(path));return 1;}
    libevdev *raw=nullptr;
    if (libevdev_new_from_fd(fd,&raw)<0) return 1;
    Evdev dev(raw,libevdev_free);
    if (!matchesPad(raw)) return 1;
    Sink sink;
    if (trial && !sink.init(path,s)) {
        err << "Проверьте доступ к uinput и, для подсветки, к hidraw тачпада. Проба отменена.\n";
        return 1;
    }
    Output output(sink);
    for (int sig : {SIGINT,SIGTERM,SIGHUP,SIGPIPE}) std::signal(sig,interrupt);
    Dial dial(s);
    Menu::Model menu;
    qint64 menuDeadline=0;
    QElapsedTimer clock;
    clock.start();
    out << (trial ? "Проба 90 с. Обычный ввод остаётся активным. " : "Только чтение. ")
        << "Удерживайте правый верхний угол " << s.holdMs << " мс"
        << (s.swipeToActivate ? ", проведите вниз-влево и отпустите." : " и отпустите.")
        << " Выход Ctrl+C." << Qt::endl;
    auto key=[&](int code){return libevdev_get_event_value(raw,EV_KEY,code);};
    bool ok=true, down=key(BTN_TOUCH);
    int x=0,y=0;
    if (down) dial.cancelTouch();
    while (!stopped && (!trial || clock.elapsed()<90000)) {
        input_event e{};
        int rc=libevdev_next_event(raw,LIBEVDEV_READ_FLAG_NORMAL,&e);
        Event event;
        if (rc==-EAGAIN) {
            pollfd f{fd,POLLIN,0};
            int ready=poll(&f,1,100);
            if (ready<0 && errno==EINTR) continue;
            if (ready<0 || (f.revents&(POLLERR|POLLHUP|POLLNVAL))) {ok=false;break;}
            if (ready) continue;
            if (!down) event=dial.sample(0,0,false,clock.elapsed());
        } else if (rc!=LIBEVDEV_READ_STATUS_SUCCESS) {
            ok=false;
            break;
        } else {
            if (e.type!=EV_SYN || e.code!=SYN_REPORT) continue;
            down=key(BTN_TOUCH);
            if (key(BTN_TOOL_DOUBLETAP) || key(BTN_TOOL_TRIPLETAP) || key(BTN_TOOL_QUADTAP) ||
                key(BTN_TOOL_QUINTTAP)) dial.cancelTouch();
            if (down) {
                x=libevdev_get_event_value(raw,EV_ABS,ABS_X);
                y=libevdev_get_event_value(raw,EV_ABS,ABS_Y);
            }
            event=dial.sample(x,y,down,clock.elapsed());
        }
        if (!dial.active()) menu.reset();
        if (menu.visible() && clock.elapsed()>=menuDeadline)
            menu.consume(s,{Gesture::MenuTimeout});
        if (s.menu && Menu::input(event.gesture)) {
            event=menu.consume(s,event);
            if (menu.visible()) {
                menuDeadline=clock.elapsed()+Menu::timeoutMs;
                out << "Меню · пункт " << menu.view().index+1 << Qt::endl;
            }
        }
        if (trial && !output.send(event,dial.indicator(clock.elapsed()))) {ok=false;break;}
        if (event.gesture!=Gesture::None) out << event.text() << Qt::endl;
    }
    if (!output.stop()) {err << "Не удалось выключить подсветку.\n";ok=false;}
    if (!ok) err << "Ошибка устройства. Обработка остановлена.\n";
    close(fd);
    return ok ? 0 : 1;
}
