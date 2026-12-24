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
public:
    Probe() {
        setWindowTitle("PX13 · Проверка прокрутки");
        auto *layout=new QVBoxLayout(this);
        status=new QLabel("Сначала разрешите управление указателем через портал.");
        button=new QPushButton("Запросить доступ");
        button->setMinimumSize(450,165);
        button->setFocusPolicy(Qt::NoFocus);
        layout->addWidget(status);
        layout->addWidget(button);
        connect(&portal,&InputPortal::changed,this,[this] {
            if (portal.status()==InputPortal::Granted) {
                status->setText("Оставьте курсор над кнопкой и нажмите её.");
                button->setText("Проверить обе оси");
                button->setEnabled(true);
            } else if (!sent) status->setText("Портал не разрешил ввод.");
        });
        connect(button,&QPushButton::clicked,this,[this] {
            if (sent || !isActiveWindow() || !button->underMouse()) return;
            button->setEnabled(false);
            if (portal.status()!=InputPortal::Granted) {
                portal.request(InputPortal::Pointer);
                return;
            }
            sent=true;
            portal.scroll(0,1);
            portal.scroll(1,1);
            QTimer::singleShot(1000,this,[this]{
                portal.close();
                std::printf("vertical=%d horizontal=%d\n",y,x);
                qApp->exit(x && y ? 0 : 1);
            });
        });
        QTimer::singleShot(90000,this,[]{qApp->exit(2);});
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
