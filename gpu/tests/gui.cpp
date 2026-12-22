#include "device.h"
#include <KCModule>
#include <KPluginFactory>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#define CHECK(x) do { if(!(x)) qFatal("Line %d",__LINE__); } while(false)
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    QTemporaryDir tmp;
    QString plugin=tmp.filePath("kcm_px13_gpu.so");
    CHECK(QFile::copy(argv[1],plugin));
    QWidget parent;
    KPluginMetaData meta(plugin);
    CHECK(meta.value("X-KDE-System-Settings-Parent-Category")=="px13");
    auto *m=KPluginFactory::instantiatePlugin<KCModule>(meta,&parent).plugin;
    CHECK(m);
    auto *page=m->widget();
    auto *on=page->findChild<QCheckBox*>("enabled");
    auto *manual=page->findChild<QCheckBox*>("manual");
    auto *daily=page->findChild<QComboBox*>("profile1");
    auto *freq=page->findChild<QSpinBox*>();
    auto *trial=page->findChild<QPushButton*>("trial");
    auto *reset=page->findChild<QPushButton*>("reset");
    CHECK(on && manual && daily && freq && trial && reset);
    CHECK(!on->isChecked() && !daily->isEnabled() && daily->currentData()==2000);
    page->resize(650,550);
    parent.show();
    page->show();
    app.processEvents();
    on->click();
    CHECK(m->needsSave() && daily->isEnabled());
    if (argc==3) CHECK(page->grab().save(argv[2]));
    daily->setCurrentIndex(daily->findData(1850));
    m->save();
    m->defaults();
    m->load();
    CHECK(!m->needsSave() && daily->currentData()==1850);
    manual->click();
    freq->setValue(1913);
    CHECK(!daily->isEnabled() && freq->value()==1900);
    m->save();
    trial->click();
    auto conf=tmp.filePath("gpu-local.conf").toStdString();
    CHECK(px::decode(px::readText(conf)).manual==1900);
    reset->click();
    CHECK(!px::decode(px::readText(conf)).enabled);
}
