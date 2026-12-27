// SPDX-License-Identifier: GPL-2.0-or-later
#include "JournalPanel.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>

#define CHECK(expr) do { if (!(expr)) qFatal("Line %d: %s",__LINE__,#expr); } while (false)

int main(int argc,char **argv) {
    QApplication app(argc,argv);
    enum class Timing { immediate, notified, frozen };
    for (bool existing:{false,true}) for (bool initiallyOn:{false,true})
    for (auto timing:{Timing::immediate,Timing::notified,Timing::frozen}) {
        if (!existing && initiallyOn) continue;
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const auto dir=tmp.filePath("settings/px13"),marker=dir+"/logging";
        if (existing) CHECK(QDir().mkpath(dir));
        if (initiallyOn) px13::diagnosticsAt(marker.toStdString(),true);
        px13::JournalPanel first("test","Test",false,marker),second("test","Test",false,marker);
        auto *one=first.findChild<QCheckBox *>("logging");
        auto *two=second.findChild<QCheckBox *>("logging");
        CHECK(one && two && first.requested()==initiallyOn && !first.dirty());
        one->click();
        CHECK(first.dirty());
        if (timing==Timing::frozen) first.freeze(true);
        two->click();
        CHECK(second.saveUser() && !second.dirty());
        if (timing==Timing::frozen) {
            app.processEvents();
            CHECK(first.dirty());
            first.freeze(false);
        }
        if (timing!=Timing::immediate) {
            QElapsedTimer clock;
            clock.start();
            while (first.dirty() && clock.elapsed()<1000) {
                app.processEvents();
                QThread::msleep(5);
            }
            CHECK(!first.dirty() && first.requested()!=initiallyOn);
        }
        // A click can beat the queued directory notification. It must
        // still be compared with the value committed by the other editor.
        one->click();
        CHECK(first.requested()==initiallyOn && first.dirty());
        app.processEvents();
        CHECK(first.dirty() && first.saveUser());
        CHECK(QFile::exists(marker)==initiallyOn && !first.dirty());
        second.load();
        CHECK(second.requested()==initiallyOn && !second.dirty());
    }
}
