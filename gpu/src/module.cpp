// SPDX-License-Identifier: GPL-2.0-or-later
#include "device.h"
#include <KCModule>
#include <KPluginFactory>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QEvent>
#include <QElapsedTimer>

using namespace px;
class GpuModule final : public KCModule {
    Q_OBJECT
    Config saved,draft;
    QCheckBox *enabled,*manual;
    QComboBox *limits[3];
    QSpinBox *freq;
    QSlider *slider;
    QPushButton *trial;
    QLabel *status,*note,*stats;
    QWidget *panel;
    QTimer ticker;
    bool updating=false,busy=false;
#ifdef PX13_LOCAL
    QElapsedTimer clock;
    fs::path file;
    int preview=0;
#else
    Device device;
#endif
    void dirty() {
        if (updating) return;
        draft.enabled=enabled->isChecked();
        for (int i=0;i<3;i++) {
            draft.caps[i]=limits[i]->currentData().toInt();
            limits[i]->setEnabled(draft.enabled && !manual->isChecked());
        }
        draft.manual=manual->isChecked() ? freq->value() : 0;
        manual->setEnabled(draft.enabled);
        setNeedsSave(draft!=saved);
        setRepresentsDefaults(draft==Config{});
    }
    void showConfig(Config c) {
        updating=true;
        enabled->setChecked(c.enabled);
        for (int i=0;i<3;i++) limits[i]->setCurrentIndex(limits[i]->findData(c.caps[i]));
        manual->setChecked(c.manual);
        freq->setValue(c.manual ? c.manual : 1900);
        updating=false;
        dirty();
    }
    void monitor() {
#ifndef PX13_LOCAL
        if (!widget()->isVisible() && !ticker.isActive()) return;
#endif
#ifdef PX13_LOCAL
        if (preview && clock.elapsed()>=60000) preview=0;
        int cap=target(saved,{true,1,true},preview);
        status->setText(QString("Имитация · Сбалансированный · %1").arg(
            cap ? QString("%1 МГц").arg(cap) : "Авто"));
        stats->setText(preview ? QString("Проба · осталось %1 с").arg(60-clock.elapsed()/1000)
                               : "Локальный режим · обращения к GPU отключены");
#else
        try {status->setText(QString::fromStdString(readText("/run/px13-gpu/status")));}
        catch (...) {status->setText("Служба PX13 GPU недоступна");}
        trial->setEnabled(false);
        try {
            bool online=device.online();
            auto p=device.gpu();
            trial->setEnabled(online && !busy);
            auto metric=[](const fs::path &path,double scale) -> QString {
                try {return QString::number(std::stod(readText(path))/scale,'f',0);}
                catch (...) {return "—";}
            };
            QString current="—",temp="—",ceiling="—";
            for (const auto &sensor:fs::directory_iterator(p/"hwmon")) {
                current=metric(sensor.path()/"freq1_input",1e6);
                temp=metric(sensor.path()/"temp1_input",1000);
            }
            try {ceiling=QString::number(device.state().high);} catch (...) {}
            stats->setText(QString("%1   ·   %2 / %3 МГц   ·   Загрузка %4%   ·   %5 °C")
                .arg(online ? "От сети" : "Батарея",current,ceiling,metric(p/"gpu_busy_percent",1),temp));
        } catch (const std::exception &e) {stats->setText(QString::fromUtf8(e.what()));}
#endif
    }
    void apply(bool temporary) {
        if (busy) return;
        auto pending=draft;
        const int cap=freq->value();
#ifdef PX13_LOCAL
        try {
            if (temporary) {preview=cap; clock.start();}
            else {
                atomicFile(file,encode(pending));
                saved=pending;
                preview=0;
            }
            note->setText(temporary ? "Проба на макете" : "Сохранено внутри проекта");
        } catch (const std::exception &e) {note->setText(QString::fromUtf8(e.what()));}
        dirty();
        monitor();
#else
        auto *proc=new QProcess(QCoreApplication::instance());
        busy=true;
        panel->setEnabled(false);
        note->setText("Ожидание подтверждения прав администратора…");
        auto finish=[this,temporary,pending](bool ok,QString error) {
            busy=false;
            panel->setEnabled(true);
            if (ok && !temporary) saved=pending;
            note->setText(ok ? (temporary ? "Проба запущена на 60 секунд" : "Настройки сохранены")
                             : (error.isEmpty() ? "Изменения не подтверждены" : error));
            dirty();
            monitor();
        };
        connect(proc,&QProcess::errorOccurred,this,[finish,proc](auto err) {
            if (err==QProcess::FailedToStart) {
                finish(false,"Не удалось запустить pkexec");
                proc->deleteLater();
            }
        });
        connect(proc,&QProcess::finished,this,[finish,proc](int code,QProcess::ExitStatus exit) {
            finish(code==0 && exit==QProcess::NormalExit,
                   QString::fromUtf8(proc->readAllStandardError()).trimmed().left(300));
        });
        connect(proc,&QProcess::finished,proc,&QObject::deleteLater);
        proc->start("/usr/bin/pkexec",{"/usr/libexec/px13-gpud","--request",
            temporary ? "trial" : "save",temporary ? QString::number(cap) : QString::fromStdString(encode(pending)).trimmed()});
#endif
    }
public:
    GpuModule(QObject *parent,const KPluginMetaData &data) : KCModule(parent,data) {
#ifdef PX13_LOCAL
        file=QFileInfo(data.fileName()).dir().absoluteFilePath("gpu-local.conf").toStdString();
#endif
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
        status=label("Ожидание данных…");
        panel=new QWidget;
        auto *layout=new QVBoxLayout(panel);
        layout->setSpacing(12);
        enabled=new QCheckBox("Управлять частотой GPU при питании от сети");
        enabled->setObjectName("enabled");
        layout->addWidget(enabled,0,Qt::AlignHCenter);
        auto *form=new QFormLayout;
        form->setFormAlignment(Qt::AlignHCenter);
        const char *names[]={"Энергосбережение","Сбалансированный","Производительность"};
        for (int i=0;i<3;i++) {
            auto *box=limits[i]=new QComboBox;
            box->setObjectName(QString("profile%1").arg(i));
            box->addItem("Авто",0);
            for (int n=600;n<2900;n+=50) box->addItem(QString("%1 МГц").arg(n),n);
            form->addRow(names[i],box);
            connect(box,&QComboBox::currentIndexChanged,this,&GpuModule::dirty);
        }
        layout->addLayout(form);
        manual=new QCheckBox("Один предел для всех профилей");
        manual->setObjectName("manual");
        layout->addWidget(manual,0,Qt::AlignHCenter);
        auto *row=new QHBoxLayout;
        slider=new QSlider(Qt::Horizontal);
        slider->setRange(12,57);
        slider->setMinimumWidth(200);
        slider->setAccessibleName("Верхняя граница частоты с шагом 50 МГц");
        freq=new QSpinBox;
        freq->setRange(600,2850);
        freq->setSingleStep(50);
        freq->setSuffix(" МГц");
        freq->setKeyboardTracking(false);
        row->addStretch();
        row->addWidget(slider);
        row->addWidget(freq);
        row->addStretch();
        layout->addLayout(row);
        auto *buttons=new QHBoxLayout;
        trial=new QPushButton("Проба на 60 секунд");
        auto *reset=new QPushButton("Вернуть штатное управление");
        trial->setObjectName("trial");
        reset->setObjectName("reset");
        buttons->addStretch();
        buttons->addWidget(trial);
        buttons->addWidget(reset);
        buttons->addStretch();
        layout->addLayout(buttons);
        outer->addWidget(panel);
        label("На батарее частотой управляет AMD. «Авто» снимает ограничение PX13. Проба временно использует значение ползунка.");
        note=label("");
        note->setMinimumHeight(note->fontMetrics().lineSpacing()*2);
        outer->addStretch();
        connect(enabled,&QCheckBox::toggled,this,&GpuModule::dirty);
        connect(manual,&QCheckBox::toggled,this,&GpuModule::dirty);
        connect(slider,&QSlider::valueChanged,this,[this](int n){freq->setValue(n*50);});
        connect(freq,&QSpinBox::valueChanged,this,[this](int n){
            int ticks=(n+25)/50;
            freq->setValue(ticks*50);
            slider->setValue(ticks);
            dirty();
        });
        connect(trial,&QPushButton::clicked,this,[this]{apply(true);});
        connect(reset,&QPushButton::clicked,this,[this]{
            auto next=saved;
            next.enabled=false;
            showConfig(next);
            apply(false);
        });
        connect(&ticker,&QTimer::timeout,this,&GpuModule::monitor);
        widget()->installEventFilter(this);
        load();
#ifdef PX13_LOCAL
        monitor();
#endif
    }
    bool eventFilter(QObject *obj,QEvent *event) override {
        if (obj==widget()) {
            if (event->type()==QEvent::Show) {ticker.start(1500); monitor();}
            if (event->type()==QEvent::Hide) ticker.stop();
        }
        return KCModule::eventFilter(obj,event);
    }
    void defaults() override {if (!busy) showConfig({});}
    void save() override {apply(false);}
    void load() override {
        if (busy) return;
        try {
#ifdef PX13_LOCAL
            saved=fs::exists(file) ? decode(readText(file)) : Config{};
#else
            saved=config();
#endif
        } catch (const std::exception &e) {note->setText(QString::fromUtf8(e.what()));}
        showConfig(saved);
    }
};
K_PLUGIN_CLASS_WITH_JSON(GpuModule,"metadata.json")
#include "module.moc"
