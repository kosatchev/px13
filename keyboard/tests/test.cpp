#include "trial.h"
#include <KCModule>
#include <KPluginFactory>
#include <QApplication>
#include <QListWidget>
#include <QSpinBox>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFile>
#include <QPushButton>
#include <QTemporaryDir>

using namespace keyboard;
#define CHECK(x) do { if (!(x)) qFatal("Line %d: %s",__LINE__,#x); } while(false)

struct Fake {
    int value=85, linuxLevel=1, writes=0;
    int read() const { return value; }
    int level() const { return linuxLevel; }
    void write(int v) { value=v; ++writes; }
};

void testHardwareLogic() {
    int ms=0;
    auto wait=[&](int t){ms=t;};
    auto notify=[]{};
    for (int initial : {0,85,170,255}) {
        for (int n=1;n<=100;++n) {
            Fake d{initial,initial/85};
            CHECK(trial(d,initial,n,wait,[&]{
                CHECK(d.value==(255*n+50)/100);
            })==Restored);
            CHECK(ms==10000 && d.value==initial && d.writes==(codeFor(n)==initial ? 1 : 2));
        }
    }
    Fake d;
    CHECK(trial(d,85,101,wait,notify)==Refused);
    CHECK(trial(d,0,10,wait,notify)==Refused && d.writes==0);
    CHECK(trial(d,85,2,[](int){throw 1;},notify)==Interrupted && d.value==85);
    CHECK(trial(d,85,1,[&](int){d.value=255;d.linuxLevel=3;},notify)==Unverified);
    CHECK(d.value==255);
}

int main(int argc, char **argv) {
    QApplication app(argc,argv);
    testHardwareLogic();
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    QFile conf(tmp.filePath("brightness"));
    qputenv("PX13_KEYBOARD_CONFIG",conf.fileName().toUtf8());
    QWidget parent;
    KPluginMetaData meta(QString::fromLocal8Bit(argv[1]));
    CHECK(meta.value("X-KDE-System-Settings-Parent-Category")=="px13");
    auto *module=KPluginFactory::instantiatePlugin<KCModule>(meta,&parent).plugin;
    CHECK(module);
    auto *page=module->widget();
    auto *list=page->findChild<QListWidget*>();
    auto *box=page->findChild<QSpinBox*>();
    auto *add=page->findChild<QPushButton*>("add");
    auto *remove=page->findChild<QPushButton*>("remove");
    CHECK(list && add && remove && box);
    CHECK(list->count()==5 && box->value()==10);
    CHECK(!module->needsSave() && !conf.exists());
    page->show();
    page->resize(650,600);
    app.processEvents();
    if (argc==3) CHECK(page->grab().save(argv[2]));
    list->setCurrentRow(0);
    CHECK(box->value()==1 && module->needsSave());
    add->click();
    CHECK(list->count()==6 && box->value()==3);
    box->setValue(30);
    CHECK(box->value()==3 && list->count()==6);
    box->setValue(78);
    CHECK(list->currentRow()==5 && !conf.exists());
    module->save();
    CHECK(!module->needsSave() && conf.open(QIODevice::ReadOnly));
    auto data=QJsonDocument::fromJson(conf.readAll()).object();
    CHECK(data.value("selected")==78 && data.value("levels").toArray().size()==6);
    conf.close();
    remove->click();
    CHECK(list->count()==5 && box->value()==30 && module->needsSave());
    module->defaults();
    CHECK(box->value()==10 && list->count()==5 && module->representsDefaults());
    module->load();
    CHECK(box->value()==78 && list->count()==6 && !module->needsSave());
    while (list->count()>1) remove->click();
    CHECK(!remove->isEnabled());
    for (int n=1;n<100;n++) add->click();
    CHECK(!add->isEnabled() && list->count()==100);
    module->save();
    module->load();
    CHECK(list->count()==100);
    CHECK(conf.open(QIODevice::WriteOnly));
    conf.write(R"({"selected":2,"levels":[2,2,500]})");
    conf.close();
    module->load();
    CHECK(box->value()==10 && list->count()==5);
}
