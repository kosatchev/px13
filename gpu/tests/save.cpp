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
    if (fs::exists("deny")) {std::cerr<<"Отказ службы";return 1;}
    if (fs::exists("skip-write")) return 0;
    try {
        auto next=logOnly ? Config{} : checkedSave(argv[4]);
        if (both || logOnly) px13::diagnosticsAt("gpu-logging",px13::loggingMode(arg));
        if (!logOnly) atomicFile(configFile,encode(next));
    } catch (const std::exception &e) {std::cerr<<e.what(); return 1;}
    return 0;
}

int main(int argc,char **argv) {
    if (argc==5 || argc==4) return request(argc,argv);
    QApplication app(argc,argv);
    if (argc!=2) return 2;
    QTemporaryDir tmp;
    require(tmp.isValid() && QDir::setCurrent(tmp.path()),"Test directory");
    const KPluginMetaData meta(QString::fromLocal8Bit(argv[1]));
    QWidget parent;
    auto open=[&] {
        auto *m=KPluginFactory::instantiatePlugin<KCModule>(meta,&parent).plugin;
        require(m && !m->needsSave(),"Expected clean module");
        return m;
    };
    auto *module=open();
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
        QElapsedTimer clock;
        clock.start();
        while (!ac->isEnabled() && clock.elapsed()<3000) {
            app.processEvents();
            QThread::msleep(5);
        }
        require(ac->isEnabled(),"Request did not finish");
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
    module=open();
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
    std::cout<<"PASS KCM apply, rejection, readback, duplicate requests and reopen\n";
}
