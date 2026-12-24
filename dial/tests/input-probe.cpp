#include "portal.h"
#include <QApplication>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <cstdio>

// Development-only. No contact with the DialPad agent or hardware.
class Probe final : public QWidget {
    InputPortal portal;
    QLabel *status;
    QPushButton *button;
    bool x=false,y=false,sent=false;
    int shortcuts=0;
public:
    Probe() {
        setWindowTitle("PX13 · Проверка ввода");
        auto *layout=new QVBoxLayout(this);
        status=new QLabel("Проба двух осей прокрутки и Shift+F9. Разрешите указатель и клавиатуру.");
        button=new QPushButton("Запросить доступ");
        button->setMinimumSize(450,165);
        button->setFocusPolicy(Qt::NoFocus);
        layout->addWidget(status);
        layout->addWidget(button);
        connect(&portal,&InputPortal::changed,this,[this] {
            if (portal.status()==InputPortal::Granted) {
                status->setText("Оставьте курсор над кнопкой и нажмите её.");
                button->setText("Отправить прокрутку и Shift+F9");
                button->setEnabled(true);
            } else if (!sent) status->setText("Портал не разрешил ввод.");
        });
        connect(button,&QPushButton::clicked,this,[this] {
            if (sent || !isActiveWindow() || !button->underMouse()) return;
            button->setEnabled(false);
            if (portal.status()!=InputPortal::Granted) {
                portal.request(InputPortal::Pointer|InputPortal::Keyboard);
                return;
            }
            sent=true;
            portal.scroll(0,1);
            portal.scroll(1,1);
            portal.shortcut(QKeyCombination(Qt::ShiftModifier,Qt::Key_F9).toCombined());
            QTimer::singleShot(1000,this,[this]{
                portal.close();
                std::printf("vertical=%d horizontal=%d shortcut=%d\n",y,x,shortcuts);
                qApp->exit(x && y && shortcuts==1 ? 0 : 1);
            });
        });
        QTimer::singleShot(90000,this,[]{qApp->exit(2);});
    }
    void keyPressEvent(QKeyEvent *e) override {
        if (sent && isActiveWindow() && e->key()==Qt::Key_F9 && e->modifiers()==Qt::ShiftModifier)
            ++shortcuts;
    }
    void wheelEvent(QWheelEvent *e) override {
        if (sent && isActiveWindow()) {
            x|=e->angleDelta().x()!=0 || e->pixelDelta().x()!=0;
            y|=e->angleDelta().y()!=0 || e->pixelDelta().y()!=0;
        }
        e->accept();
    }
};
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    Probe window;
    window.show();
    return app.exec();
}
