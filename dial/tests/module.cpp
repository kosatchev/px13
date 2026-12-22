#include <KPluginFactory>
#include <KCModule>
#include <QApplication>
#include <QSpinBox>
#include <QTemporaryDir>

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
    page->resize(650,600);
    if (argc == 3) page->grab().save(argv[2]);
    auto boxes = page->findChildren<QSpinBox *>();
    if (boxes.size() != 8 || module->needsSave()) return 4;
    QSpinBox *step = nullptr;
    for (auto *box : boxes) if (box->suffix() == "°") step = box;
    if (!step || step->value()!=45) return 5;
    step->setValue(30);
    if (!module->needsSave()) return 6;
    module->save();
    if (module->needsSave()) return 7;
    module->defaults();
    if (!module->needsSave() || step->value()!=45) return 8;
    module->load();
    if (module->needsSave() || step->value()!=30) return 9;
}
