// SPDX-License-Identifier: GPL-2.0-or-later
#include "device.h"
#include <KPluginFactory>
#include <KCModule>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QThread>

using namespace battery;
#define CHECK(...) require((__VA_ARGS__), #__VA_ARGS__)
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    QTemporaryDir tmp;
    CHECK(argc==2 && tmp.isValid() && QDir::setCurrent(tmp.path()));
    for (auto path:{bat,dmi,configPath.parent_path()}) fs::create_directory(path);
    std::ofstream(dmi/"sys_vendor")<<"ASUS";
    std::ofstream(dmi/"product_name")<<"ProArt PX13 HN7306EA";
    std::ofstream(dmi/"board_name")<<"HN7306EA";
    std::ofstream(bat/"type")<<"Battery";
    std::ofstream(bat/"present")<<"1";
    std::ofstream(bat/"capacity")<<"60";
    std::ofstream(bat/"status")<<"Charging";
    std::ofstream(thresholdPath)<<"80";
    Device device;
    device.store({true,80});
    QWidget host;
    const KPluginMetaData meta(QString::fromLocal8Bit(argv[1]));
    auto *page=KPluginFactory::instantiatePlugin<KCModule>(meta,&host).plugin;
    CHECK(page);
    auto *full=page->widget()->findChild<QPushButton *>("full");
    auto *back=page->widget()->findChild<QPushButton *>("restore");
    auto *limit=page->widget()->findChild<QSpinBox *>("limit");
    CHECK(full && back && limit);
    auto click=[&](QPushButton *button) {
        CHECK(button->isEnabled());
        button->click();
        QElapsedTimer clock;
        clock.start();
        while (!limit->isEnabled() && clock.elapsed()<3000) {
            app.processEvents();
            QThread::msleep(5);
        }
        CHECK(limit->isEnabled() && !page->needsSave() && device.load()==Config{true,80});
    };
    click(full);
    CHECK(device.isFull() && device.threshold()==100 && back->isEnabled());
    // Another writer restored 80% while no watch was attached.
    device.writeThreshold(80);
    CHECK(QProcess::execute(app.applicationDirPath()+"/battery-fixture",{"resume"})==0);
    CHECK(device.isFull() && device.threshold()==80);
    page->load();
    CHECK(!full->isEnabled() && back->isEnabled());
    limit->setValue(85);
    CHECK(!back->isEnabled() && !full->isEnabled() && page->needsSave());
    page->load();
    click(back);
    CHECK(!device.isFull() && device.threshold()==80 && !back->isEnabled());
    click(full);
    CHECK(device.isFull() && device.threshold()==100);
    click(back);
    CHECK(!device.isFull() && device.threshold()==80);
}
