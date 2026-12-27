#include "trial.h"
#include "profile.h"
#include "SettingsModule.h"
#include "PercentEditor.h"
#include <KCModule>
#include <KPluginFactory>
#include <QListWidget>
#include <QCheckBox>
#include <QSpinBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalBlocker>
#include <algorithm>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLabel>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

using namespace keyboard;

class KeyboardPreview final : public QWidget {
    int percent=defaultPercent;
public:
    explicit KeyboardPreview(QWidget *parent) : QWidget(parent) {
        setMinimumSize(300,120);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
        setAccessibleName("Условная яркость подсветки клавиатуры");
    }
    QSize sizeHint() const override { return {470,184}; }
    void setPercent(int n) { percent=n; update(); }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto scale=std::min(width()/600.,height()/240.);
        p.translate((width()-600*scale)/2,(height()-240*scale)/2);
        p.scale(scale,scale);
        QLinearGradient bg(0,0,0,240);
        bg.setColorAt(0,QColor("#262932"));
        bg.setColorAt(1,QColor("#11131a"));
        p.setPen(Qt::NoPen);
        p.setBrush(bg);
        p.drawRoundedRect(QRectF(0,0,600,240),16,16);
        const int white=qRound(45+210*std::pow(percent/100.,0.35));
        const QColor ink(white,white,white);
        auto row=[&](int n,QString text,QList<double> widths) {
            const auto keys=text.split(' ');
            double sum=0;
            for (int k=0;k<keys.size();++k) sum+=widths.value(k,1.);
            double x=16;
            for (int k=0;k<keys.size();++k) {
                double w=(568+5)*widths.value(k,1.)/sum;
                QRectF key(x,n ? 43+36*(n-1) : 14,w-5,n ? 31 : 24);
                x+=w;
                p.setPen(QPen(QColor(255,255,255,white/4),3));
                p.setBrush(QColor("#181a20"));
                p.drawRoundedRect(key,4,4);
                p.setPen(QPen(QColor(255,255,255,white/2),1));
                p.drawRoundedRect(key,4,4);
                QFont f=font();
                f.setPixelSize(n && keys[k].size()==1 ? 14 : 10);
                f.setWeight(QFont::Medium);
                p.setFont(f);
                p.setPen(ink);
                p.drawText(key,Qt::AlignCenter,keys[k]);
            }
        };
        row(0,"Esc F1 F2 F3 F4 F5 F6 F7 F8 F9 F10 F11 F12 Del ⏻",{});
        row(1,"~ 1 2 3 4 5 6 7 8 9 0 − + ⌫",{1,1,1,1,1,1,1,1,1,1,1,1,1,2});
        row(2,"Tab Q W E R T Y U I O P [ ] |",{1.5,1,1,1,1,1,1,1,1,1,1,1,1,1.5});
        row(3,"Caps A S D F G H J K L : ' Enter",{1.8,1,1,1,1,1,1,1,1,1,1,1,2.2});
        row(4,"Shift Z X C V B N M , . / Shift",{2.2,1,1,1,1,1,1,1,1,1,1,2.8});
        row(5,"Ctrl Fn ◆ Alt ─── Alt Ctrl ← ↕ →",{1.3,1,1,1,5.4,1,1.3,1,1,1});
    }
};

struct Presets {
    QList<int> values{defaultsList.begin(),defaultsList.end()};
    int selected=defaultPercent;
    bool factory=true;
    int code(int n) const {
        return factory ? (n==33 ? 85 : n==67 ? 170 : 255) : codeFor(n);
    }
    QString label(int n) const {
        if (factory && n!=100) return n==33 ? "33,3%" : "66,7%";
        return QString::number(n)+"%";
    }
    bool operator==(const Presets &) const = default;
    QByteArray encode() const {
        QJsonArray array;
        for (int n:values) array.append(n);
        return QJsonDocument(QJsonObject{{"levels",array},{"selected",selected},{"factory",factory}}).toJson();
    }
    static bool decode(const QByteArray &data, Presets &result) {
        const auto obj=QJsonDocument::fromJson(data).object();
        const int chosen=obj.value("selected").toInt();
        QList<int> parsed;
        for (auto v:obj.value("levels").toArray()) {
            int n=v.toInt();
            if (codeFor(n)<0 || parsed.contains(n)) return false;
            parsed.append(n);
        }
        if (!parsed.contains(chosen)) return false;
        std::sort(parsed.begin(),parsed.end());
        const bool factory=obj.value("factory").toBool(false);
        if (factory && parsed!=Presets{}.values) return false;
        result={parsed,chosen,factory};
        return true;
    }
};

class Q_DECL_HIDDEN PercentBox final : public px13::PercentEditor {
public:
    PercentBox():PercentEditor(1) {}
    QList<int> occupied;
    void stepBy(int steps) override {
        const int dir=steps>0 ? 1 : -1;
        int n=value();
        while (steps) {
            do { n+=dir; } while (occupied.contains(n));
            if (n<minimum() || n>maximum()) break;
            steps-=dir;
            if (!steps) setValue(n);
        }
    }
};

class Q_DECL_HIDDEN KeyboardModule final : public px13::SettingsModule {
    Q_OBJECT
    QListWidget *list;
    PercentBox *percent;
    QPushButton *add, *remove;
    QWidget *editor;
    KeyboardPreview *preview;
    QLabel *caption, *status;
    QPushButton *test;
    QCheckBox *custom;
    QString file, helper;
    Presets saved, draft, stored;
    bool mismatch=false, forceSteps=false;
#ifdef PX13_SYSTEM
    QString expectedLive,expectedDisk;
    bool oversize=false;
    QWidget *conflict;
    QLabel *difference;
    QPushButton *restore;
    static bool readSteps(const QByteArray &csv,int chosen,Presets &result) {
        Presets p;
        if (csv!="factory") {
            p.factory=false;
            p.values.clear();
            for (const auto &v:csv.split(',')) {
                const int n=v.toInt();
                if (v!=QByteArray::number(n) || codeFor(n)<0 ||
                    (!p.values.isEmpty() && n<=p.values.last())) return false;
                p.values.append(n);
            }
        }
        p.selected=p.values.contains(chosen) ? chosen :
            p.values.contains(defaultPercent) ? defaultPercent : p.values.first();
        result=p;
        return true;
    }
#endif
    QTimer ticker;
    QElapsedTimer elapsed;
    static void eventLog(const QString &message,bool error=false) {
#if defined(PX13_SYSTEM) && !defined(PX13_MOCK)
        px13::userEvent("keyboard",message,error);
#else
        Q_UNUSED(message)
        Q_UNUSED(error)
#endif
    }

#ifdef PX13_SYSTEM
    void request(QProcess *proc, QStringList args) {
#ifdef PX13_MOCK
        proc->start(helper,args);
#else
        args.prepend(helper);
        proc->start("/usr/bin/pkexec",args);
#endif
    }
#endif
    // A duplicate stays visible in the editor while the list keeps its
    // last valid value. Losing focus must not silently accept that value.
    bool duplicate() const { return !draft.factory && percent->value()!=draft.selected; }
    void updateSaveState() {
        const bool editing=!draft.factory && (percent->editing() || duplicate());
        updateState(editing || draft!=saved || forceSteps,!editing && draft==Presets{} && (!mismatch || forceSteps));
    }
    void refresh() {
        QSignalBlocker block(percent);
        const int n=draft.selected;
        percent->occupied=draft.values;
        percent->setValue(n);
        preview->setPercent(n);
        QSignalBlocker toggle(custom);
        custom->setChecked(!draft.factory);
        percent->setVisible(!draft.factory);
        list->setEnabled(true);
        caption->setText(QString("%1 · код %2 из 255").arg(draft.label(n)).arg(draft.code(n)));
        add->setEnabled(!draft.factory && draft.values.size()<100);
        remove->setEnabled(!draft.factory && draft.values.size()>1);
#ifndef PX13_SYSTEM
        test->setEnabled(!busy() && !draft.factory);
#endif
        updateSaveState();
    }
    void rebuild() {
        QSignalBlocker block(list);
        list->clear();
        std::sort(draft.values.begin(),draft.values.end());
        for (int n:draft.values) {
            auto *item=new QListWidgetItem(draft.label(n),list);
            item->setSizeHint({80,28});
            item->setToolTip(QString("Код %1 из 255").arg(draft.code(n)));
        }
        list->setCurrentRow(draft.values.indexOf(draft.selected));
        refresh();
    }
    void insertLevel() {
        if (draft.values.size()>=100) return;
        int n=draft.selected;
        do { n=n%100+1; } while (draft.values.contains(n));
        draft.values.append(n);
        draft.selected=n;
        rebuild();
        percent->setFocus();
        percent->selectAll();
    }
    void removeLevel() {
        if (draft.values.size()<=1) return;
        status->clear();
        int row=list->currentRow();
        draft.values.removeAt(row);
        draft.selected=draft.values.value(row,draft.values.last());
        rebuild();
    }
    void editLevel(int n) {
        if (n!=draft.selected && draft.values.contains(n)) {
            list->setEnabled(false);
            add->setEnabled(false);
            caption->setText("Уровень занят");
            status->setText(QString("Уровень %1% уже есть в списке. Выберите другое значение.").arg(n));
            updateSaveState();
            return;
        }
        status->clear();
        if (n==draft.selected) {refresh();return;}
        draft.values[list->currentRow()]=n;
        draft.selected=n;
        rebuild();
    }
    bool acceptLevel() {
        if (draft.factory) return true;
        if (!percent->commitText()) {
            status->setText("Введите яркость от 1 до 100%.");
            return false;
        }
        return !duplicate();
    }
    void beginRequest() {
        beginOperation();
        test->setEnabled(false);
        editor->setEnabled(false);
    }
    void finish(QString message) {
        ticker.stop();
        test->setEnabled(true);
        editor->setEnabled(true);
        finishOperation();
        status->setText(message);
    }
    void startTrial() {
        if (busy() || !acceptLevel()) return;
        const int n=draft.selected;
        if (codeFor(n)<0 || !QFileInfo(helper).isExecutable()) {
            eventLog("Проба подсветки недоступна",true);
            finish("Не найдена программа для пробы. Проверьте локальную сборку.");
            return;
        }
        beginRequest();
        status->setText(QString("Проба %1. Ожидание подтверждения KDE…").arg(draft.label(n)));
        auto *proc=helperProcess([this] {
            finish("Не удалось запустить запрос прав через pkexec.");
            eventLog("Не удалось запустить пробу подсветки",true);
        });
        connect(proc,&QProcess::readyReadStandardOutput,this,[this,proc,n] {
            if (proc->readAllStandardOutput().contains("ACTIVE")) {
                eventLog(QString("Начата проба подсветки %1%").arg(n));
                elapsed.start();
                ticker.setProperty("percent",n);
                ticker.start();
                status->setText(QString("Проба %1 началась. Не переключайте подсветку.").arg(draft.label(n)));
            }
        });
        connect(proc,&QProcess::finished,this,[this,n](int rc,QProcess::ExitStatus exit) {
            eventLog(QString("Проба %1% завершена, код %2").arg(n).arg(rc),
                     exit!=QProcess::NormalExit || (rc!=0 && rc!=126));
            if (exit==QProcess::NormalExit) {
                switch (rc) {
                case Restored: finish(QString("Проба %1 завершена. Исходная яркость восстановлена.").arg(draft.label(n))); return;
                case Refused: finish("Проба отменена. Проверьте режим драйвера и доступность подсветки."); return;
                case 5: finish("Устройство занято или профиль недоступен."); return;
                case Interrupted: finish("Проба прервана. Возврат исходного уровня подтверждён."); return;
                case 126: case 127: finish("Доступ не предоставлен. Проба не началась."); return;
                }
            }
            finish("Возврат не подтверждён. Проверьте подсветку и выберите штатный уровень клавишей.");
        });
#ifdef PX13_SYSTEM
        request(proc,{draft.factory ? "trial-factory" : "trial",QString::number(n)});
#else
        proc->start("/usr/bin/pkexec",{helper,QString::number(n)});
#endif
    }

public:
    KeyboardModule(QObject *parent,const KPluginMetaData &data) : SettingsModule(parent,data) {
#ifdef PX13_MOCK
        helper=QCoreApplication::applicationDirPath()+"/control-mock";
        file="state/profile";
#elif defined(PX13_SYSTEM)
        helper="/usr/libexec/px13-keyboard-control";
        file="/var/lib/px13-keyboard/profile";
#else
        const QDir build(QDir::cleanPath(QFileInfo(data.fileName()).absolutePath()+"/../../../.."));
        helper=build.filePath("px13-keyboard-trial");
        file=qEnvironmentVariable("PX13_KEYBOARD_CONFIG",build.filePath("../.local/brightness"));
#endif
        auto *layout=new QVBoxLayout(widget());
        layout->setSpacing(12);
        layout->addStretch(1);
        auto label=[&](QString text) {
            auto *l=new QLabel(text);
            l->setWordWrap(true);
            l->setAlignment(Qt::AlignCenter);
            layout->addWidget(l);
            return l;
        };
        auto *heading=label("Подсветка клавиатуры");
        auto f=heading->font();
        f.setBold(true);
        f.setPointSizeF(f.pointSizeF()*1.35);
        heading->setFont(f);
        label("ASUS ProArt PX13  ·  HN7306EA");
        preview=new KeyboardPreview(widget());
        layout->addWidget(preview);
        editor=new QWidget;
        auto *box=new QVBoxLayout(editor);
#ifdef PX13_SYSTEM
        conflict=new QWidget;
        auto *choice=new QVBoxLayout(conflict);
        difference=new QLabel;
        difference->setWordWrap(true);
        choice->addWidget(difference);
        auto *buttons=new QHBoxLayout;
        choice->addLayout(buttons);
        restore=new QPushButton("Взять сохранённые");
        restore->setObjectName("restoreSteps");
        auto *keep=new QPushButton("Оставить активные");
        keep->setObjectName("keepSteps");
        buttons->addWidget(restore);
        buttons->addWidget(keep);
        box->addWidget(conflict);
        conflict->hide();
        auto select=[this](const Presets &steps) {
            draft=steps;
            forceSteps=true;
            rebuild();
            status->setText("Проверьте выбранные уровни и нажмите «Применить».");
        };
        connect(restore,&QPushButton::clicked,this,[this,select]{select(stored);});
        connect(keep,&QPushButton::clicked,this,[this,select]{select(saved);});
#endif
        custom=new QCheckBox("Пользовательские уровни Fn");
        custom->setObjectName("custom");
        box->addWidget(custom,0,Qt::AlignHCenter);
        auto *row=new QHBoxLayout;
        box->addLayout(row);
        row->setContentsMargins(0,0,0,0);
        list=new QListWidget;
        list->setAccessibleName("Уровни подсветки");
        list->setMinimumSize(98,146);
        list->setMaximumSize(175,186);
        list->setAlternatingRowColors(true);
        list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto *tools=new QVBoxLayout;
        auto *name=new QLabel("Яркость уровня");
        percent=new PercentBox;
        percent->setAccessibleName(name->text());
        name->setBuddy(percent);
        caption=new QLabel;
        add=new QPushButton(QIcon::fromTheme("list-add"),"Добавить");
        remove=new QPushButton(QIcon::fromTheme("list-remove"),"Удалить");
        add->setObjectName("add");
        remove->setObjectName("remove");
        add->setToolTip("Добавить следующий свободный процент и перейти к редактированию");
        add->setAutoDefault(false);
        remove->setAutoDefault(false);
        tools->addWidget(name);
        tools->addWidget(percent);
        tools->addWidget(caption);
        tools->addSpacing(4);
        tools->addWidget(add);
        tools->addWidget(remove);
        row->addStretch();
        row->addWidget(list,1);
        row->addSpacing(10);
        row->addLayout(tools);
        row->addStretch();
        layout->addWidget(editor);
#ifdef PX13_SYSTEM
        label("«Применить» меняет шаги Fn для всех пользователей. Выключение добавляется автоматически. Для временной проверки нажмите «Проба».");
#else
        label("На схеме яркость показана условно. «Применить» сохраняет список и выбор в проекте.");
#endif
        test=new QPushButton(QIcon::fromTheme("input-keyboard"),"Проба на 10 секунд");
        test->setObjectName("trial");
        test->setAutoDefault(false);
        layout->addWidget(test,0,Qt::AlignHCenter);
        status=label("Для пробы KDE запросит права администратора.");
        status->setMinimumHeight(status->fontMetrics().lineSpacing()*3);
        QString localMarker;
#if !defined(PX13_SYSTEM) || defined(PX13_MOCK)
        localMarker=file+".logging";
#endif
        journal=new px13::JournalPanel("keyboard","Подсветка клавиатуры",false,localMarker);
        layout->addWidget(journal);
        journal->changed=[this]{updateSaveState();};
        percent->onEdit(this,[this]{updateSaveState();});
        layout->addStretch(1);
        ticker.setInterval(250);
        connect(&ticker,&QTimer::timeout,this,[this] {
            const int left=10-int(elapsed.elapsed()/1000);
            status->setText(left>0 ? QString("Проба %1  ·  Осталось %2 с. Не переключайте подсветку.")
                .arg(draft.label(ticker.property("percent").toInt())).arg(left) : "Проверка возврата яркости…");
        });
        connect(list,&QListWidget::currentRowChanged,this,[this](int index){
            if (index<0 || index>=draft.values.size()) return;
            draft.selected=draft.values[index];
            status->clear();
            refresh();
        });
        connect(add,&QPushButton::clicked,this,&KeyboardModule::insertLevel);
        connect(remove,&QPushButton::clicked,this,&KeyboardModule::removeLevel);
        connect(percent,&QSpinBox::valueChanged,this,&KeyboardModule::editLevel);
        connect(custom,&QCheckBox::toggled,this,[this](bool on) {
            if (on) draft.factory=false;
            else draft=Presets{};
            rebuild();
            status->setText(on ? "Задайте целые проценты. «Сбросить» вернёт сохранённый список." :
                "Заводские шаги Fn — 0, 85, 170 и 255. Для возврата нажмите «Применить».");
        });
        connect(test,&QPushButton::clicked,this,&KeyboardModule::startTrial);
        load();
    }
    void defaultSettings() override {
        if (editor->isEnabled()) {
            draft=Presets{};
            forceSteps=mismatch;
        }
        rebuild();
    }
    void readSettings() override {
#ifdef PX13_SYSTEM
#ifdef PX13_MOCK
        QFile input("led/px13_steps");
#else
        QFile input("/sys/class/leds/asus::kbd_backlight/px13_steps");
#endif
        QFile profile(file);
        const bool exists=profile.exists();
        const bool readable=profile.open(QIODevice::ReadOnly);
        const auto raw=readable ? profile.read(PX13_OVERSIZE) : QByteArray{};
        expectedDisk=!exists ? "-" : readable && profile.error()==QFileDevice::NoError ?
            QString::fromLatin1("x"+raw.toHex()) : QString{};
        oversize=raw.size()==PX13_OVERSIZE;
        if (oversize) {
            char stamp[PX13_STAMP_LENGTH];
            expectedDisk=px13_profile_stamp(profile.handle(),stamp) ? QString::fromLatin1(stamp) : QString{};
        }
        // Like read_value() in the helper, drop at most one final newline.
        const auto lines=(raw.endsWith('\n') ? raw.chopped(1) : raw).split('\n');
        const auto selection=lines.value(1);
        const int chosen=px13_parse_byte(selection.constData(),selection.size());
        stored=Presets{};
        const bool valid=!exists || (!oversize && readable && lines.size()==2 && profile.atEnd() &&
            readSteps(lines.first(),chosen,stored) && stored.selected==chosen);
        saved=valid ? stored : Presets{};
        const auto live=input.open(QIODevice::ReadOnly) ? input.read(320).trimmed() : QByteArray{};
        expectedLive=QString::fromLatin1(live);
        const bool active=readSteps(live,chosen,saved);
        test->setEnabled(active);
        editor->setEnabled(active);
        forceSteps=false;
        mismatch=active && (!valid || saved!=stored);
        conflict->setVisible(mismatch);
        restore->setEnabled(valid);
        auto describe=[](const Presets &p) {
            if (p.factory) return QString("заводские");
            QStringList result;
            for (int n:p.values) result<<QString::number(n)+"%";
            return result.join(", ");
        };
        difference->setText(QString("Активные уровни — %1. Сохранённые — %2. Выберите список и нажмите «Применить».")
            .arg(describe(saved),valid ? describe(stored) : QString("ошибка чтения")));
        if (active && oversize)
            difference->setText("Сохранённый профиль слишком большой и повреждён. Для замены выберите «Оставить активные» или «По умолчанию», затем «Применить».");
        status->setText(active ? "Драйвер PX13 активен. Для изменения шагов Fn KDE запросит права администратора."
            : "Драйвер PX13 не активен. После установки перезагрузитесь с ядром 7.0.0-56-generic. Проверьте модель и версию BIOS.");
#else
        QFile input(file);
        saved=Presets{};
        if (input.exists() && (!input.open(QIODevice::ReadOnly) || input.size()>4096 ||
            !Presets::decode(input.readAll(),saved)))
            status->setText("Список не читается. Показаны исходные уровни.");
#endif
        draft=saved;
        rebuild();
    }
    void writeSettings() override {
        if (!acceptLevel()) return;
        if (draft==saved && !forceSteps) {journal->saveUser(); refresh(); return;}
#ifdef PX13_SYSTEM
        if (oversize && (!forceSteps || expectedDisk.isEmpty())) {
            status->setText(expectedDisk.isEmpty() ? "Не удалось проверить повреждённый профиль. Перечитайте настройки." :
                "Подтвердите замену повреждённого профиля кнопкой «Оставить активные» или «По умолчанию».");
            setNeedsSave(true);
            return;
        }
        if (!editor->isEnabled()) {
            status->setText("Сейчас применение недоступно. Дождитесь окончания пробы или проверьте драйвер.");
            setNeedsSave(draft!=saved || forceSteps || journal->dirty());
            return;
        }
        QStringList steps;
        for (int n:draft.values) steps << QString::number(n);
        const Presets pending=draft;
        const QString csv=pending.factory ? QStringLiteral("factory") : steps.join(',');
        beginRequest();
        auto *proc=helperProcess([this] {
            finish("Ошибка запуска pkexec.");
            eventLog("Не удалось запустить сохранение профиля",true);
            refresh();
        });
        status->setText("Ожидание подтверждения KDE…");
        connect(proc,&QProcess::finished,this,[this,pending,csv](int rc,QProcess::ExitStatus exit) {
            if (exit==QProcess::NormalExit && !rc) journal->saveUser();
            eventLog(QString("Профиль Fn · %1 · уровней %2 · код сохранения %3")
                     .arg(pending.factory?"заводской":"пользовательский").arg(pending.values.size()).arg(rc),
                     exit!=QProcess::NormalExit || (rc!=0 && rc!=126));
            if (exit==QProcess::NormalExit && !rc) {
                expectedLive=csv;
                expectedDisk=QString::fromLatin1("x"+(csv+"\n"+QString::number(pending.selected)+"\n").toLatin1().toHex());
                saved=stored=pending;
                oversize=mismatch=forceSteps=false;
                conflict->hide();
                finish("Шаги Fn применены и сохранены.");
            } else if (exit==QProcess::NormalExit && rc==7) {
                finish("Уровни Fn или профиль изменились. Нажмите «Сбросить», чтобы перечитать список, и повторите изменение.");
            } else if (rc==126 || rc==127) {
                finish("Доступ не предоставлен. Изменения не сохранены.");
            } else {
                finish("Сохранение не подтверждено. Проверьте текущий список и состояние драйвера.");
            }
            refresh();
        });
        request(proc,{"save",csv,QString::number(pending.selected),expectedLive,expectedDisk});
#else
        const auto content=draft.encode();
        QSaveFile out(file);
        if (!out.open(QIODevice::WriteOnly) ||
            out.write(content)!=content.size() || !out.commit()) {
            status->setText("Не удалось сохранить выбор в каталоге проекта.");
            setNeedsSave(true);
            return;
        }
        saved=draft;
        journal->saveUser();
        refresh();
#endif
    }
};
K_PLUGIN_CLASS_WITH_JSON(KeyboardModule,"metadata.json")
#include "module.moc"
