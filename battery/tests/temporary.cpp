// SPDX-License-Identifier: GPL-2.0-or-later
#include "device.h"
#include <KPluginFactory>
#include <KCModule>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QLabel>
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
    auto *result=page->widget()->findChild<QLabel *>("result");
    auto *logging=page->widget()->findChild<QCheckBox *>("logging");
    auto *enabled=page->widget()->findChild<QCheckBox *>("enabled");
    CHECK(result && logging && enabled);
    auto waitSaved=[&] {
        QElapsedTimer clock;
        clock.start();
        while (page->needsSave() && clock.elapsed()<3000) {
            app.processEvents();
            QThread::msleep(5);
        }
        CHECK(!page->needsSave() && logging->isEnabled());
    };
    limit->setValue(93);
    device.writeThreshold(85);
    page->save(); // New reading since the last visible sample.
    CHECK(result->text().contains("изменился") && logging->isEnabled() && device.threshold()==85);
    std::ofstream(bat/"present")<<"0";
    page->save();
    CHECK(!limit->isEnabled() && limit->value()==93 && logging->isEnabled() && page->needsSave());
    page->save(); // A second click must never send -1 to the helper.
    CHECK(result->text().contains("BAT0 недоступен") && logging->isEnabled() && device.load()==Config{true,80});
    std::ofstream(bat/"present")<<"1";
    host.show();
    page->widget()->show();
    CHECK(limit->isEnabled() && limit->value()==93);
    page->save();
    waitSaved();
    CHECK(device.threshold()==93 && device.load()==Config{true,93});
    CHECK(result->text().contains("применён и сохранён"));
    std::ofstream(bat/"present")<<"0";
    page->load();
    logging->click();
    page->save();
    waitSaved();
    CHECK(fs::exists("config/battery-diagnostics") && enabled->isChecked());
    CHECK(result->text().contains("журнала сохранена"));
    enabled->click();
    page->save();
    waitSaved();
    CHECK(device.load()==Config{false,93} && readLine(thresholdPath)=="93");
    CHECK(result->text().contains("отключены"));
    // Let the periodic refresh run with a valid uncommitted number in
    // the editor. Hiding or changing focus would implicitly commit it.
    std::ofstream(bat/"present")<<"1";
    device.store({true,80});
    device.writeThreshold(80);
    page->load();
    limit->setFocus();
    app.processEvents();
    limit->selectAll();
    auto key=[&](QChar c) {
        QKeyEvent digit(QEvent::KeyPress,c.unicode(),Qt::NoModifier,QString(c));
        QApplication::sendEvent(limit,&digit);
    };
    key('9');
    page->save();
    CHECK(limit->text()=="9%" && page->needsSave() && device.threshold()==80 && logging->isEnabled());
    key('3');
    CHECK(limit->value()==80 && limit->text()=="93%" && !full->isEnabled());
    device.store({true,85});
    device.writeThreshold(85);
    auto *shown=page->widget()->findChild<QLabel *>("threshold");
    CHECK(shown);
    QElapsedTimer clock;
    clock.start();
    while (!shown->text().endsWith("85%") && clock.elapsed()<6000) {
        app.processEvents();
        QThread::msleep(10);
    }
    CHECK(shown->text().endsWith("85%") && limit->hasFocus() && limit->text()=="93%" && page->needsSave());
    auto *keep=page->widget()->findChild<QPushButton *>("keepDraft");
    CHECK(keep && keep->isVisible());
    page->save();
    CHECK(page->needsSave() && logging->isEnabled() && device.threshold()==85);
    keep->click();
    page->save();
    waitSaved();
    CHECK(device.threshold()==93 && device.load()==Config{true,93});

    // Cancel an incomplete edit after another window changed the threshold.
    limit->setFocus();
    app.processEvents();
    limit->selectAll();
    key('9');
    device.store({true,85});
    device.writeThreshold(85);
    QEvent shownAgain(QEvent::Show);
    QApplication::sendEvent(page->widget(),&shownAgain);
    CHECK(keep->isVisible() && limit->text()=="9%");
    limit->clearFocus();
    app.processEvents();
    CHECK(limit->value()==85 && !page->needsSave() && !keep->isVisible());
    page->save();
    CHECK(logging->isEnabled() && device.load()==Config{true,85} && device.threshold()==85);

    // Defaults must not accept a version that the clean editor has never
    // shown. Neither Apply nor the next periodic sample grants permission.
    enum class Defaults { reset, keepMine, alreadyShown };
    for (auto choice:{Defaults::reset,Defaults::keepMine,Defaults::alreadyShown}) {
        device.store({true,80});
        device.writeThreshold(80);
        page->load();
        CHECK(enabled->isChecked() && limit->value()==80 && !page->needsSave());
        device.store({true,85});
        device.writeThreshold(85);
        if (choice==Defaults::alreadyShown) {
            QApplication::sendEvent(page->widget(),&shownAgain);
            CHECK(limit->value()==85 && !page->needsSave());
        }
        page->defaults();
        CHECK(!enabled->isChecked() && limit->value()==80 && page->needsSave());
        if (choice!=Defaults::alreadyShown) {
            CHECK(keep->isVisible() && shown->text().endsWith("85%"));
            page->save();
            CHECK(logging->isEnabled() && page->needsSave() && device.load()==Config{true,85});
            QApplication::sendEvent(page->widget(),&shownAgain);
            CHECK(keep->isVisible() && shown->text().endsWith("85%") && !enabled->isChecked());
            if (choice==Defaults::reset) {
                page->load();
                CHECK(!keep->isVisible() && !page->needsSave() && enabled->isChecked() && limit->value()==85);
                continue;
            }
            keep->click();
        }
        CHECK(!keep->isVisible());
        page->save();
        waitSaved();
        CHECK(device.load()==Config{} && device.threshold()==85);
    }

    // Let the helper finish its atomic save without delivering the Qt
    // completion callback. Another writer can already supersede the result.
    enum class Late { profile, disabled, reset, threshold, unreadable, missing };
    for (auto change:{Late::profile,Late::disabled,Late::reset,Late::threshold,Late::unreadable,Late::missing}) {
        device.store({true,80});
        device.writeThreshold(80);
        page->load();
        limit->setValue(93);
        page->save();
        CHECK(!logging->isEnabled());
        clock.restart();
        while (device.load()!=Config{true,93} && clock.elapsed()<3000) QThread::msleep(5);
        CHECK(device.load()==Config{true,93} && device.threshold()==93);
        if (change==Late::unreadable) std::ofstream(configPath)<<"broken";
        else if (change==Late::missing) std::ofstream(bat/"present")<<"0";
        else {
            if (change!=Late::threshold) device.store({change!=Late::disabled,85});
            if (change!=Late::disabled) device.writeThreshold(85);
            if (change==Late::reset) page->load();
        }
        waitSaved();
        CHECK(!result->text().contains("применён и сохранён"));
        if (change==Late::missing) {
            CHECK(!limit->isEnabled() && result->text().contains("подтвердить текущий порог BAT0"));
            std::ofstream(bat/"present")<<"1";
        } else if (change==Late::unreadable) {
            CHECK(!limit->isEnabled() && result->text().contains("Повреждена"));
        } else if (change==Late::threshold) {
            CHECK(result->text().contains("85%") && back->isEnabled());
            CHECK(device.load()==Config{true,93} && device.threshold()==85);
        } else {
            CHECK(result->text().contains("изменились") && !keep->isVisible());
            CHECK(limit->value()==85 && enabled->isChecked()==(change!=Late::disabled));
            CHECK(device.load()==Config{change!=Late::disabled,85});
        }
    }
}
