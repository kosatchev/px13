#include "radial.h"
#include <LayerShellQt/Window>
#include <QGuiApplication>
#include <QRasterWindow>
#include <QScreen>
#include <QSocketNotifier>
#include <QTimer>
#include <unistd.h>
#include <cstdio>

class Overlay final : public QRasterWindow {
    Menu::View view;
public:
    explicit Overlay(QScreen *target=nullptr) {
        setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus |
                 Qt::WindowTransparentForInput | Qt::WindowStaysOnTopHint);
        auto fmt=format();
        fmt.setAlphaBufferSize(8);
        setFormat(fmt);
        resize(328,328);
        if (target) setScreen(target);
        if (qGuiApp->platformName().startsWith("wayland")) {
            using Layer=LayerShellQt::Window;
            auto *surface=Layer::get(this);
            surface->setScope("px13-dial");
            surface->setLayer(Layer::LayerOverlay);
            surface->setAnchors(Layer::AnchorNone);
            surface->setExclusiveZone(-1);
            surface->setKeyboardInteractivity(Layer::KeyboardInteractivityNone);
            if (target) surface->setScreen(target);
            else surface->setWantsToBeOnActiveScreen(true);
        } else if (screen()) {
            setPosition(screen()->availableGeometry().center()-QPoint(width()/2,height()/2));
        }
    }
    void display(Menu::View next) {
        view=next;
        if (!isVisible()) show();
        update();
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.fillRect(QRect(QPoint(),size()),Qt::transparent);
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        Menu::paint(p,QRect(QPoint(),size()),qGuiApp->palette(),view);
    }
};
int main(int argc,char **argv) {
    QGuiApplication app(argc,argv);
    app.setQuitOnLastWindowClosed(false);
    bool focus=false;
    QObject::connect(&app,&QGuiApplication::focusWindowChanged,[&](QWindow *w){if(w) focus=true;});
    if (app.arguments().mid(1)==QStringList{"--probe"}) {
        for (auto *screen:app.screens()) {
            Overlay window(screen);
            window.display({});
            QEventLoop loop;
            QTimer::singleShot(800,&loop,&QEventLoop::quit);
            loop.exec();
            std::printf("scale=%.2f exposed=%d target=%d focus=%d\n",window.devicePixelRatio(),
                        window.isExposed(),window.screen()==screen,focus);
            if (!window.isExposed() || window.screen()!=screen || focus) return 1;
        }
        return app.screens().isEmpty();
    }
    if (argc!=1) return 2;
    Overlay window;
    QSocketNotifier input(STDIN_FILENO,QSocketNotifier::Read);
    QTimer watchdog;
    watchdog.setSingleShot(true);
    QObject::connect(&watchdog,&QTimer::timeout,&app,&QCoreApplication::quit);
    watchdog.start(Menu::timeoutMs+1000);
    QByteArray pending;
    QObject::connect(&input,&QSocketNotifier::activated,[&] {
        char data[256];
        auto n=read(STDIN_FILENO,data,sizeof(data));
        if (n<=0) {app.quit();return;}
        pending.append(data,n);
        while (pending.size()>=6) {
            Menu::View view;
            view.size=uint8_t(pending[0]);
            view.index=uint8_t(pending[1]);
            if (view.size<2 || view.size>4 || view.index>=view.size) {app.exit(2);return;}
            for (int i=0;i<view.size;i++) {
                view.items[i]=Menu::Item(uint8_t(pending[2+i]));
                if (view.items[i]>=Menu::Item::Count) {app.exit(2);return;}
            }
            pending.remove(0,6);
            window.display(view);
            watchdog.start(Menu::timeoutMs+1000);
        }
    });
    return app.exec();
}
