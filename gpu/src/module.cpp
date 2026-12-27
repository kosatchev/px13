// SPDX-License-Identifier: GPL-2.0-or-later
#include "SettingsModule.h"
#include "device.h"
#include <KCModule>
#include <KPluginFactory>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QGridLayout>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QThread>
#include <QEvent>

using namespace px;
class Q_DECL_HIDDEN GpuModule final : public px13::SettingsModule {
    Q_OBJECT
    Config saved,draft;
    struct Column {
        QCheckBox *enabled;
        QComboBox *limits[3], *manual;
        void read(Policy &p) const {
            p.enabled=enabled->isChecked();
            p.manual=manual->currentData().toInt();
            manual->setEnabled(p.enabled);
            for (int i=0;i<3;i++) {
                p.caps[i]=limits[i]->currentData().toInt();
                limits[i]->setEnabled(p.enabled && !p.manual);
            }
        }
        void show(const Policy &p) const {
            enabled->setChecked(p.enabled);
            for (int i=0;i<3;i++) limits[i]->setCurrentIndex(limits[i]->findData(p.caps[i]));
            manual->setCurrentIndex(manual->findData(p.manual));
        }
    } mains,battery;
    QSpinBox *freq;
    QSlider *slider;
    QPushButton *trial,*recover,*reset;
    GpuStatus serviceStatus{GpuState::stopped,{}};
    std::optional<Config> fileProfile;
    QLabel *status,*note,*stats;
    QWidget *panel;
    QTimer ticker;
    bool updating=false,trialAC=true;
    QThread telemetry;
    struct Reader : QObject { Device device; };
    Reader *reader=nullptr;
    bool reading=false;
    unsigned generation=0;
    struct Sample {
        GpuStatus status;
        QString stats;
        std::optional<bool> ac;
        std::optional<Config> fileProfile;
    };
    void updateRecovery() {
        const bool conflict=serviceStatus.state==GpuState::conflict;
        reset->setEnabled(!busy() && serviceStatus.canApply());
        recover->setVisible(conflict);
        recover->setEnabled(conflict && !busy() && !needsSave());
        recover->setText(fileProfile==saved ? "Применить профиль" : "Перечитать профиль");
    }
    void dirty() {
        if (updating) return;
        mains.read(draft.mains);
        battery.read(draft.battery);
        updateState(draft!=saved,draft==Config{});
        updateRecovery();
    }
    void showConfig(Config c) {
        updating=true;
        mains.show(c.mains);
        battery.show(c.battery);
        updating=false;
        dirty();
    }
    void source(bool ac) {
        trialAC=ac;
        trial->setText(ac ? "Проба от сети на 60 с" : "Проба от батареи на 60 с");
        trial->setEnabled(!busy() && serviceStatus.canTrial());
    }
    static GpuStatus readStatus() {
        try {return GpuStatus::decode(readText(statusPath));}
        catch (...) {return {GpuState::stopped,"Служба PX13 GPU недоступна"};}
    }
    static Sample sample(Device &device) {
        Sample result;
        result.status=readStatus();
        if (result.status.state==GpuState::conflict) {
            try {result.fileProfile=config();}
            catch (...) {} // Allow an explicit reload to display the read error.
        }
#ifdef PX13_TEST
        Q_UNUSED(device);
        result.stats=QThread::isMainThread() ? "main" : "worker";
        result.ac=false;
#else
        try {
            bool online=device.online();
            auto p=device.gpu();
            result.ac=online;
            auto metric=[](const fs::path &path,double scale) -> QString {
                try {return QString::number(std::stod(readText(path))/scale,'f',0);}
                catch (...) {return "—";}
            };
            QString current="—",temp="—",ceiling="—";
            for (const auto &sensor:fs::directory_iterator(p/"hwmon")) {
                current=metric(sensor.path()/"freq1_input",1e6);
                temp=metric(sensor.path()/"temp1_input",1000);
            }
            try {ceiling=QString::number(Device::stateAt(p).high);} catch (...) {}
            result.stats=QString("%1   ·   %2 / %3 МГц   ·   Загрузка %4%   ·   %5 °C")
                .arg(online ? "От сети" : "Батарея",current,ceiling,metric(p/"gpu_busy_percent",1),temp);
        } catch (const std::exception &e) {result.stats=QString::fromUtf8(e.what());}
#endif
        return result;
    }
    void monitor() {
        if (reading || !ticker.isActive()) return;
        if (!reader) {
            reader=new Reader;
            reader->moveToThread(&telemetry);
            connect(&telemetry,&QThread::finished,reader,&QObject::deleteLater);
            telemetry.start();
        }
        reading=true;
        QMetaObject::invokeMethod(reader,[this,worker=reader,id=generation] {
            auto result=sample(worker->device);
            QMetaObject::invokeMethod(this,[this,id,result] {
                reading=false;
                if (!ticker.isActive()) return;
                if (id!=generation) {monitor();return;}
                serviceStatus=result.status;
                status->setText(QString::fromStdString(serviceStatus.text));
                stats->setText(result.stats);
                fileProfile=result.fileProfile;
                updateRecovery();
                if (result.ac) source(*result.ac);
                else trial->setEnabled(false);
            },Qt::QueuedConnection);
        },Qt::QueuedConnection);
    }
    enum class Action { save, trial, reapply, restore };
    void apply(Action action) {
        if (busy()) return;
        const bool temporary=action==Action::trial;
        const bool logging=action==Action::save && journal->dirty();
        const bool loggingOnly=logging && draft==saved;
        // The global Apply action also works while this page is hidden.
        // Recheck the small status file without probing the GPU itself.
        if (!loggingOnly) {
            const auto latest=readStatus();
            if (!(temporary ? latest.canTrial() : latest.canApply())) {
                ++generation;
                serviceStatus=latest;
                status->setText(QString::fromStdString(latest.text));
                note->setText(temporary ? "Проба сейчас недоступна." :
                    "Применение временно недоступно. Ваши изменения остались в редакторе.");
                trial->setEnabled(false);
                updateRecovery();
                monitor();
                return;
            }
        }
        // The restore action operates on the last saved columns. Leave the
        // editor untouched until the helper and the saved file agree.
        const bool restoring=action==Action::restore;
        auto pending=restoring ? saved : draft;
        if (restoring) pending.mains.enabled=pending.battery.enabled=false;
        const int cap=freq->value();
        beginOperation();
        panel->setEnabled(false);
        note->setText("Ожидание подтверждения прав администратора…");
        auto finish=[this,temporary,restoring,pending,logging,loggingOnly](bool ok,QString error) {
            if (ok && !temporary && !loggingOnly) {
                try {
                    if (decode(readText(configFile))!=pending) {
                        ok=false;
                        error="Записанные параметры отличаются от выбранных. Проверьте настройки.";
                    } else {
                        saved=pending;
                        serviceStatus.state=GpuState::ready;
                        if (restoring) showConfig(saved);
                    }
                } catch (const std::exception &e) {
                    ok=false;
                    error=QString("Не удалось проверить сохранение gpu.conf. %1").arg(QString::fromUtf8(e.what()));
                }
            }
            if (ok && logging && !journal->confirm()) {
                ok=false;
                error="Не удалось подтвердить запись настройки журнала.";
            }
            panel->setEnabled(true);
            finishOperation();
            note->setText(ok ? (temporary ? "Проба запущена на 60 секунд" : "Настройки сохранены")
                             : (temporary ? "Проба не запущена. " : "Сохранение не подтверждено. ") +
                               (error.isEmpty() ? QString("Запрос отклонён.") : error));
            dirty();
            ++generation;
            monitor();
        };
        auto *proc=helperProcess([finish]{finish(false,"Не удалось запустить pkexec");});
        connect(proc,&QProcess::finished,this,[finish,proc](int code,QProcess::ExitStatus exit) {
            finish(code==0 && exit==QProcess::NormalExit,
                   QString::fromUtf8(proc->readAllStandardError()).trimmed().left(300));
        });
#ifdef PX13_TEST
        const QString program=QCoreApplication::applicationFilePath();
#else
        const QString program="/usr/bin/pkexec";
#endif
        QStringList args{"/usr/libexec/px13-gpud"};
        if (loggingOnly) args<<"--logging"<<journal->mode();
        else if (temporary) args<<"--request"<<(trialAC ? "trial" : "trial-battery")<<QString::number(cap);
        else {
            if (logging) args<<"--save-with-logging"<<journal->mode();
            else args<<"--request"<<"save";
            args<<QString::fromStdString(saveRequest(pending,saved));
        }
        proc->start(program,args);
    }
public:
    ~GpuModule() override {
        telemetry.quit();
        telemetry.wait();
    }
    GpuModule(QObject *parent,const KPluginMetaData &data) : SettingsModule(parent,data) {
        auto *outer=new QVBoxLayout(widget());
        outer->setSpacing(12);
        outer->addStretch();
        auto label=[outer](QString text) {
            auto *l=new QLabel(text);
            l->setTextFormat(Qt::PlainText);
            l->setWordWrap(true);
            l->setAlignment(Qt::AlignCenter);
            outer->addWidget(l);
            return l;
        };
        auto *heading=label("Встроенная графика AMD");
        auto font=heading->font();
        font.setBold(true);
        font.setPointSizeF(font.pointSizeF()*1.35);
        heading->setFont(font);
        stats=label("Частота · предел · загрузка · температура");
        stats->setObjectName("metrics");
        status=label("Ожидание данных…");
        status->setObjectName("status");
        note=label("");
        note->setObjectName("result");
        note->setMinimumHeight(note->fontMetrics().lineSpacing()*2);
        panel=new QWidget;
        auto *layout=new QVBoxLayout(panel);
        layout->setSpacing(12);
        recover=new QPushButton;
        recover->setObjectName("recoverProfile");
        layout->addWidget(recover,0,Qt::AlignHCenter);
        connect(recover,&QPushButton::clicked,this,[this]{
            if (busy() || needsSave() || serviceStatus.state!=GpuState::conflict) return;
            // Never authorize values that have not been shown to the user.
            if (fileProfile!=saved) load();
            else apply(Action::reapply);
        });
        const char *names[]={"Энергосбережение","Сбалансированный","Производительность"};
        auto *grid=new QGridLayout;
        grid->setHorizontalSpacing(18);
        grid->setVerticalSpacing(10);
        grid->addWidget(new QLabel("Управление"),0,0);
        for (int i=0;i<3;++i) grid->addWidget(new QLabel(names[i]),i+1,0);
        auto *all=new QLabel("Все профили");
        all->setToolTip("Общий предел заменяет три значения выше только в выбранной колонке");
        grid->addWidget(all,4,0);
        auto column=[&](Column &col,int index,QString id,QString title) {
            col.enabled=new QCheckBox(title);
            col.enabled->setObjectName(id+"Enabled");
            grid->addWidget(col.enabled,0,index);
            connect(col.enabled,&QCheckBox::toggled,this,&GpuModule::dirty);
            auto selector=[&](int row,QString key,QString name) {
                auto *box=new QComboBox;
                box->setObjectName(id+key);
                box->setAccessibleName(title+" · "+name);
                box->addItem(row==4 ? "По профилю" : "Авто",0);
                for (int n=600;n<2900;n+=50) box->addItem(QString("%1 МГц").arg(n),n);
                grid->addWidget(box,row,index);
                connect(box,&QComboBox::currentIndexChanged,this,&GpuModule::dirty);
                return box;
            };
            for (int i=0;i<3;i++)
                col.limits[i]=selector(i+1,QString("Profile%1").arg(i),names[i]);
            col.manual=selector(4,"Manual","Все профили");
            col.manual->setToolTip(all->toolTip());
        };
        column(mains,1,"mains","От сети");
        column(battery,2,"battery","От батареи");
        layout->addLayout(grid);
        layout->setAlignment(grid,Qt::AlignHCenter);
        auto *row=new QHBoxLayout;
        row->addStretch();
        row->addWidget(new QLabel("Пробный предел"));
        slider=new QSlider(Qt::Horizontal);
        slider->setRange(12,57);
        slider->setValue(40);
        slider->setMinimumWidth(170);
        slider->setAccessibleName("Временная верхняя граница с шагом 50 МГц");
        freq=new QSpinBox;
        freq->setRange(600,2850);
        freq->setSingleStep(50);
        freq->setValue(2000);
        freq->setSuffix(" МГц");
        freq->setKeyboardTracking(false);
        row->addWidget(slider);
        row->addWidget(freq);
        row->addStretch();
        layout->addLayout(row);
        auto *buttons=new QHBoxLayout;
        trial=new QPushButton("Проба на 60 секунд");
        trial->setEnabled(false);
        reset=new QPushButton("Вернуть штатное управление");
        trial->setObjectName("trial");
        reset->setObjectName("reset");
        buttons->addStretch();
        buttons->addWidget(trial);
        buttons->addWidget(reset);
        buttons->addStretch();
        layout->addLayout(buttons);
        outer->addWidget(panel);
        label("«Авто» возвращает управление AMD. Проба действует только на текущем питании, даже если его колонка выключена.");
        QString localMarker;
#ifdef PX13_TEST
        localMarker=QDir::current().filePath("gpu-logging");
#endif
        journal=new px13::JournalPanel("gpu","Производительность GPU",true,localMarker);
        outer->addWidget(journal);
        journal->changed=[this]{note->clear();dirty();};
        outer->addStretch();
        connect(slider,&QSlider::valueChanged,this,[this](int n){freq->setValue(n*50);});
        connect(freq,&QSpinBox::valueChanged,this,[this](int n){
            int ticks=(n+25)/50;
            freq->setValue(ticks*50);
            slider->setValue(ticks);
            dirty();
        });
        connect(trial,&QPushButton::clicked,this,[this]{apply(Action::trial);});
        connect(reset,&QPushButton::clicked,this,[this]{apply(Action::restore);});
        connect(&ticker,&QTimer::timeout,this,&GpuModule::monitor);
        widget()->installEventFilter(this);
        load();
    }
    bool eventFilter(QObject *obj,QEvent *event) override {
        if (obj==widget()) {
            if (event->type()==QEvent::Show) {ticker.start(1500); monitor();}
            if (event->type()==QEvent::Hide) {ticker.stop(); ++generation; trial->setEnabled(false);}
        }
        return KCModule::eventFilter(obj,event);
    }
    void defaultSettings() override {showConfig({});}
    void writeSettings() override {if (draft!=saved || journal->dirty()) apply(Action::save);}
    void readSettings() override {
        note->clear();
        try {
            saved=config();
            fileProfile=saved;
        } catch (const std::exception &e) {note->setText(QString::fromUtf8(e.what()));}
        showConfig(saved);
    }
};
K_PLUGIN_CLASS_WITH_JSON(GpuModule,"metadata.json")
#include "module.moc"
