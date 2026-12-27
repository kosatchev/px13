#include "trial.h"
#include <KCModule>
#include <KPluginFactory>
#include <QApplication>
#include <QListWidget>
#include <QCheckBox>
#include <QSpinBox>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFile>
#include <QKeyEvent>
#include <QDir>
#include <QThread>
#include <QElapsedTimer>
#include <QPushButton>
#include <QProcess>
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
    const bool systemTest=argc==3 && QByteArray(argv[2])=="--mock";
    const auto previous=QDir::currentPath();
    if (systemTest) {
        CHECK(QDir::setCurrent(tmp.path()));
        CHECK(QDir().mkdir("state") && QDir().mkdir("led"));
        for (auto entry:{"px13_steps:factory","brightness:85","max_brightness:255"}) {
            auto parts=QByteArray(entry).split(':');
            QFile f("led/"+parts.first());
            CHECK(f.open(QIODevice::WriteOnly) && f.write(parts.last())==parts.last().size());
        }
    }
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
    auto *custom=page->findChild<QCheckBox *>("custom");
    CHECK(custom && !custom->isChecked() && !add->isEnabled());
    auto *logging=page->findChild<QCheckBox *>("logging");
    CHECK(logging && !logging->isChecked());
    logging->click();
    const auto marker=systemTest ? QString("state/profile.logging") : conf.fileName()+".logging";
    CHECK(logging->isChecked() && module->needsSave() && !QFile::exists(marker));
    module->load();
    CHECK(!logging->isChecked() && !module->needsSave());
    logging->click();
    module->save();
    CHECK(!module->needsSave() && QFile::exists(marker) && !conf.exists() && !QFile::exists("state/profile"));
    module->defaults();
    CHECK(!logging->isChecked() && module->needsSave() && QFile::exists(marker));
    module->load();
    CHECK(logging->isChecked() && !module->needsSave());
    logging->click();
    CHECK(module->needsSave());
    module->save();
    CHECK(!QFile::exists(marker) && !module->needsSave());
    CHECK(list->count()==3 && box->value()==33 && list->item(0)->text()=="33,3%");
    CHECK(!module->needsSave() && !conf.exists());
    page->show();
    page->resize(650,600);
    app.processEvents();
    if (systemTest) {
        auto *trial=page->findChild<QPushButton*>("trial");
        CHECK(trial && trial->isEnabled());
        auto wait=[&] {
            QElapsedTimer timer;
            timer.start();
            while (!trial->isEnabled() && timer.elapsed()<5000) {
                app.processEvents();
                QThread::msleep(5);
            }
            CHECK(trial->isEnabled());
        };
        auto read=[](const QString &path) {
            QFile f(path);
            CHECK(f.open(QIODevice::ReadOnly));
            return f.readAll();
        };
        custom->click();
        logging->click();
        box->setValue(12);
        module->save();
        wait();
        CHECK(!module->needsSave());
        CHECK(read("led/px13_steps")=="12,67,100");
        CHECK(QFile::exists(marker) && logging->isChecked());
        CHECK(read("state/profile")=="12,67,100\n12\n");
        // Force a reset before delivery of the asynchronous completion.
        // No timing or host authorization dialog is needed.
        box->setValue(10);
        module->save();
        CHECK(!trial->isEnabled());
        module->load();
        CHECK(!trial->isEnabled() && !logging->isEnabled());
        module->defaults();
        module->save();
        wait();
        CHECK(!module->needsSave() && box->value()==10);
        CHECK(read("led/px13_steps")=="10,67,100" && logging->isChecked());
        module->save();
        CHECK(trial->isEnabled() && read("led/px13_steps")=="10,67,100");
        box->setValue(12);
        module->save();
        wait();
        CHECK(!module->needsSave());
        // A second editor changes logging before the user commits 42%.
        parent.show();
        box->setFocus();
        app.processEvents();
        box->selectAll();
        for (auto digit:QString("42")) {
            QKeyEvent key(QEvent::KeyPress,digit.unicode(),Qt::NoModifier,QString(digit));
            QApplication::sendEvent(box,&key);
        }
        CHECK(box->hasFocus() && box->value()==12 && box->text()=="42%" && module->needsSave());
        CHECK(QFile::remove(marker));
        QElapsedTimer external;
        external.start();
        while (logging->isChecked() && external.elapsed()<1000) {
            app.processEvents();
            QThread::msleep(5);
        }
        CHECK(!logging->isChecked() && box->hasFocus() && box->text()=="42%" && module->needsSave());
        module->save();
        wait();
        CHECK(!module->needsSave() && read("state/profile")=="42,67,100\n42\n");
        logging->click();
        box->setValue(12);
        module->save();
        wait();
        // A duplicate must block the global Apply shortcut and a click
        // after focus loss, including a pending logging change.
        for (bool blur:{false,true}) {
            add->click();
            CHECK(box->value()==13 && list->count()==4);
            logging->click();
            box->setFocus();
            box->selectAll();
            for (auto digit:QString("67")) {
                QKeyEvent key(QEvent::KeyPress,digit.unicode(),Qt::NoModifier,QString(digit));
                QApplication::sendEvent(box,&key);
            }
            if (blur) box->clearFocus();
            module->save();
            trial->click();
            module->save();
            CHECK(module->needsSave() && trial->isEnabled() && logging->isEnabled());
            CHECK(box->value()==67 && !add->isEnabled() && !list->isEnabled());
            CHECK(read("led/px13_steps")=="12,67,100" && QFile::exists(marker));
            CHECK(read("state/profile")=="12,67,100\n12\n");
            if (!blur) {
                module->load();
                CHECK(!module->needsSave() && list->isEnabled() && add->isEnabled());
                continue;
            }
            box->setValue(14);
            CHECK(list->isEnabled() && add->isEnabled());
            module->save();
            wait();
            CHECK(read("state/profile")=="12,14,67,100\n14\n" && !QFile::exists(marker));
            remove->click();
            list->setCurrentRow(0);
            logging->click();
            module->save();
            wait();
            CHECK(read("state/profile")=="12,67,100\n12\n" && QFile::exists(marker));
        }
        // A second editor added 50% while this page was still open.
        auto replaceFile=[](const char *name,const QByteArray &data) {
            QFile f(name);
            CHECK(f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write(data)==data.size());
        };
        replaceFile("led/px13_steps","12,50,67,100");
        replaceFile("state/profile","12,50,67,100\n12\n");
        list->setCurrentRow(1);
        module->save();
        wait();
        CHECK(module->needsSave() && read("led/px13_steps")=="12,50,67,100");
        CHECK(read("state/profile")=="12,50,67,100\n12\n");
        module->load();
        CHECK(list->count()==4);
        list->setCurrentRow(1);
        remove->click();
        list->setCurrentRow(0);
        module->save();
        wait();
        CHECK(!module->needsSave() && read("state/profile")=="12,67,100\n12\n");
        auto *keep=page->findChild<QPushButton *>("keepSteps");
        CHECK(keep);
        for (int length:{330,331,1024}) {
            replaceFile("state/profile",QByteArray(length,'X'));
            module->load();
            CHECK(keep->isEnabled() && !keep->isHidden());
            keep->click();
            if (length==1024) {
                // A concurrent replacement even with identical size must be rejected.
                replaceFile("state/other",QByteArray(length,'Y'));
                CHECK(QFile::remove("state/profile") && QFile::rename("state/other","state/profile"));
                module->save();
                wait();
                CHECK(module->needsSave() && read("state/profile")==QByteArray(length,'Y'));
                module->load();
                keep->click();
            }
            module->save();
            wait();
            CHECK(!module->needsSave() && read("state/profile").startsWith("12,67,100\n"));
        }
        auto *restore=page->findChild<QPushButton *>("restoreSteps");
        CHECK(restore);
        // Feed identical bytes to the settings page and the boot helper.
        auto checkSelection=[&](const QByteArray &line,bool valid) {
            replaceFile("state/profile","12,67,100\n"+line);
            module->load();
            CHECK(restore->isEnabled()==valid);
            const int rc=QProcess::execute(QCoreApplication::applicationDirPath()+"/control-mock",{"restore"});
            CHECK(rc==(valid ? 0 : 5));
            CHECK(read("led/px13_steps")=="12,67,100");
        };
        for (auto line:{"+12\n"," 12\n","12 \n","00012\n","999\n","0\n","13\n","12\n\n","\n"})
            checkSelection(line,false);
        checkSelection(QByteArray("12\0\n",4),false);
        for (auto line:{"100\n","012\n","67","12\n"}) checkSelection(line,true);
        auto resetDriver=[] {
            QFile f("led/px13_steps");
            CHECK(f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write("factory")==7);
        };
        resetDriver();
        module->load();
        CHECK(restore && restore->isEnabled() && !custom->isChecked() && !module->needsSave());
        logging->click();
        module->save();
        CHECK(read("led/px13_steps")=="factory" && read("state/profile")=="12,67,100\n12\n");
        restore->click();
        CHECK(module->needsSave() && box->value()==12 && read("led/px13_steps")=="factory");
        module->save();
        wait();
        CHECK(read("led/px13_steps")=="12,67,100" && !module->needsSave());
        module->defaults();
        module->load();
        CHECK(box->value()==12);
        trial->click();
        module->load();
        CHECK(!trial->isEnabled() && !logging->isEnabled());
        trial->click();
        wait();
        CHECK(read("led/brightness")=="85" && box->value()==12 && !module->needsSave());
        // The user edited the brightness, a second editor enabled logging
        // during the trial. Only the logging control should be reloaded.
        CHECK(!QFile::exists(marker) && !logging->isChecked());
        box->setValue(10);
        trial->click();
        CHECK(!logging->isEnabled());
        replaceFile("state/profile.logging","");
        wait();
        CHECK(logging->isChecked() && box->value()==10 && module->needsSave());
        box->setValue(12);
        CHECK(!module->needsSave());
        logging->click();
        module->save();
        CHECK(!QFile::exists(marker) && !module->needsSave());
        module->defaults();
        CHECK(!custom->isChecked() && !add->isEnabled());
        resetDriver();
        module->load();
        CHECK(!module->needsSave() && !module->representsDefaults());
        module->defaults();
        CHECK(module->needsSave());
        module->save();
        wait();
        CHECK(read("led/px13_steps")=="factory" && read("state/profile")=="factory\n33\n");
        CHECK(!QFile::exists(marker));
        module->load();
        CHECK(!custom->isChecked() && !module->needsSave());
        CHECK(QDir::setCurrent(previous));
        return 0;
    }
    if (argc==3) CHECK(page->grab().save(argv[2]));
    custom->click();
    box->setValue(1);
    list->setCurrentRow(0);
    CHECK(box->value()==1 && module->needsSave());
    add->click();
    CHECK(list->count()==4 && box->value()==2);
    box->setValue(67);
    CHECK(box->value()==67 && list->currentItem()->text()=="2%" && list->count()==4);
    module->save();
    CHECK(module->needsSave() && !conf.exists());
    box->setValue(78);
    CHECK(list->currentRow()==2 && !conf.exists());
    module->save();
    CHECK(!module->needsSave() && conf.open(QIODevice::ReadOnly));
    auto data=QJsonDocument::fromJson(conf.readAll()).object();
    CHECK(data.value("selected")==78 && data.value("levels").toArray().size()==4);
    conf.close();
    remove->click();
    CHECK(list->count()==3 && box->value()==100 && module->needsSave());
    module->defaults();
    CHECK(box->value()==33 && list->count()==3 && module->representsDefaults());
    module->load();
    CHECK(box->value()==78 && list->count()==4 && !module->needsSave());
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
    CHECK(box->value()==33 && list->count()==3);
}
