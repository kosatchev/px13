#include "device.h"
#include <QApplication>
#include <KPluginFactory>
#include <KCModule>
#include <QCheckBox>
#include <QPushButton>
#include <QTemporaryDir>
#include <QFile>
#include <QLabel>
#include <QDir>
#define CHECK(x) do { if(!(x)) qFatal("Line %d",__LINE__); } while(false)

int main(int argc,char **argv) {
    QApplication app(argc,argv);
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    auto file=tmp.filePath("battery-local.conf").toStdString();
    auto plugin=tmp.filePath("kcm_px13_battery.so");
    CHECK(QFile::copy(argv[1],plugin));
    auto meta=KPluginMetaData(plugin);
    CHECK(meta.value("X-KDE-System-Settings-Parent-Category")=="px13");
    QWidget parent;
    auto *m=KPluginFactory::instantiatePlugin<KCModule>(meta,&parent).plugin;
    CHECK(m);
    auto *page=m->widget();
    auto *on=page->findChild<QCheckBox*>("enabled");
    auto *limit=page->findChild<QPushButton*>("limit85");
    auto *full=page->findChild<QPushButton*>("full");
    auto *back=page->findChild<QPushButton*>("restore");
    auto *text=page->findChild<QLabel*>("threshold");
    CHECK(on && limit && full && back && text);
    CHECK(!on->isChecked() && !limit->isEnabled() && !m->needsSave());
    parent.resize(600,440);
    parent.show();
    page->resize(600,440);
    page->show();
    app.processEvents();
    on->click();
    CHECK(m->needsSave() && !full->isEnabled() && !battery::fs::exists(file));
    m->save();
    CHECK(text->text().endsWith("80%") && !m->needsSave());
    app.processEvents();
    if (argc==3) CHECK(page->grab().save(argv[2]));
    full->click();
    CHECK(text->text().endsWith("100%") && battery::readLine(file)=="on 80");
    m->load();
    CHECK(text->text().endsWith("100%") && back->isEnabled());
    back->click();
    CHECK(text->text().endsWith("80%"));
    limit->click();
    m->save();
    CHECK(text->text().endsWith("85%") && battery::readLine(file)=="on 85");
    on->click();
    m->save();
    CHECK(text->text().endsWith("85%") && battery::readLine(file)=="off 85");
    full->click();
    CHECK(text->text().endsWith("100%") && battery::readLine(file)=="off 85");
    m->defaults();
    CHECK(m->representsDefaults());
}
