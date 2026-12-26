#include <QComboBox>
#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QKeySequenceEdit>
#include <QListWidget>
#include <QPushButton>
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
    if (!tabs || tabs->count()!=7 || tabs->tabText(0)!="Включение" || tabs->tabText(2)!="Меню") return 12;
    if (argc == 3) {
        for (int i=0;i<tabs->count();++i) {
            tabs->setCurrentIndex(i);
            app.processEvents();
            if (!page->grab().save(QString::fromLocal8Bit(argv[2]).arg(i))) return 13;
        }
        tabs->setCurrentIndex(0);
    }
    auto boxes = page->findChildren<QSpinBox *>();
    if (boxes.size() != 11 || module->needsSave()) return 4;
    auto *radial=page->findChild<QCheckBox *>("radialMenu");
    if (!radial || radial->isChecked()) return 44;
    radial->click();
    if (!module->needsSave()) return 45;
    if (argc==3) {
        tabs->setCurrentIndex(2);
        app.processEvents();
        if (!page->grab().save(QString::fromLocal8Bit(argv[2]).arg("radial"))) return 46;
        tabs->setCurrentIndex(0);
    }
    module->load();
    if (radial->isChecked() || module->needsSave()) return 47;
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
    // A v0.3.7 file has no menu keys. Switching back must restore its bindings.
    QFile old(tmp.filePath("dialrc"));
    if (!old.open(QFile::WriteOnly|QFile::Truncate)) return 48;
    old.write("[DialPad]\nExitTapArea=anywhere\nSwipeToActivate=true\nActivationMs=350\n"
              "ExitHoldMs=1000\nLongTap=play\nTap=mute\nClockwise=next\n");
    old.close();
    module->load();
    auto *groups=page->findChild<QCheckBox *>("menuGroups");
    auto *list=page->findChild<QListWidget *>("menuOrder");
    auto *lower=page->findChild<QPushButton *>("menuDown");
    auto *hint=page->findChild<QLabel *>("dialHint");
    if (!groups || !list || !lower || !hint || radial->isChecked() || tap->currentIndex()!=4 ||
        activation->currentIndex()!=1 || module->needsSave()) return 49;
    radial->click();
    if (tap->isEnabled() || !hint->text().contains("Воспроизведение")) return 50;
    lower->click();
    groups->click();
    if (list->item(0)->data(Qt::UserRole).toInt()!=1) return 51;
    module->load();
    if (list->item(0)->data(Qt::UserRole).toInt()!=0 || groups->isChecked() || module->needsSave()) return 52;
    radial->click();
    groups->click();
    lower->click();
    module->save();
    module->defaults();
    if (!module->needsSave() || radial->isChecked() || groups->isChecked()) return 53;
    module->load();
    if (!radial->isChecked() || !groups->isChecked() || list->item(0)->data(Qt::UserRole).toInt()!=1 ||
        module->needsSave()) return 54;
    radial->click();
    module->save();
    module->load();
    if (!tap->isEnabled() || tap->currentIndex()!=4 || shortTap->currentIndex()!=3 ||
        page->findChild<QComboBox *>("clockwise")->currentIndex()!=5) return 55;
    auto *cw=page->findChild<QComboBox *>("clockwise");
    auto *editor=page->findChild<QKeySequenceEdit *>("clockwiseKeys");
    auto *note=page->findChild<QLabel *>("shortcutNote");
    if (!editor || !note || editor->maximumSequenceLength()!=1) return 56;
    cw->setCurrentText("Сочетание клавиш");
    if (editor->isHidden() || !hint->text().contains("комбинацию")) return 57;
    editor->setKeySequence(QKeySequence("Ctrl+Shift+Z"));
    module->save();
    module->defaults();
    if (!editor->keySequence().isEmpty()) return 58;
    module->load();
    if (module->needsSave() || editor->keySequence()!=QKeySequence("Ctrl+Shift+Z")) return 59;
    shortTap->setCurrentText("Сочетание клавиш");
    if (!note->text().contains("выходом")) return 60;
    module->load();
    if (argc==3) {
        tabs->setCurrentIndex(1);
        app.processEvents();
        if (!page->grab().save(QString::fromLocal8Bit(argv[2]).arg("keys"))) return 61;
    }
    module->defaults();
    auto *acceleration=page->findChild<QComboBox *>("acceleration");
    if (!acceleration || acceleration->currentIndex()!=0 || acceleration->count()!=4) return 66;
    acceleration->setCurrentIndex(3);
    module->save();
    module->load();
    if (acceleration->currentIndex()!=3 || module->needsSave()) return 67;
    module->defaults();
    auto *profile=page->findChild<QComboBox *>("profile");
    auto *action=page->findChild<QComboBox *>("clockwise");
    page->findChild<QLineEdit *>("appId")->setText("Firefox.desktop");
    page->findChild<QPushButton *>("addProfile")->click();
    if (profile->currentText()!="firefox" || !module->needsSave()) return 62;
    action->setCurrentText("Прокрутить вниз");
    profile->setCurrentIndex(0);
    if (action->currentText()!="Громче") return 63;
    module->save();
    module->load();
    profile->setCurrentIndex(1);
    if (action->currentText()!="Прокрутить вниз" || module->needsSave()) return 64;
    action->setCurrentText("Сочетание клавиш");
    editor->setKeySequence(QKeySequence("A"));
    action->setCurrentText("Громче");
    if (hint->text().contains("остальных профилях")) return 68;
    module->save();
    module->load();
    profile->setCurrentIndex(1);
    if (module->needsSave() || !editor->keySequence().isEmpty()) return 69;
    page->findChild<QPushButton *>("removeProfile")->click();
    module->save();
    if (profile->count()!=1 || module->needsSave()) return 65;
    auto second=KPluginFactory::instantiatePlugin<KCModule>(meta,&parent).plugin;
    if (!second) return 75;
    auto *other=second->widget()->findChild<QCheckBox *>("radialMenu");
    if (!other) return 76;
    other->click();
    page->findChild<QLineEdit *>("appId")->setText("gimp");
    page->findChild<QPushButton *>("addProfile")->click();
    module->save();
    second->save();
    if (!second->needsSave() || !second->widget()->findChild<QLabel *>("dialHint")->text().contains("Черновик")) return 77;
    second->load();
    if (second->widget()->findChild<QComboBox *>("profile")->count()!=2) return 78;
    QFile broken(tmp.filePath("dialrc"));
    if (!broken.open(QFile::WriteOnly|QFile::Truncate)) return 70;
    broken.write("[DialPad]\nEnabled=true\nApplicationsV1=broken\n");
    broken.close();
    module->load();
    auto *replace=page->findChild<QCheckBox *>("replaceDamagedProfiles");
    if (!replace || replace->isHidden() || replace->isChecked() || module->needsSave()) return 71;
    radial->click();
    module->save();
    if (!module->needsSave() || !broken.open(QFile::ReadOnly) || !broken.readAll().contains("broken")) return 72;
    broken.close();
    module->load();
    replace->click();
    if (!module->needsSave()) return 73;
    module->save();
    module->load();
    if (!replace->isHidden() || module->needsSave()) return 74;
}
