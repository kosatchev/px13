#include "device.h"
#include <QApplication>
#include <KPluginFactory>
#include <KCModule>
#include <QCheckBox>
#include <QPushButton>
#include <QTemporaryDir>
#include <QFile>
#include <QLabel>
#include <QSpinBox>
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
    auto *box=page->findChild<QSpinBox*>("limit");
    CHECK(box);
    auto *limit=page->findChild<QPushButton*>("limit85");
    auto *full=page->findChild<QPushButton*>("full");
    auto *back=page->findChild<QPushButton*>("restore");
    auto *diag=page->findChild<QCheckBox*>("logging");
    auto *text=page->findChild<QLabel*>("threshold");
    CHECK(on && limit && full && back && text);
    CHECK(!on->isChecked() && !limit->isEnabled() && !m->needsSave());
    parent.resize(600,440);
    parent.show();
    page->resize(600,440);
    page->show();
    app.processEvents();
    CHECK(diag && diag->isEnabled() && !diag->isChecked());
    CHECK(diag->text()=="Вести подробный журнал событий");
    diag->click();
    auto marker=tmp.filePath("diagnostics-local");
    CHECK(diag->isChecked() && m->needsSave() && !QFile::exists(marker));
    m->load();
    CHECK(!diag->isChecked() && !m->needsSave());
    diag->click();
    m->save();
    CHECK(!m->needsSave() && QFile::exists(marker) && text->text().endsWith("100%"));
    m->defaults();
    CHECK(!diag->isChecked() && m->needsSave() && QFile::exists(marker));
    m->load();
    CHECK(diag->isChecked() && !m->needsSave());
    CHECK(!on->isChecked() && !battery::fs::exists(file));
    on->click();
    diag->click();
    CHECK(!diag->isChecked() && on->isChecked());
    CHECK(m->needsSave() && !full->isEnabled() && !battery::fs::exists(file));
    m->save();
    CHECK(text->text().endsWith("80%") && !m->needsSave() && !QFile::exists(marker));
    app.processEvents();
    if (argc==3) CHECK(page->grab().save(argv[2]));
    full->click();
    CHECK(text->text().endsWith("100%") && battery::readLine(file)=="on 80");
    m->load();
    CHECK(text->text().endsWith("100%") && back->isEnabled());
    back->click();
    CHECK(text->text().endsWith("80%"));
    // A gap in observation can leave a saved 100% and a live 80%.
    battery::saveConfig(file,{true,100});
    m->load();
    CHECK(box->value()==100 && !m->needsSave() && text->text().endsWith("80%"));
    CHECK(back->isVisible() && back->isEnabled() && !full->isVisible());
    box->setValue(90);
    CHECK(!back->isEnabled());
    m->load();
    back->click();
    CHECK(text->text().endsWith("100%") && battery::readLine(file)=="on 100");
    CHECK(!back->isEnabled() && !m->needsSave());
    limit->click();
    m->save();
    CHECK(text->text().endsWith("85%") && battery::readLine(file)=="on 85");
    // A temporary parse failure must not make an edited form clean.
    auto sample=[&] {page->hide(); page->show(); app.processEvents();};
    box->setValue(83);
    { std::ofstream out(file); out << "on "; }
    sample();
    CHECK(!box->isEnabled() && box->value()==83 && m->needsSave());
    battery::saveConfig(file,{true,85});
    sample();
    CHECK(box->isEnabled() && box->value()==83 && m->needsSave());
    m->load();
    CHECK(box->value()==85 && !m->needsSave());
    { std::ofstream out(file); out << "on "; }
    sample();
    battery::saveConfig(file,{true,84});
    sample();
    CHECK(box->value()==84 && !m->needsSave() && !full->isEnabled() && back->isEnabled());
    back->click();
    CHECK(text->text().endsWith("84%") && full->isEnabled());
    // External sync while the page is hidden. Preserve a local edit on conflict.
    battery::saveConfig(file,{true,78});
    page->hide();
    page->show();
    app.processEvents();
    CHECK(box->value()==78 && !m->needsSave());
    box->setValue(83);
    CHECK(m->needsSave());
    battery::saveConfig(file,{true,82});
    page->hide();
    page->show();
    app.processEvents();
    auto *keep=page->findChild<QPushButton*>("keepDraft");
    CHECK(box->value()==83 && m->needsSave() && keep && keep->isVisible());
    m->save();
    CHECK(battery::readLine(file)=="on 82" && m->needsSave());
    keep->click();
    CHECK(!keep->isVisible() && m->needsSave());
    // An explicit choice is valid only for the version shown.
    battery::saveConfig(file,{true,81});
    m->save();
    CHECK(battery::readLine(file)=="on 81" && keep->isVisible());
    keep->click();
    m->save();
    CHECK(battery::readLine(file)=="on 83");
    for (bool periodic:{false,true}) {
        box->setValue(93);
        battery::saveConfig(file,{false,83});
        if (periodic) sample();
        m->save();
        CHECK(keep->isVisible() && m->needsSave() && box->value()==93);
        CHECK(battery::readLine(file)=="off 83" && text->text().endsWith("83%"));
        m->load();
        CHECK(!m->needsSave() && !on->isChecked() && !keep->isVisible());
        on->click();
        m->save();
        CHECK(!m->needsSave() && battery::readLine(file)=="on 83");
    }
    limit->click();
    m->save();
    CHECK(battery::readLine(file)=="on 85");
    on->click();
    m->save();
    CHECK(text->text().endsWith("85%") && battery::readLine(file)=="off 85");
    full->click();
    CHECK(text->text().endsWith("100%") && battery::readLine(file)=="off 85");
    m->defaults();
    CHECK(m->representsDefaults());
    // An explicit Defaults request must survive subsequent samples even
    // if it matches the original baseline. Only Reset follows the other writer.
    for (bool sampled:{false,true}) for (bool keepMine:{false,true}) {
        battery::saveConfig(file,{});
        m->load();
        on->click();
        box->setValue(93);
        battery::saveConfig(file,{true,85});
        if (sampled) sample();
        if (keepMine) {
            box->setFocus();
            app.processEvents();
            CHECK(box->hasFocus());
        }
        m->defaults();
        sample();
        CHECK(!on->isChecked() && box->value()==80 && m->representsDefaults());
        CHECK(keep->isVisible() && m->needsSave());
        diag->click();
        m->save();
        CHECK(!QFile::exists(marker) && battery::readLine(file)=="on 85");
        diag->click();
        battery::saveConfig(file,{true,87});
        sample();
        CHECK(keep->isVisible() && m->needsSave() && m->representsDefaults());
        if (keepMine) {
            keep->click();
            CHECK(!keep->isVisible() && m->needsSave());
            m->save();
            CHECK(!m->needsSave() && battery::readLine(file)=="off 80");
        } else {
            m->load();
            CHECK(!keep->isVisible() && !m->needsSave() && box->value()==87 && on->isChecked());
        }
    }
    // Reverting an ordinary edit is still a cancellation.
    battery::saveConfig(file,{true,80});
    m->load();
    box->setValue(93);
    battery::saveConfig(file,{true,85});
    sample();
    box->setValue(80);
    CHECK(!keep->isVisible() && box->value()==85 && !m->needsSave());
    // A concurrent writer and Defaults can also converge without a write.
    box->setValue(93);
    battery::saveConfig(file,{});
    sample();
    m->defaults();
    CHECK(m->representsDefaults() && !m->needsSave() && !keep->isVisible());
}
