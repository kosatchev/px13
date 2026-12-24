#include <QComboBox>
#include <QCheckBox>
#include <QLabel>
#include <QSlider>
#include <QTabWidget>
#include <KPluginFactory>
#include <KCModule>
#include <QApplication>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QFile>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir tmp;
    if (!tmp.isValid()) return 1;
    qputenv("PX13_DIAL_CONFIG", tmp.filePath("dialrc").toUtf8());
    QWidget parent;
    KPluginMetaData meta(QString::fromLocal8Bit(argv[1]));
    if (meta.value("X-KDE-System-Settings-Parent-Category") != "px13") return 2;
    auto module = KPluginFactory::instantiatePlugin<KCModule>(meta, &parent).plugin;
    if (!module) return 3;
    auto *page = module->widget();
    parent.resize(630,620);
    parent.show();
    app.processEvents();
    auto *tabs=page->findChild<QTabWidget *>();
    if (!tabs || tabs->count()!=4 || tabs->tabText(0)!="Включение") return 12;
    if (argc == 3) {
        for (int i=0;i<tabs->count();++i) {
            tabs->setCurrentIndex(i);
            app.processEvents();
            if (!page->grab().save(QString::fromLocal8Bit(argv[2]).arg(i))) return 13;
        }
        tabs->setCurrentIndex(0);
    }
    auto boxes = page->findChildren<QSpinBox *>();
    if (boxes.size() != 10 || module->needsSave()) return 4;
    auto *activation=page->findChild<QComboBox *>("activation");
    auto *delay=page->findChild<QSpinBox *>("activationMs");
    auto *exitDelay=page->findChild<QSpinBox *>("exitHoldMs");
    if (!activation || !delay || !exitDelay || activation->currentIndex()!=0 ||
        delay->value()!=1000 || delay->minimum()!=100 || delay->maximum()!=5000) return 32;
    QSpinBox *step = nullptr;
    for (auto *box : boxes) if (box->suffix() == "°") step = box;
    if (!step || step->value()!=45) return 5;
    auto *slider=page->findChild<QSlider *>();
    auto *light=page->findChild<QCheckBox *>("light");
    auto *enabled=page->findChild<QCheckBox *>("enabled");
    auto *login=page->findChild<QCheckBox *>("autoStart");
    if (!enabled || !login || enabled->isChecked() || login->isEnabled()) return 14;
    auto *status=page->findChild<QLabel *>("dialStatus");
    if (!status || !status->text().contains("DialPad выключен")) return 37;
    auto *logging=page->findChild<QCheckBox *>("logging");
    if (!logging || logging->isChecked()) return 20;
    logging->click();
    if (!logging->isChecked() || !module->needsSave()) return 21;
    logging->click();
    if (logging->isChecked() || module->needsSave()) return 22;
    const auto marker=tmp.filePath("dialrc.logging");
    logging->click();
    if (QFile::exists(marker)) return 28;
    module->load();
    if (logging->isChecked() || module->needsSave()) return 29;
    logging->click();
    module->save();
    if (!QFile::exists(marker) || QFile::exists(tmp.filePath("dialrc")) || module->needsSave()) return 30;
    module->defaults();
    if (logging->isChecked() || !module->needsSave() || !QFile::exists(marker)) return 31;
    enabled->setChecked(true);
    if (!status->text().contains("Применить") || !status->text().contains("включить DialPad")) return 38;
    activation->setCurrentIndex(1);
    delay->setValue(350);
    if (exitDelay->value()!=1000) return 33;
    if (argc==3) {
        app.processEvents();
        if (!page->grab().save(QString::fromLocal8Bit(argv[2]).arg("swipe"))) return 36;
    }
    if (!login->isEnabled() || !module->needsSave()) return 15;
    login->setChecked(true);
    auto *tap=page->findChild<QComboBox *>("longTap");
    auto *shortTap=page->findChild<QComboBox *>("tap");
    auto *exitArea=page->findChild<QComboBox *>("exitArea");
    if (!exitArea || !shortTap || exitArea->count()!=4 || exitArea->currentIndex()!=0 ||
        exitArea->currentText()!="Выключать жестом" || !shortTap->isEnabled()) return 23;
    const auto oldAction=shortTap->currentIndex();
    exitArea->setCurrentIndex(1);
    if (!shortTap->isEnabled() || exitArea->currentData().toInt()!=0) return 24;
    exitArea->setCurrentIndex(2);
    if (!shortTap->isEnabled() || exitArea->currentData().toInt()!=1) return 42;
    exitArea->setCurrentIndex(3);
    if (shortTap->isEnabled() || !tap || !tap->isEnabled()) return 25;
    if (!slider || !light || !tap || !light->isChecked() || tap->currentIndex()!=0) return 10;
    slider->setValue(155);
    if (step->value()!=30) return 11;
    light->setChecked(false);
    tap->setCurrentIndex(4);
    if (!module->needsSave()) return 6;
    module->save();
    if (module->needsSave() || QFile::exists(marker)) return 7;
    if (!status->text().contains("Устройство не используется")) return 39;
    module->defaults();
    if (!status->text().contains("выключить DialPad")) return 40;
    if (activation->currentIndex()!=0 || delay->value()!=1000) return 34;
    if (exitArea->currentIndex()!=0 || !shortTap->isEnabled()) return 26;
    if (enabled->isChecked() || login->isChecked()) return 16;
    if (!module->needsSave() || step->value()!=45 || !light->isChecked() || tap->currentIndex()!=0) return 8;
    module->load();
    if (activation->currentIndex()!=1 || delay->value()!=350 || exitDelay->value()!=1000) return 35;
    if (exitArea->currentIndex()!=3 || shortTap->isEnabled() || shortTap->currentIndex()!=oldAction) return 27;
    if (!enabled->isChecked() || !login->isChecked()) return 17;
    if (module->needsSave() || step->value()!=30 || light->isChecked() || tap->currentIndex()!=4) return 9;
    exitArea->setCurrentIndex(0);
    module->save();
    module->load();
    if (exitArea->currentIndex()!=0 || !shortTap->isEnabled() || module->needsSave()) return 43;
    enabled->setChecked(false);
    module->save();
    module->load();
    if (!login->isChecked() || login->isEnabled() || enabled->isChecked() ||
        !status->text().contains("DialPad выключен") || module->needsSave()) return 41;
}
