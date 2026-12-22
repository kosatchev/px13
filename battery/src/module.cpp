// SPDX-License-Identifier: GPL-2.0-or-later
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
    Config load() const { return readConfig(file); }
    void store(Config c) { saveConfig(file,c); }
    void identify() const {}
    int threshold() const {return current;}
    void writeThreshold(int v) {current=v;}
    void settle() const {}
};
#endif

class BatteryModule final : public KCModule {
    Q_OBJECT
#ifdef PX13_LOCAL
    Sample device;
#else
    Device device;
#endif
    Config saved,draft;
    QCheckBox *enabled;
    QButtonGroup *levels;
    QLabel *capacity,*threshold,*hint,*result;
    Gauge *gauge;
    QPushButton *full,*restore;
    QTimer ticker;
    bool busy=false,valid=true;
    int current=-1;

    void refresh() {
        bool change=valid && !busy;
        enabled->setEnabled(change && (current>=0 || saved.enabled));
        for (auto *button:levels->buttons()) button->setEnabled(change && draft.enabled && current>=0);
        bool ready=change && current>=0 && draft==saved;
        full->setText(saved.enabled && saved.limit<100 ? "100% до перезагрузки" : "Установить 100%");
        full->setEnabled(ready && current!=100);
        restore->setVisible(saved.enabled && saved.limit!=100);
        restore->setEnabled(ready && saved.enabled && current!=saved.limit);
        if (!valid) hint->setText("Проверьте файл настройки. Автоматическая запись пропущена.");
        else if (current<0) hint->setText("Порог BAT0 недоступен. Проверьте поддержку управления зарядкой.");
        else if (draft!=saved)
            hint->setText(draft.enabled ? QString("«Применить» установит %1% сейчас и при загрузке.").arg(draft.limit)
                : "«Применить» отключит восстановление при загрузке. Текущий порог сохранится.");
        else if (!saved.enabled)
            hint->setText("При загрузке PX13 не меняет порог. Кнопка «Установить 100%» снимает ограничение сейчас.");
        else if (current!=saved.limit)
            hint->setText(QString("При следующей загрузке PX13 установит %1%. Можно вернуть порог сейчас.").arg(saved.limit));
        else hint->setText("PX13 применяет выбранный порог один раз при загрузке. Временная полная зарядка не меняет сохранённый порог.");
        setNeedsSave(draft!=saved);
        setRepresentsDefaults(draft==Config{});
    }
    void sample() {
        int level=-1;
        QString state;
        current=-1;
#ifdef PX13_LOCAL
        level=67;
        state="Заряжается · имитация";
        current=device.threshold();
#else
        try {
            device.identify();
            level=percent(readLine(bat/"capacity"));
            auto text=readLine(bat/"status");
            state=text=="Charging" ? "Заряжается" : text=="Full" ? "Заряжена" :
                  text=="Discharging" ? "Разряжается" : text=="Not charging" ? "Не заряжается" : "Статус неизвестен";
            current=device.threshold();
        } catch (const std::exception &) {}
#endif
        capacity->setText(level<0 ? "Нет данных BAT0" : QString("%1%  ·  %2").arg(level).arg(state));
        gauge->display(level,current);
        threshold->setText(current<0 ? "Порог драйвера недоступен" :
            QString("Порог драйвера  %1%").arg(current));
        refresh();
    }
    void showConfig(Config c) {
        draft=c;
        enabled->setChecked(c.enabled);
        levels->button(c.limit)->setChecked(true);
        refresh();
    }
    void complete(bool ok,Config pending,QString message) {
        busy=false;
        if (ok) saved=pending;
        sample();
        result->setText(message);
    }
    void request(QString cmd) {
        if (busy || !valid) return;
        const bool saving=cmd=="save";
        const Config pending=saving ? draft : saved;
        const auto success=saving ? (pending.enabled ? "Порог применён и сохранён." : "Восстановление при загрузке отключено.")
            : (cmd=="full" ? "Порог изменён на 100%." : "Сохранённый порог применён.");
        busy=true;
        refresh();
#ifdef PX13_LOCAL
        try {
            Controller<Sample> control{device};
            if (saving) control.save(pending,saved);
            else control.temporary(cmd=="full",saved);
            complete(true,pending,QString("Имитация · ")+success);
        } catch (const std::exception &e) {
            complete(false,pending,QString::fromUtf8(e.what()));
        }
#else
        auto *proc=new QProcess(QCoreApplication::instance());
        result->setText("Ожидание подтверждения прав администратора…");
        connect(proc,&QProcess::errorOccurred,this,[this,pending,proc](auto err){
            if (err==QProcess::FailedToStart) {
                complete(false,pending,"Не удалось запустить pkexec.");
                proc->deleteLater();
            }
        });
        connect(proc,&QProcess::finished,this,[this,pending,success,proc](int rc,QProcess::ExitStatus exit){
            bool ok=rc==0 && exit==QProcess::NormalExit;
            QString msg=QString::fromUtf8(proc->readAllStandardError()).trimmed().left(250);
            if (rc==126 || rc==127) msg="Доступ не предоставлен.";
            if (msg.isEmpty()) msg="Изменение не подтверждено. Проверьте порог драйвера.";
            complete(ok,pending,ok ? QString(success) : msg);
        });
        connect(proc,&QProcess::finished,proc,&QObject::deleteLater);
        QStringList args{"/usr/libexec/px13-battery",cmd};
        if (saving) args<<QString::fromStdString(pending.encode());
        args<<QString::fromStdString(saved.encode());
        proc->start("/usr/bin/pkexec",args);
#endif
    }
public:
    BatteryModule(QObject *parent,const KPluginMetaData &data) : KCModule(parent,data) {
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
        enabled=new QCheckBox("Применять порог при загрузке");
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
        actions->addStretch();
        layout->addLayout(actions);
        result=label("");
        result->setMinimumHeight(result->fontMetrics().lineSpacing()*2);
        layout->addStretch();
        connect(enabled,&QCheckBox::clicked,this,[this](bool on){draft.enabled=on;result->clear();refresh();});
        connect(levels,&QButtonGroup::idClicked,this,[this](int n){draft.limit=n;result->clear();refresh();});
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
    void load() override {
        if (busy) return;
        result->clear();
        try {saved=device.load();valid=true;}
        catch (const std::exception &e) {valid=false;result->setText(QString::fromUtf8(e.what()));}
        showConfig(saved);
        sample();
    }
    void defaults() override {if (!busy && valid) showConfig({});}
    void save() override {if (draft!=saved) request("save");}
};
K_PLUGIN_CLASS_WITH_JSON(BatteryModule,"metadata.json")
#include "module.moc"
