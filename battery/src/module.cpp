// SPDX-License-Identifier: GPL-2.0-or-later
#include "SettingsModule.h"
#include "PercentEditor.h"
#include "device.h"
#include <KCModule>
#include <KPluginFactory>
#include <QButtonGroup>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QLabel>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QTimer>
#include <QSpinBox>
#include <QSignalBlocker>
#if !defined(PX13_LOCAL) && !defined(PX13_FIXTURE)
#include "powerdevil.h"
#endif
#include <QVBoxLayout>

using namespace battery;

class Gauge final : public QWidget {
    int charge=-1,limit=-1;
public:
    explicit Gauge(QWidget *parent) : QWidget(parent) {
        setMinimumSize(250,40);
        setMaximumWidth(420);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        setAccessibleName("Текущий заряд и порог драйвера");
    }
    void display(int level,int end) {
        charge=level;
        limit=end;
        update();
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QRectF bar(4,10,width()-18,20);
        QColor edge=palette().color(QPalette::WindowText);
        QColor line=edge;
        line.setAlpha(100);
        p.setPen(QPen(line,1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(bar,5,5);
        p.fillRect(QRectF(bar.right()+3,16,4,8),line);
        p.setPen(Qt::NoPen);
        p.setBrush(palette().highlight());
        if (charge>0) {
            auto fill=bar.adjusted(3,3,-3,-3);
            fill.setWidth(fill.width()*charge/100.);
            p.drawRoundedRect(fill,3,3);
        }
        if (limit>=0) {
            qreal x=bar.left()+3+(bar.width()-6)*limit/100.;
            p.setPen(QPen(edge,2));
            p.drawLine(QPointF(x,5),QPointF(x,35));
        }
    }
};

#ifdef PX13_LOCAL
// Only the development plugin uses this backend. Never access system BAT0.
struct Sample {
    fs::path file;
    int current=100;
    bool temporary=false;
    int staged=0;
    int pendingSave() const {return staged;}
    void stageSave(int n) {staged=n;}
    bool preparing=false;
    bool pending() const {return preparing;}
    void prepareFull() {preparing=true;}
    void clearPendingFull() {preparing=false;}
    bool isFull() const {return temporary;}
    void markFull(bool v) {preparing=false;temporary=v;}
    Config load() const { return readConfig(file); }
    void store(Config c) { saveConfig(file,c); }
    void identify() const {}
    int threshold() const {return current;}
    void writeThreshold(int v) {current=v;}
    void settle() const {}
};
#endif

class Q_DECL_HIDDEN BatteryModule final : public px13::SettingsModule {
    Q_OBJECT
#ifdef PX13_LOCAL
    Sample device;
#else
    Device device;
#endif
    // saved authorizes the next write. observed is the latest profile on
    // disk and determines whether the visible draft still needs saving.
    Config saved,draft,observed;
    QCheckBox *enabled;
    QButtonGroup *levels;
    px13::PercentEditor *limit;
    QLabel *capacity,*threshold,*hint,*result;
    QString readError;
    Gauge *gauge;
    QPushButton *full,*restore,*keep;
    QTimer ticker;
    bool valid=true,temporary=false;
    int current=-1;

    bool edited() const { return draft!=observed || limit->editing(); }
    void reconcile(bool follow) {
        if (valid && observed!=saved && !limit->editing() && (follow || draft==observed)) {
            saved=observed;
            setDraft(saved);
        }
    }
    void fieldChanged() {
        // Returning a field to its baseline cancels the edit. Defaults
        // is a separate, explicit choice even when equal to that baseline.
        reconcile(draft==saved);
        refresh();
    }
    void refresh() {
        const bool conflict=valid && observed!=saved;
        keep->setVisible(conflict);
        keep->setEnabled(conflict && !busy());
        bool change=valid && !busy();
        enabled->setEnabled(change && (current>=0 || saved.enabled));
        for (auto *button:levels->buttons()) button->setEnabled(change && draft.enabled && current>=0);
        limit->setEnabled(change && draft.enabled && current>=0);
        const bool ready=change && !edited() && !conflict;
        const ChargeTarget target{saved,temporary};
        full->setVisible(!saved.enabled || saved.limit<100);
        full->setText(saved.enabled ? "100% до перезагрузки" : "Установить 100%");
        full->setEnabled(ready && target.canStartFull(current));
        restore->setVisible(saved.enabled);
        restore->setEnabled(ready && target.canRestore(current));
        if (!valid) hint->setText("Проверьте файл настройки. Автоматическая запись пропущена.");
        else if (conflict)
            hint->setText(QString("Настройки изменились. Сохранено %1%, восстановление %2. "
                                  "Нажмите «Сбросить» для загрузки или «Оставить мой выбор», затем «Применить».")
                          .arg(observed.limit).arg(observed.enabled ? "включено" : "выключено"));
        else if (current<0) hint->setText(readError.isEmpty() ? QString("Порог BAT0 недоступен.") : readError);
        else if (limit->editing()) hint->setText("Введите порог от 50 до 100% и нажмите «Применить».");
        else if (current<50 && draft==saved && saved.enabled)
            hint->setText("Внешний порог ниже 50%. Автоматическое восстановление пропущено. Выберите допустимый порог или верните сохранённый.");
        else if (draft!=saved)
            hint->setText(draft.enabled ? QString("«Применить» установит %1% сейчас, при загрузке и после сна.").arg(draft.limit)
                : "Синхронизация и восстановление отключатся. Чтобы снять текущий порог, установите 100%.");
        else if (!saved.enabled)
            hint->setText("Синхронизация выключена. «Установить 100%» снимает текущее ограничение.");
        else if (temporary)
            hint->setText(QString("Включён режим «100% до перезагрузки». Нажмите «Вернуть порог», чтобы завершить его и сохранить ограничение %1%.").arg(saved.limit));
        else if (saved.limit==100)
            hint->setText(current==100 ? "Постоянный порог 100% применён." :
                "Сохранено 100%. Нажмите «Вернуть порог», чтобы восстановить 100%.");
        else if (current!=saved.limit)
            hint->setText(QString("Сохранено %1%. Текущий порог отличается. Перед временной зарядкой верните порог или задайте новый.").arg(saved.limit));
        else hint->setText("Изменения из KDE сохраняются для следующих загрузок. Кнопка «100% до перезагрузки» действует временно.");
        updateState(edited(),!limit->editing() && draft==Config{});
    }
    // Reading the file records conflicts. Only a value shown to the user
    // or an explicit choice may replace the baseline for the next save.
    bool observeProfile() {
        try {
            const auto latest=device.load();
            if (valid && latest==observed) return false;
            observed=latest;
            valid=true;
            return true;
        } catch (const std::exception &e) {
            valid=false;
            result->setText(QString::fromUtf8(e.what()));
            return false;
        }
    }
    void sample() {
        const bool follow=!edited();
        if (!busy() && observeProfile()) {
            reconcile(follow);
            if (edited()) result->clear();
            else result->setText("Порог обновлён из системных настроек.");
        }
        samplePower();
    }
    void samplePower() {
        int level=-1;
        QString state;
        current=-1;
        temporary=false;
        readError.clear();
#ifdef PX13_LOCAL
        level=67;
        state="Заряжается · имитация";
        temporary=device.isFull();
        current=device.threshold();
#else
        try {
            device.identify();
            level=percent(readLine(bat/"capacity"));
            auto text=readLine(bat/"status");
            state=text=="Charging" ? "Заряжается" : text=="Full" ? "Заряжена" :
                  text=="Discharging" ? "Разряжается" : text=="Not charging" ? "Не заряжается" : "Статус неизвестен";
            temporary=device.isFull();
            current=device.threshold();
        } catch (const std::exception &e) {readError=QString::fromUtf8(e.what());}
#endif
        capacity->setText(level<0 ? "Нет данных BAT0" : QString("%1%  ·  %2").arg(level).arg(state));
        gauge->display(level,current);
        threshold->setText(current<0 ? "Порог драйвера недоступен" :
            QString("Порог драйвера  %1%").arg(current));
        refresh();
    }
    void setDraft(Config c) {
        draft=c;
        enabled->setChecked(c.enabled);
        QSignalBlocker block(limit);
        limit->setValue(c.limit);
        levels->setExclusive(false);
        for (auto *button:levels->buttons()) button->setChecked(levels->id(button)==c.limit);
        levels->setExclusive(true);
    }
    struct Expected {
        Config profile;
        int threshold=-1; // Disabling restoration and logging alone leave BAT0 untouched.
        bool temporary=false;
    };
    void complete(bool ok,Expected expected,QString message,bool logging=false) {
        if (ok) saved=observed=expected.profile;
        if (ok && logging && !journal->confirm()) message="Проверьте настройку журнала.";
        finishOperation();
        sample();
        // The helper's success describes an earlier instant. Even a queued
        // Reset can already have loaded a different profile by this point.
        if (ok) {
            if (!valid) return; // Keep the profile read error.
            if (observed!=expected.profile)
                message="Настройки зарядки изменились после записи. Показаны актуальные значения.";
            else if (expected.threshold>=0) {
                if (current<0) message="Не удалось подтвердить текущий порог BAT0.";
                else if (current!=expected.threshold || temporary!=expected.temporary)
                    message=QString("Режим зарядки изменился после записи. Текущий порог драйвера — %1%.").arg(current);
            }
        }
        result->setText(message);
    }
    void request(QString cmd) {
        const bool logging=cmd=="save" && journal->dirty();
        const bool saving=cmd=="save" && draft!=saved;
        if (busy() || (!valid && (!logging || saving))) return;
        if (logging) cmd=saving ? "save-with-logging" : "diagnostics";
        const Config pending=saving ? draft : saved;
        // Only requests that write BAT0 require a valid live reading.
        // Never silently substitute a new snapshot for the one shown.
        const bool writesThreshold=cmd!="diagnostics" && (!saving || pending.enabled);
        if (cmd!="diagnostics") {
            if (observed!=saved) return;
            try {
                if (device.load()!=saved) {sample();return;}
                if (writesThreshold) {
                    require(current>=0,"Порог BAT0 недоступен. Дождитесь обновления показаний.");
                    device.identify();
                    require(device.threshold()==current,"Порог BAT0 изменился. Проверьте новое значение.");
                }
            } catch (const std::exception &e) {
                sample();
                result->setText(QString::fromUtf8(e.what()));
                return;
            }
        }
        const auto success=cmd=="diagnostics" ? "Настройка журнала сохранена." : saving ? (pending.enabled ? "Порог применён и сохранён." : "Синхронизация и восстановление отключены.")
            : (cmd=="full" ? "Порог изменён на 100%." : "Сохранённый порог применён.");
        const Expected expected{pending,writesThreshold ? (cmd=="full" ? 100 : pending.limit) : -1,
                                cmd=="full" && pending.enabled && pending.limit<100};
        beginOperation();
        refresh();
#ifdef PX13_LOCAL
        try {
            Controller<Sample> control{device};
            if (saving) control.save(pending,saved);
            else if (!logging) control.temporary(cmd=="full",saved);
            if (logging && !journal->saveUser()) throw std::runtime_error("Не удалось сохранить журнал");
            complete(true,expected,QString("Имитация · ")+success);
        } catch (const std::exception &e) {
            complete(false,expected,QString::fromUtf8(e.what()));
        }
#else
        auto *proc=helperProcess([this,expected]{complete(false,expected,"Не удалось запустить pkexec.");});
#ifndef PX13_FIXTURE
        connect(proc,&QProcess::finished,proc,[saving,pending,cmd](int rc,QProcess::ExitStatus exit){
            if (rc!=0 || exit!=QProcess::NormalExit || cmd=="diagnostics" || (saving && !pending.enabled)) return;
            refreshPowerDevil(QDBusConnection::sessionBus());
        });
#endif
        result->setText("Ожидание подтверждения прав администратора…");
        connect(proc,&QProcess::finished,this,[this,expected,success,proc,logging](int rc,QProcess::ExitStatus exit){
            bool ok=rc==0 && exit==QProcess::NormalExit;
            QString msg=QString::fromUtf8(proc->readAllStandardError()).trimmed().left(250);
            if (rc==126 || rc==127) msg="Доступ не предоставлен.";
            if (msg.isEmpty()) msg="Изменение не подтверждено. Проверьте порог драйвера.";
            complete(ok,expected,ok ? QString(success) : msg,logging);
        });
        QStringList args{cmd};
        if (logging) args<<journal->mode();
        if (saving) args<<QString::fromStdString(pending.encode());
        if (cmd!="diagnostics") args<<QString::fromStdString(saved.encode());
        if (writesThreshold) args<<QString::number(current);
#ifdef PX13_FIXTURE
        proc->start(QCoreApplication::applicationDirPath()+"/battery-fixture",args);
#else
        args.prepend("/usr/libexec/px13-battery");
        proc->start("/usr/bin/pkexec",args);
#endif
#endif
    }
public:
    BatteryModule(QObject *parent,const KPluginMetaData &data) : SettingsModule(parent,data) {
#ifdef PX13_LOCAL
        device.file=QFileInfo(data.fileName()).dir().absoluteFilePath("battery-local.conf").toStdString();
        try {auto c=device.load(); if (c.enabled) device.current=c.limit;} catch (...) {}
#endif
        auto *layout=new QVBoxLayout(widget());
        layout->setSpacing(10);
        layout->addStretch();
        auto label=[layout](QString text) {
            auto *l=new QLabel(text);
            l->setTextFormat(Qt::PlainText);
            l->setWordWrap(true);
            l->setAlignment(Qt::AlignCenter);
            layout->addWidget(l);
            return l;
        };
        capacity=label("");
        auto title=capacity->font();
        title.setPointSizeF(title.pointSizeF()*1.5);
        title.setBold(true);
        capacity->setFont(title);
        gauge=new Gauge(widget());
        auto *batteryRow=new QHBoxLayout;
        batteryRow->addStretch(1);
        batteryRow->addWidget(gauge,6);
        batteryRow->addStretch(1);
        layout->addLayout(batteryRow);
        threshold=label("");
        threshold->setObjectName("threshold");
        layout->addSpacing(14);
        enabled=new QCheckBox("Сохранять порог KDE и восстанавливать после загрузки и сна");
        enabled->setObjectName("enabled");
        layout->addWidget(enabled,0,Qt::AlignHCenter);
        auto *row=new QHBoxLayout;
        levels=new QButtonGroup(this);
        row->addStretch();
        for (int n:{80,85,100}) {
            auto *b=new QPushButton(QString("%1%").arg(n));
            b->setObjectName(QString("limit%1").arg(n));
            b->setCheckable(true);
            b->setMinimumWidth(84);
            levels->addButton(b,n);
            row->addWidget(b);
        }
        row->addStretch();
        limit=new px13::PercentEditor(50);
        limit->setObjectName("limit");
        limit->setAccessibleName("Порог зарядки");
        row->insertWidget(row->count()-1,limit);
        layout->addLayout(row);
        hint=label("");
        hint->setMinimumHeight(hint->fontMetrics().lineSpacing()*3);
        auto *actions=new QHBoxLayout;
        actions->addStretch();
        full=new QPushButton;
        full->setObjectName("full");
        restore=new QPushButton("Вернуть порог");
        restore->setObjectName("restore");
        actions->addWidget(full);
        actions->addWidget(restore);
        keep=new QPushButton("Оставить мой выбор");
        keep->setObjectName("keepDraft");
        actions->addWidget(keep);
        actions->addStretch();
        layout->addLayout(actions);
        result=label("");
        result->setObjectName("result");
        result->setMinimumHeight(result->fontMetrics().lineSpacing()*2);
        QString localMarker;
#ifdef PX13_LOCAL
        localMarker=QString::fromStdString((device.file.parent_path()/"diagnostics-local").string());
#elif defined(PX13_FIXTURE)
        localMarker=QDir::current().filePath("config/battery-diagnostics");
#endif
        journal=new px13::JournalPanel("battery","Заряд батареи",true,localMarker);
        layout->addWidget(journal);
        journal->changed=[this]{result->clear();refresh();};
        limit->onEdit(this,[this]{fieldChanged();});
        layout->addStretch();
        connect(enabled,&QCheckBox::clicked,this,[this](bool on){draft.enabled=on;result->clear();fieldChanged();});
        connect(levels,&QButtonGroup::idClicked,limit,&QSpinBox::setValue);
        connect(limit,&QSpinBox::valueChanged,this,[this](int n){
            result->clear();
            setDraft({draft.enabled,n});
            fieldChanged();
        });
        connect(keep,&QPushButton::clicked,this,[this]{
            saved=observed;
            result->clear();
            refresh();
        });
        connect(full,&QPushButton::clicked,this,[this]{request("full");});
        connect(restore,&QPushButton::clicked,this,[this]{request("restore");});
        connect(&ticker,&QTimer::timeout,this,&BatteryModule::sample);
        widget()->installEventFilter(this);
        load();
    }
    bool eventFilter(QObject *obj,QEvent *event) override {
        if (obj==widget()) {
            if (event->type()==QEvent::Show) {sample();ticker.start(5000);}
            if (event->type()==QEvent::Hide) ticker.stop();
        }
        return KCModule::eventFilter(obj,event);
    }
    void readSettings() override {
        result->clear();
        try {saved=observed=device.load();valid=true;}
        catch (const std::exception &e) {valid=false;result->setText(QString::fromUtf8(e.what()));}
        setDraft(saved);
        sample();
    }
    void defaultSettings() override {
        const bool changed=observeProfile();
        // Disabling a focused editor emits editingFinished synchronously.
        // Keep that programmatic focus change inside the Defaults action.
        const QSignalBlocker block(limit);
        if (valid) {
            result->clear();
            setDraft({});
            reconcile(false);
        }
        if (changed) samplePower();
        else refresh();
    }
    void writeSettings() override {
        if (!limit->commitText()) {
            result->setText("Введите порог от 50 до 100%.");
            return;
        }
        if (saved==observed && (draft!=saved || journal->dirty())) request("save");
    }
};
K_PLUGIN_CLASS_WITH_JSON(BatteryModule,"metadata.json")
#include "module.moc"
