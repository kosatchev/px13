// SPDX-License-Identifier: GPL-2.0-or-later
#include "device.h"
#include "../../common/LogMarker.h"
#include <KCModule>
#include <KPluginFactory>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QPushButton>
#include <QTemporaryDir>
#include <QThread>
#include <iostream>
using namespace px;

// Only the test plugin invokes this executable in place of pkexec.
static int request(int argc,char **argv) {
    if (std::string(argv[1])!="/usr/libexec/px13-gpud") return 2;
    const std::string action=argv[2],arg=argv[3];
    const bool logOnly=action=="--logging" && argc==4;
    const bool both=action=="--save-with-logging" && argc==5;
    if (!logOnly && !both && !(action=="--request" && arg=="save" && argc==5)) return 2;
    std::ofstream("requests",std::ios::app)<<(logOnly?"L":both?"B":"S");
    if (fs::exists("cancel")) return 126;
    if (fs::exists("deny")) {std::cerr<<"Отказ службы";return 1;}
    if (fs::exists("skip-write")) return 0;
    try {
        Config next;
        if (!logOnly) {
            const auto save=parseSave(argv[4]);
            save.verify(config());
            next=save.next;
        }
        if (both || logOnly) px13::diagnosticsAt("gpu-logging",px13::loggingMode(arg));
        if (!logOnly) {
            atomicFile(configFile,encode(next));
            atomicFile(statusPath,GpuStatus{GpuState::ready,"test"}.encode());
        }
    } catch (const std::exception &e) {std::cerr<<e.what(); return 1;}
    return 0;
}

int main(int argc,char **argv) {
    if (argc==5 || argc==4) return request(argc,argv);
    QApplication app(argc,argv);
    if (argc!=2) return 2;
    QTemporaryDir tmp;
    require(tmp.isValid() && QDir::setCurrent(tmp.path()),"Test directory");
    atomicFile(statusPath,GpuStatus{GpuState::ready,"test"}.encode());
    const KPluginMetaData meta(QString::fromLocal8Bit(argv[1]));
    QWidget parent;
    auto open=[&](QWidget &host) {
        auto *m=KPluginFactory::instantiatePlugin<KCModule>(meta,&host).plugin;
        require(m && !m->needsSave(),"Expected clean module");
        return m;
    };
    auto *module=open(parent);
    auto *page=module->widget();
    auto *ac=page->findChild<QCheckBox *>("mainsEnabled");
    auto *balanced=page->findChild<QComboBox *>("mainsProfile1");
    auto *note=page->findChild<QLabel *>("result");
    require(ac && balanced && note,"Missing settings");
    auto *metrics=page->findChild<QLabel *>("metrics");
    auto *trial=page->findChild<QPushButton *>("trial");
    require(metrics && trial && !trial->isEnabled(),"Unexpected hidden telemetry");
    parent.show();
    page->show();
    page->hide();
    page->show();
    QElapsedTimer wait;
    wait.start();
    while (!trial->isEnabled() && wait.elapsed()<3000) {
        app.processEvents();
        QThread::msleep(5);
    }
    require(metrics->text()=="worker" && trial->isEnabled() &&
            trial->text().contains("батареи"),"Background telemetry failed");
    page->hide();
    require(!trial->isEnabled(),"Stale source after hide");
    auto until=[&](auto condition) {
        QElapsedTimer clock;
        clock.start();
        while (!condition() && clock.elapsed()<3000) {
            app.processEvents();
            QThread::msleep(5);
        }
        return condition();
    };
    auto apply=[&](bool reset=false,bool externalLogging=false) {
        require(module->needsSave(),"Expected unsaved changes");
        module->save();
        if (externalLogging) px13::diagnosticsAt("gpu-logging",true);
        if (reset) {
            module->load();
            module->defaults();
            require(!ac->isEnabled() && balanced->currentData().toInt()==1850,"Reset before completion");
        }
        module->save(); // Already awaiting the first helper.
        require(until([&]{return ac->isEnabled();}),"Request did not finish");
    };
    auto *logging=page->findChild<QCheckBox *>("logging");
    require(logging && !logging->isChecked(),"Logging default");
    logging->click();
    require(logging->isChecked() && module->needsSave() && !fs::exists("requests"),"Logging changed GPU");
    module->load();
    require(!logging->isChecked() && !module->needsSave() && !fs::exists("requests"),"Discard failed");
    logging->click();
    atomicFile("deny","1");
    apply();
    require(module->needsSave() && !fs::exists("gpu-logging") && !fs::exists(configFile),"Denied logging applied");
    fs::remove("deny");
    apply();
    require(!module->needsSave() && fs::exists("gpu-logging") && !fs::exists(configFile),"Logging changed GPU");
    module->defaults();
    require(module->needsSave() && !logging->isChecked() && fs::exists("gpu-logging"),"Defaults wrote files");
    ac->setChecked(true);
    balanced->setCurrentIndex(balanced->findData(1850));
    atomicFile("deny","1");
    apply();
    require(module->needsSave() && note->text().contains("Отказ службы") &&
            fs::exists("gpu-logging") && !fs::exists(configFile),"Lost unsaved input on failure");
    fs::remove("deny");
    atomicFile("skip-write","1");
    apply();
    require(module->needsSave() && note->text().contains("gpu.conf"),"Missing file accepted");
    fs::remove("skip-write");
    apply(true);
    require(ac->isChecked() && balanced->currentData().toInt()==1850,"Deferred reset lost settings");
    require(!module->needsSave() && note->text()=="Настройки сохранены","Apply remained enabled");
    module->save();
    require(ac->isEnabled() && readText("requests")=="LLBBB" && !fs::exists("gpu-logging"),"Repeated authorization");
    page->show();
    delete module; // Close with a pending telemetry request.
    QWidget reopened;
    module=open(reopened);
    page=module->widget();
    require(page->findChild<QCheckBox *>("mainsEnabled")->isChecked() &&
            page->findChild<QComboBox *>("mainsProfile1")->currentData().toInt()==1850 &&
            !page->findChild<QCheckBox *>("batteryEnabled")->isChecked(),"Reopen lost settings");
    ac=page->findChild<QCheckBox *>("mainsEnabled");
    balanced=page->findChild<QComboBox *>("mainsProfile1");
    note=page->findChild<QLabel *>("result");
    auto newer=config();
    newer.battery.enabled=true;
    newer.battery.caps[1]=1300;
    atomicFile(configFile,encode(newer));
    balanced->setCurrentIndex(balanced->findData(1800));
    apply(false,true);
    require(page->findChild<QCheckBox *>("logging")->isChecked(),"Missed external logging change");
    require(module->needsSave() && config()==newer && note->text().contains("изменились") &&
            balanced->currentData().toInt()==1800,"Stale editor overwrote battery limits");
    module->load();
    require(!module->needsSave() && page->findChild<QCheckBox *>("batteryEnabled")->isChecked(),"Reload failed");
    auto *recover=page->findChild<QPushButton *>("recoverProfile");
    trial=page->findChild<QPushButton *>("trial");
    require(recover && trial && recover->isHidden(),"Unexpected recovery action");
    newer.mains.caps[1]=1300;
    atomicFile(configFile,encode(newer));
    atomicFile(statusPath,GpuStatus{GpuState::recovering,"Очистка лимита"}.encode());
    const auto requests=readText("requests");
    reopened.show();
    page->show();
    auto *status=page->findChild<QLabel *>("status");
    auto *reset=page->findChild<QPushButton *>("reset");
    require(status && reset && until([&]{return status->text()=="Очистка лимита";}) &&
            !trial->isEnabled() && !reset->isEnabled() && recover->isHidden(),"Recovery still allows changes");
    balanced->setCurrentIndex(balanced->findData(1500));
    for (auto state:{GpuState::recovering,GpuState::sleeping,GpuState::stopped}) {
        atomicFile(statusPath,GpuStatus{state,"Ожидание"}.encode());
        module->save();
        module->save();
        require(ac->isEnabled() && balanced->currentData().toInt()==1500 && module->needsSave() &&
                note->text().contains("недоступно") && readText("requests")==requests,
                "Blocked save asked for credentials or lost draft");
    }
    balanced->setCurrentIndex(balanced->findData(1850));
    atomicFile(statusPath,GpuStatus{GpuState::conflict,"Profile changed"}.encode());
    page->hide();
    page->show();
    require(until([&]{return recover->isVisible();}) && !trial->isEnabled(),"Missing conflict");
    require(status->text()=="Profile changed" && reset->isEnabled(),"Status protocol leaked into the UI");
    balanced->setCurrentIndex(balanced->findData(1500));
    require(!recover->isEnabled() && module->needsSave(),"Recovery can discard a draft");
    balanced->setCurrentIndex(balanced->findData(1850));
    require(recover->isEnabled() && recover->text()=="Перечитать профиль","Stale view");
    recover->click();
    require(!module->needsSave() && readText("requests")==requests &&
            balanced->currentData().toInt()==1300 && recover->text()=="Применить профиль","Reload wrote settings");
    atomicFile("deny","1");
    recover->click();
    require(until([&]{return recover->isEnabled();}) && note->text().contains("Отказ службы"),"No way to retry");
    fs::remove("deny");
    recover->click();
    recover->click();
    require(until([&]{return recover->isHidden() && trial->isEnabled();}) &&
            !module->needsSave() && config()==newer && readText("requests")==requests+"SS","Explicit reapply failed");
    logging=page->findChild<QCheckBox *>("logging");
    const auto previous=readText("requests");
    for (bool on:{false,true}) {
        logging->click();
        require(module->needsSave() && logging->isChecked()==on,"Logging draft missing");
        px13::diagnosticsAt("gpu-logging",on);
        module->save(); // Before the marker notification reaches this editor.
        require(!module->needsSave() && ac->isEnabled() && readText("requests")==previous,
                "Identical external change requested another authorization");
    }
    logging->click();
    px13::diagnosticsAt("gpu-logging",false);
    logging->click();
    require(logging->isChecked() && module->needsSave(),"Undo compared against stale logging state");
    apply();
    require(!module->needsSave() && px13::enabledAt("gpu-logging") && readText("requests")==previous+"L",
            "Logging change was not committed independently");
    atomicFile(statusPath,GpuStatus{GpuState::recovering,"Очистка лимита"}.encode());
    logging->click();
    apply();
    require(!module->needsSave() && readText("requests")==previous+"LL","Recovery blocked logging alone");
    balanced->setCurrentIndex(balanced->findData(1650));
    module->save();
    require(module->needsSave() && ac->isEnabled(),"Recovery lost a draft");
    atomicFile(statusPath,GpuStatus{GpuState::ready,"Готово"}.encode());
    apply();
    require(!module->needsSave() && config().mains.caps[1]==1650 && readText("requests")==previous+"LLS",
            "Could not retry after recovery");
    auto *dc=page->findChild<QCheckBox *>("batteryEnabled");
    require(dc && dc->isChecked() && ac->isChecked(),"Expected two active columns");
    balanced->setCurrentIndex(balanced->findData(1500));
    const auto beforeRestore=config();
    for (auto fail:{"cancel","deny","skip-write"}) {
        atomicFile(fail,"1");
        require(until([&]{return reset->isEnabled();}),"Restore unavailable");
        reset->click();
        require(!ac->isEnabled() && ac->isChecked() && balanced->currentData().toInt()==1500,
                "Restore replaced a draft before confirmation");
        require(until([&]{return ac->isEnabled();}) && dc->isChecked() && ac->isChecked() &&
                balanced->currentData().toInt()==1500 && module->needsSave() && config()==beforeRestore,
                "Failed restore lost a draft");
        fs::remove(fail);
    }
    apply();
    require(config().mains.caps[1]==1500 && config().mains.enabled,"Cancelled restore leaked into Apply");
    balanced->setCurrentIndex(balanced->findData(1300));
    require(until([&]{return reset->isEnabled();}),"Restore still unavailable");
    reset->click();
    require(until([&]{return ac->isEnabled();}) && !dc->isChecked() && !ac->isChecked() &&
            !module->needsSave() && balanced->currentData().toInt()==1500 &&
            !config().mains.enabled && !config().battery.enabled && config().mains.caps[1]==1500,
            "Confirmed restore failed to keep saved limits");
    delete module;
    std::cout<<"PASS KCM apply, rejection, readback, duplicate requests, reopen and conflict recovery\n";
}
