#include <QCheckBox>
#include "JournalPanel.h"
#include <QComboBox>
#include <QSlider>
#include <QHBoxLayout>
#include "protocol.h"
#include "profiles.h"
#include <QFileDialog>
#include <QLineEdit>
#include <QSaveFile>
#include "radial.h"
#include "portal.h"
#include "desktop.h"
#include "shortcut.h"
#include <QKeySequenceEdit>
#include <QStandardItemModel>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingReply>
#include <QProcess>
#include <QPushButton>
#include <KCModule>
#include <KPluginFactory>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <cmath>

class Preview final : public QWidget {
    Settings settings;
    Dial dial{settings};
    Menu::Model menu;
    QTimer menuTimer;
    QElapsedTimer clock;
    QTimer tick;
    QString feedback;
    QPointF pointer;
    bool pressed = false;

    QRectF pad() const {
        const double room=settings.menu ? width()*.59 : width();
        const double w = std::min(room-24., (height()-24.) * 3911/2382);
        return {(room-w)/2, (height()-w*2382/3911)/2, w, w*2382/3911};
    }
    void sample(QPointF pos, bool down) {
        const bool active = dial.active();
        pointer = (pos-pad().topLeft()) * (3911 / pad().width());
        pressed = down;
        auto event = dial.sample(qRound(pointer.x()), qRound(pointer.y()), down, clock.elapsed());
        if (!dial.active()) {menu.reset();menuTimer.stop();}
        if (settings.menu && Menu::input(event.gesture)) {
            const bool cancelled=event.gesture==Gesture::LongTap && !settings.holdForMenu() && menu.visible();
            event=menu.consume(settings,event);
            if (menu.visible()) {
                feedback=Menu::label(menu.view().current());
                menuTimer.start(Menu::timeoutMs);
            } else {
                menuTimer.stop();
                feedback=cancelled ? "Выбор отменён" : "Выбрано · "+Menu::label(menu.view().current());
            }
        }
        if (event.gesture!=Gesture::None) feedback = event.text();
        else if (active && !dial.active()) feedback = "Таймер истёк";
        if (down && dial.holdProgress(clock.elapsed())>=0) tick.start(33);
        else if (dial.active() && settings.idleSec) tick.start(250);
        else tick.stop();
        if (event.gesture!=Gesture::None || down || active != dial.active()) update();
    }
public:
    explicit Preview(QWidget *parent) : QWidget(parent) {
        setMinimumSize(310, 185);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setCursor(Qt::PointingHandCursor);
        setAccessibleName("Проверка сенсорного кольца мышью");
        clock.start();
        menuTimer.setSingleShot(true);
        connect(&menuTimer,&QTimer::timeout,this,[this] {
            menu.consume(settings,{Gesture::MenuTimeout});
            feedback="Меню закрыто";
            update();
        });
        connect(&tick, &QTimer::timeout, this, [this] {
            if (pressed) update();
            else if (dial.active()) sample({}, false);
        });
    }
    void reset(Settings s) {
        menuTimer.stop();
        menu.reset();
        tick.stop();
        settings = s;
        dial = Dial(s);
        pressed = false;
        feedback.clear();
        update();
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton) sample(e->position(), true);
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (pressed) sample(e->position(), true);
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (pressed && e->button() == Qt::LeftButton) { sample(e->position(), false); update(); }
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        if (settings.menu && (!dial.active() || menu.visible()))
            Menu::paint(p,QRectF(width()*.59,0,width()*.41,height()),palette(),
                        dial.active() ? menu.view() : Menu::root(settings.layout));
        p.setRenderHint(QPainter::Antialiasing);
        const auto rect = pad();
        const auto scale = rect.width()/3911;
        const auto origin = rect.topLeft()+QPointF(settings.x,settings.y)*scale;
        const auto accent = palette().highlight().color();
        const auto outline = palette().mid().color();
        p.setPen(QPen(outline,1));
        p.setBrush(palette().base());
        p.drawRoundedRect(rect,12,12);
        p.save();
        p.translate(origin);
        if (dial.indicator(clock.elapsed())) {
            QColor glow=accent; glow.setAlpha(36);
            p.setPen(Qt::NoPen); p.setBrush(glow);
            const double halo=settings.diameter*scale/2+5;
            p.drawEllipse(QPointF(),halo,halo);
        }
        const auto radius = settings.diameter*scale/2;
        const auto button = settings.center*scale/2;
        QColor fill = accent;
        fill.setAlpha(dial.indicator(clock.elapsed()) ? 100 : 16);
        p.setBrush(fill);
        p.setPen(QPen(dial.active() ? accent : outline,2));
        p.drawEllipse(QPointF(),radius,radius);
        p.setBrush(palette().base());
        p.drawEllipse(QPointF(),button,button);
        for (int i=0; i<360; i+=settings.step) {
            p.drawLine(QPointF(0,-radius), QPointF(0,-radius+(radius-button)*.32));
            p.rotate(settings.step);
        }
        p.restore();
        QRectF corner(rect.right()-246*scale,rect.top(),246*scale,246*scale);
        p.setBrush(fill);
        p.setPen(QPen(accent,1.5));
        p.drawRoundedRect(corner,7,7);
        p.drawLine(corner.center()-QPointF(4,-4),corner.center()+QPointF(4,-4));
        if (settings.swipeToActivate) {
            const auto tip=corner.center()+QPointF(-390,390)*scale;
            p.setPen(QPen(accent,2,Qt::SolidLine,Qt::RoundCap));
            p.drawLine(corner.center(),tip);
            p.drawLine(tip,tip+QPointF(0,-8));
            p.drawLine(tip,tip+QPointF(8,0));
        }
        p.setPen(palette().text().color());
        auto headline = font(); headline.setBold(true);
        p.setFont(headline);
        QRectF body = rect.adjusted(14, rect.height()*.48,-14,-8);
        const double progress=dial.holdProgress(clock.elapsed());
        QString text=feedback.isEmpty() ? "Проверка мышью" : feedback;
        if (progress>=0) {
            text=progress<1 ? "Удерживайте…" :
                dial.awaitingSwipe(clock.elapsed()) ? "Проведите вниз-влево ↙" : "Отпустите кнопку мыши";
            QRectF track(body.left()+20,body.bottom()-8,body.width()-40,4);
            p.fillRect(track,outline);
            track.setWidth(track.width()*progress);
            p.fillRect(track,accent);
        }
        p.drawText(body, Qt::AlignCenter|Qt::TextWordWrap, text);
        p.setFont(font());
        if (pressed) {
            p.setBrush(accent);
            p.drawEllipse(rect.topLeft()+pointer*scale,5,5);
        }
    }
};

class Q_DECL_HIDDEN DialModule final : public KCModule {
    Q_OBJECT
    Settings saved;
    bool damagedApps=false;
    QByteArray revision;
    QCheckBox *replaceApps;
    Profile common{};
    QMap<QString,Profile> apps;
    QString currentId;
    QComboBox *profile;
    QPushButton *removeApp;
    QLabel *focusStatus;
    px13::JournalPanel *journal=nullptr;
    struct Field { int Settings::*member; QSpinBox *control; };
    struct Binding {
        Action Settings::*member;
        QComboBox *control;
        QKeySequenceEdit *editor;
        QString name;
        int checked=0;
        QString warning;
    };
    QList<Field> fields;
    QList<Binding> bindings;
    Preview *preview;
    QLabel *hint, *rate;
    QCheckBox *light, *enabled, *autoStart, *radial, *groups;
    QComboBox *acceleration,*exitArea,*centerTap,*centerHold,*activation;
    QListWidget *order;
    QPushButton *up,*down;
    QComboBox *sector;
    QCheckBox *invertV,*invertH;
    QSpinBox *scrollStep;
    QPushButton *authorize;
    QLabel *permission;
    DesktopActions *desktop=nullptr;
    QLabel *desktopNote;
    QLabel *keyNote;
    QString shortcutError(const Settings &s) const {
        for (int i=0;i<bindings.size();++i)
            if (s.*bindings[i].member==Action::Shortcut && !Shortcut::parse(s.shortcuts[i]).size)
                return bindings[i].name+" — задайте одну комбинацию. Для букв и цифр нужен Ctrl, Alt или Meta.";
        return {};
    }
    QString profileError(const Settings &all) const {
        auto error=shortcutError(all);
        if (!error.isEmpty()) return "Общий профиль · "+error;
        for (auto it=all.apps.cbegin();it!=all.apps.cend();++it) {
            error=shortcutError(all.forApp(it.key()));
            if (!error.isEmpty()) return it.key()+" · "+error;
        }
        return {};
    }
    void updateKeys(const Settings &s) {
        QStringList notes;
        for (int i=0;i<bindings.size();++i) {
            auto &b=bindings[i];
            bool selected=s.*b.member==Action::Shortcut;
            b.editor->setVisible(selected);
            b.editor->setEnabled(b.control->isEnabled());
            const int key=selected ? s.shortcuts[i] : 0;
            if (key!=b.checked) {
                b.checked=key;
                b.warning.clear();
                if (!local && Shortcut::parse(key).size) {
                    auto msg=QDBusMessage::createMethodCall("org.kde.kglobalaccel","/kglobalaccel",
                        "org.kde.KGlobalAccel","isGlobalShortcutAvailable");
                    msg.setAutoStartService(false);
                    msg << key << QString();
                    auto *watch=new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(msg,1200),this);
                    connect(watch,&QDBusPendingCallWatcher::finished,this,[this,i,key](auto *w){
                        QDBusPendingReply<bool> reply=*w;
                        w->deleteLater();
                        if (bindings[i].checked!=key) return;
                        bindings[i].warning=reply.isError() ? "не удалось проверить в KDE" :
                            reply.value() ? "" : "уже занято в KDE";
                        updateKeys(values());
                    });
                }
            }
            if (!selected) continue;
            if (!b.control->isEnabled()) notes<<b.name+" — занято меню или выходом";
            else if (i<2 && s.menu && !s.hasItem(Menu::Item::Custom)) notes<<b.name+" — нужен сектор «Мои действия»";
            else if (!b.warning.isEmpty()) notes<<b.name+" — "+b.warning;
        }
        keyNote->setText(notes.join(". "));
        keyNote->setVisible(!notes.isEmpty());
    }
    void desktopOptions() {
        auto enable=[](QComboBox *box,int index,bool available) {
            auto *model=qobject_cast<QStandardItemModel *>(box->model());
            if (!model || !model->item(index)) return;
            auto *item=model->item(index);
            item->setEnabled(available);
            item->setToolTip(available ? QString{} : QStringLiteral("KWin не предоставляет это действие"));
        };
        auto supported=[this](Action a){return desktop && desktop->supports(a);};
        for (auto action:{Action::NextWindow,Action::PreviousWindow,Action::NextDesktop,Action::PreviousDesktop})
            for (auto binding:bindings) enable(binding.control,int(action),supported(action));
        bool windows=supported(Action::NextWindow) && supported(Action::PreviousWindow);
        bool desktops=supported(Action::NextDesktop) && supported(Action::PreviousDesktop);
        enable(sector,int(Menu::Item::Windows),windows);
        enable(sector,int(Menu::Item::Desktops),desktops);
        const bool single=desktop && desktop->desktopCount()==1;
        desktopNote->setText(local ? "Команды KWin отключены в локальном просмотре." :
            !windows || !desktops ? "Недоступные команды KWin отмечены серым." :
            "В KDE один рабочий стол. Для перехода нужен второй.");
        desktopNote->setVisible(!windows || !desktops || single);
    }
    QPushButton *start;
    QLabel *status;
    const bool local=qEnvironmentVariableIsSet("PX13_DIAL_CONFIG");
    bool checking=false;
    QTimer statusTimer;
    bool eventFilter(QObject *obj,QEvent *event) override {
        if (obj==widget()) {
            if (event->type()==QEvent::Show) checkStatus();
            if (event->type()==QEvent::Hide) statusTimer.stop();
        }
        return KCModule::eventFilter(obj,event);
    }
    QSpinBox *duration;
    bool filling = false;

    void startSession() {
        if (local) return;
        if (!QProcess::startDetached("/usr/libexec/px13-dial-session",{"--apply"})) {
            px13::userEvent("dial","Не удалось запустить обработчик сеанса",true);
            QMessageBox::warning(widget(),"DialPad","Профиль сохранён. Не удалось запустить обработчик сеанса.");
        }
        else if (saved.enabled) status->setText("Применение настроек…");
    }
    bool showProfileStatus() {
        const auto s=values();
        QString message;
        if (damagedApps)
            message=replaceApps->isChecked() ? "«Применить» запишет показанные настройки и профили вместо повреждённых." :
                "Часть настроек DialPad повреждена. Проверьте восстановленные назначения или импортируйте копию. Запуск приостановлен.";
        else if (s.enabled!=saved.enabled)
            message=s.enabled ? "Нажмите «Применить», чтобы включить DialPad." :
                                "Нажмите «Применить», чтобы выключить DialPad.";
        else if (!s.enabled)
            message="DialPad выключен. Отметьте «Включить DialPad» и нажмите «Применить».";
        else if (s!=saved)
            message="Нажмите «Применить», чтобы использовать новые настройки.";
        else if (local)
            message="Устройство не используется.";
        else return false;
        statusTimer.stop();
        start->hide();
        status->setText((local ? QStringLiteral("Локальный профиль · ") : QString())+message);
        return true;
    }
    void checkStatus() {
        if (showProfileStatus() || !widget()->isVisible()) return;
        if (!statusTimer.isActive()) statusTimer.start(1000);
        if (checking) return;
        auto msg=QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,
                                               saved.requiredDevices() ? "FocusStatus" : (!saved.apps.isEmpty() || saved.acceleration>1) ? "ProfileStatus" : saved.extended() ? "InputStatus" : saved.menu ? "MenuStatus" : "Status");
        msg.setAutoStartService(false);
        checking=true;
        auto *call=new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(msg,800),this);
        connect(call,&QDBusPendingCallWatcher::finished,this,[this](QDBusPendingCallWatcher *w) {
            checking=false;
            QDBusPendingReply<int> reply=*w;
            w->deleteLater();
            if (showProfileStatus() || !widget()->isVisible()) return;
            using Wire::State;
            if (reply.isError()) {
                authorize->setEnabled(false);
                if ((saved.relay() || !saved.apps.isEmpty() || saved.acceleration>1) && reply.error().type()==QDBusError::UnknownMethod) {
                    status->setText("Запущен старый агент. Выключите DialPad, нажмите «Применить», затем включите его снова.");
                    start->hide();
                    return;
                }
                status->setText(devicePath().isEmpty() ? "Тачпад PX13 не найден" :
                    "Нет связи с обработчиком DialPad · попробуйте запустить его снова");
                start->show();
                return;
            }
            auto state=State(reply.value()&255);
            if (!saved.apps.isEmpty() || saved.requiredDevices())
                focusStatus->setText(reply.value()&65536 ? "KWin передаёт смену окон." :
                                     "Нет данных от KWin. Действует общий профиль, прокрутка и сочетания приостановлены.");
            if (saved.requiredDevices()) {
                auto grant=InputPortal::Status((reply.value()>>8)&255);
                const bool open=grant==InputPortal::Granted || grant==InputPortal::Pending;
                authorize->setEnabled(open || state==State::Waiting);
                authorize->setText(open ? "Отозвать доступ" : "Разрешить ввод…");
                switch (grant) {
                case InputPortal::Granted: permission->setText("Доступ разрешён до завершения сеанса или блокировки.");break;
                case InputPortal::Pending: permission->setText("Ожидание ответа системного портала.");break;
                case InputPortal::Denied: permission->setText("Доступ отклонён. Повторите запрос вручную.");break;
                case InputPortal::Failed: permission->setText("Портал ввода недоступен или вернул ошибку.");break;
                default: permission->setText(state==State::Active ? "Выключите кольцо перед запросом доступа." :
                        saved.requiredDevices()==3 ? "Портал запросит управление указателем и клавиатурой." :
                        saved.requiredDevices()==1 ? "Портал запросит управление клавиатурой." :
                        "Портал запросит управление указателем.");
                }
            }
            start->setVisible(state!=State::Active && state!=State::Waiting);
            switch (state) {
            case State::Waiting: status->setText("Ожидание жеста · тачпад подключён"); break;
            case State::Active:
                if (saved.swipeToActivate)
                    status->setText("Кольцо активно · для выхода повторите жест ↙");
                else if (saved.exitArea==ExitArea::GestureOnly)
                    status->setText(QString("Кольцо активно · удерживайте правый верхний угол %1 мс и отпустите").arg(saved.exitDelay()));
                else
                    status->setText("Кольцо активно · для выхода коротко коснитесь правого верхнего угла");
                break;
            case State::Missing: status->setText("Тачпад PX13 недоступен"); break;
            case State::Busy: status->setText("Тачпад занят другим обработчиком"); break;
            case State::LightFailed: status->setText("Подсветка недоступна · попробуйте отключить её"); break;
            case State::KeysFailed: status->setText("Медиаклавиши недоступны · проверьте uinput"); break;
            case State::Inactive: status->setText("Ожидание активного локального сеанса"); break;
            case State::Sleeping: status->setText("Ожидание выхода из сна"); break;
            case State::Locked: status->setText("Экран заблокирован"); break;
            case State::SeatError: status->setText("Не удалось проверить активный сеанс seat0"); break;
            case State::BusError: status->setText("Нет соединения с системной шиной D-Bus"); break;
            case State::LockError: status->setText("logind не сообщил состояние блокировки экрана"); break;
            case State::GuardError: status->setText("Процесс проверки сеанса не отвечает"); break;
            case State::PrivilegeError: status->setText("Ошибка разделения прав службы DialPad"); break;
            case State::Invalid: status->setText("Обработчик отклонил профиль"); break;
            case State::DeviceError: status->setText("Ошибка ввода · повторное подключение"); break;
            default: status->setText("Служба DialPad недоступна"); break;
            }
        });
    }
    Settings values() const {
        Settings s;
        for (auto f : fields) s.*f.member = f.control->value();
        for (int i=0;i<bindings.size();++i) {
            const auto &b=bindings[i];
            s.*b.member=Action(b.control->currentIndex());
            auto sequence=b.editor->keySequence();
            s.shortcuts[i]=s.*b.member!=Action::Shortcut || sequence.isEmpty() ? 0 : sequence[0].toCombined();
        }
        s.acceleration=1+acceleration->currentIndex();
        s.light=light->isChecked();
        s.enabled=enabled->isChecked();
        s.autoStart=autoStart->isChecked();
        s.menu=radial->isChecked();
        s.scrollStep=scrollStep->value();
        s.invertVertical=invertV->isChecked();
        s.invertHorizontal=invertH->isChecked();
        s.layout.grouped=groups->isChecked();
        for (int i=0;i<order->count();++i)
            s.layout.order[i]=Menu::Item(order->item(i)->data(Qt::UserRole).toInt());
        s.exitArea=ExitArea(exitArea->currentData().toInt());
        s.swipeToActivate=activation->currentIndex()==1;
        s.apps=apps;
        if (!currentId.isEmpty()) {
            s.apps[currentId]=Profile::from(s);
            common.apply(s);
        }
        return s;
    }
    void refresh() {
        if (filling) return;
        const auto all=values();
        auto s=all.forApp(currentId);
        bool valid=all.valid();
        if (all!=saved || !all.enabled || (all.apps.isEmpty() && !all.requiredDevices())) focusStatus->clear();
        setNeedsSave(replaceApps->isChecked() || all != saved || (journal && journal->dirty()));
        setRepresentsDefaults(all == Settings{} && (!journal || !journal->requested()));
        duration->setEnabled(s.hasCenterHold());
        centerTap->setEnabled(!s.menu && s.exitArea!=ExitArea::Anywhere);
        centerHold->setEnabled(!s.holdForMenu());
        updateKeys(s);
        groups->setEnabled(s.menu);
        order->setEnabled(s.menu);
        sector->setEnabled(s.menu);
        if (local || !all.requiredDevices() || !s.enabled || all!=saved) {
            authorize->setEnabled(false);
            authorize->setText("Разрешить ввод…");
            permission->setText(local ? "Предпросмотр без отправки ввода." : !all.requiredDevices() ?
                "Сначала назначьте прокрутку или сочетание клавиш." : "Включите DialPad и примените настройки.");
        }
        updateArrows();
        for (int i=0;i<order->count();++i) {
            QString prefix=s.layout.grouped ? (i<2 ? "Основные" : "Другие") : QString::number(i+1);
            order->item(i)->setText(prefix+"   ·   "+Menu::label(s.layout.order[i]));
        }
        autoStart->setEnabled(s.enabled);
        checkStatus();
        rate->setText(QString("Шагов за оборот — %1").arg(360./s.step,0,'g',3));
        QString message=(s.swipeToActivate ?
            QString("Для включения и выключения удерживайте правый верхний угол %1 мс, проведите вниз-влево и отпустите палец. ") :
            QString("Удерживайте правый верхний угол %1 мс и отпустите палец. ")).arg(s.holdMs);
        switch (s.exitArea) {
        case ExitArea::GestureOnly:
            if (!s.swipeToActivate || s.exitDelay()!=s.exitHoldMs)
                message+=QString("Для выхода удерживайте угол %1 мс. ").arg(s.exitDelay());
            message+="Короткий тап не выключает кольцо.";
            break;
        case ExitArea::Outside: message+="Для выхода коснитесь области вне кольца, включая правый верхний угол."; break;
        case ExitArea::Corner: message+="Для выхода коротко коснитесь этого же угла."; break;
        case ExitArea::Anywhere: message+="Короткий тап в любом месте, включая центр, выключит кольцо. Удержание центра работает как обычно."; break;
        case ExitArea::Count: break;
        }
        if (s.menu) {
            if (s.holdForMenu()) {
                message=QString("Тап выключает кольцо. Для открытия и выбора удерживайте центр %1 мс. ").arg(s.longMs);
                if (s.longTap!=Action::None)
                    message+=QString("Действие «%1» временно отключено.").arg(actionName(s.longTap));
            } else {
                message="Коснитесь центра, поверните кольцо и коснитесь центра ещё раз для выбора. ";
                if (s.tap!=Action::None)
                    message+=QString("Меню заменяет действие «%1».").arg(actionName(s.tap));
            }
        }
        if (!valid) {
            if (s.valid()) message="Проверьте сочетания и длительность удержания в остальных профилях.";
            else if (s.holdForMenu() && s.longMs<=Settings::exitTapMaxMs)
                message="Для меню с выходом тапом задайте удержание центра дольше 300 мс на вкладке «Чувствительность».";
            else if (s.hasCenterHold() && s.longMs<=s.tapMs)
                message="Удержание центра должно быть длиннее минимального касания.";
            else message="Кольцо должно помещаться на тачпаде, а кнопка должна быть меньше кольца.";
        }
        const auto error=profileError(all);
        if (!error.isEmpty()) {valid=false;message=error;}
        hint->setText(message);
        preview->setEnabled(valid);
        preview->reset(valid ? s : Settings{});
    }
    void fill(Settings s,QString id={}) {
        filling = true;
        common=Profile::from(s);
        apps=s.apps;
        currentId=id;
        profile->clear();
        profile->addItem("Общий",QString{});
        for (auto i=apps.cbegin();i!=apps.cend();++i) profile->addItem(i.key(),i.key());
        profile->setCurrentIndex(profile->findData(id));
        removeApp->setEnabled(!id.isEmpty());
        s=s.forApp(id);
        for (auto f : fields) f.control->setValue(s.*f.member);
        for (int i=0;i<bindings.size();++i) {
            const auto &b=bindings[i];
            b.control->setCurrentIndex(int(s.*b.member));
            b.editor->setKeySequence(s.shortcuts[i] ? QKeySequence(s.shortcuts[i]) : QKeySequence{});
        }
        acceleration->setCurrentIndex(s.acceleration-1);
        light->setChecked(s.light);
        enabled->setChecked(s.enabled);
        autoStart->setChecked(s.autoStart);
        radial->setChecked(s.menu);
        scrollStep->setValue(s.scrollStep);
        invertV->setChecked(s.invertVertical);
        invertH->setChecked(s.invertHorizontal);
        groups->setChecked(s.layout.grouped);
        order->clear();
        for (auto item:s.layout.order) {
            auto *row=new QListWidgetItem(Menu::label(item),order);
            row->setData(Qt::UserRole,int(item));
        }
        order->setCurrentRow(0);
        exitArea->setCurrentIndex(exitArea->findData(int(s.exitArea)));
        activation->setCurrentIndex(s.swipeToActivate ? 1 : 0);
        filling = false;
        refresh();
    }
    void transfer(bool importing) {
        auto s=values();
        const QString filter="Профили DialPad (*.json)";
        if (!importing) {
            const auto data=Profiles::serialize(s);
            if (data.isEmpty()) {
                QMessageBox::warning(widget(),"DialPad","Сначала проверьте настройки и сочетания всех профилей.");
                return;
            }
            const auto path=QFileDialog::getSaveFileName(widget(),"Экспорт профилей","dialpad.json",filter);
            if (path.isEmpty()) return;
            QSaveFile out(path);
            if (!out.open(QIODevice::WriteOnly) || !out.setPermissions(QFile::ReadOwner|QFile::WriteOwner) ||
                out.write(data)!=data.size() || !out.commit())
                QMessageBox::warning(widget(),"DialPad","Не удалось записать файл профилей.");
            return;
        }
        const auto path=QFileDialog::getOpenFileName(widget(),"Импорт профилей",{},filter);
        if (path.isEmpty()) return;
        QFile in(path);
        if (!QFileInfo(path).isFile() || !in.open(QIODevice::ReadOnly) ||
            !Profiles::parse(s,in.read(Profiles::maxBytes+1)) || in.error()!=QFile::NoError) {
            QMessageBox::warning(widget(),"DialPad","Не удалось прочитать профили. Проверьте формат, версию и значения.");
            return;
        }
        QStringList details;
        auto describe=[&](QString name,const Profile &p) {
            details<<name+(p.menu ? " · с меню" : " · без меню");
            for (int i=0;i<4;i++) {
                auto label=actionName(p.actions[i]);
                if (p.shortcuts[i]) label+=" ("+QKeySequence(p.shortcuts[i]).toString()+")";
                details<<bindings[i].name+" — "+label;
            }
            details<<"";
        };
        describe("Общий",Profile::from(s));
        for (auto i=s.apps.cbegin();i!=s.apps.cend();++i) describe(i.key(),i.value());
        QMessageBox box(QMessageBox::Question,"Предпросмотр импорта",
            QString("Заменить общий профиль и список приложений? В файле %1 профилей приложений. "
                    "Проверьте сочетания перед импортом. Для сохранения нажмите «Применить».").arg(s.apps.size()),
            QMessageBox::Ok|QMessageBox::Cancel,widget());
        box.setDetailedText(details.join('\n'));
        box.setDefaultButton(QMessageBox::Cancel);
        if (box.exec()==QMessageBox::Ok) {
            fill(s);
            if (damagedApps) replaceApps->setChecked(true);
        }
    }
    void updateArrows() {
        int i=order->currentRow();
        if (i>=0) {
            QSignalBlocker block(sector);
            sector->setCurrentIndex(order->item(i)->data(Qt::UserRole).toInt());
        }
        up->setEnabled(radial->isChecked() && i>0);
        down->setEnabled(radial->isChecked() && i>=0 && i+1<order->count());
    }
    void moveItem(int offset) {
        int i=order->currentRow();
        if (i<0 || i+offset<0 || i+offset>=order->count()) return;
        order->insertItem(i+offset,order->takeItem(i));
        order->setCurrentRow(i+offset);
        refresh();
    }
    QSpinBox *field(QFormLayout *form, QString name, int Settings::*member,
               int lo, int hi, int step, QString unit = {}) {
        auto *box = new QSpinBox;
        box->setRange(lo,hi);
        box->setSingleStep(step);
        box->setSuffix(unit);
        if (member == &Settings::idleSec) box->setSpecialValueText("Отключён");
        fields.append({member,box});
        if (form) form->addRow(name,box);
        connect(box,&QSpinBox::valueChanged,this,[this]{refresh();});
        return box;
    }
    void binding(QFormLayout *form,QString name,Action Settings::*member,QString id) {
        auto *box=new QComboBox;
        box->setObjectName(id);
        for (int i=0;i<int(Action::Count);++i) box->addItem(actionName(Action(i)));
        auto *editor=new QKeySequenceEdit;
        editor->setObjectName(id+"Keys");
        editor->setAccessibleName(name);
        editor->setMaximumSequenceLength(1);
        editor->setClearButtonEnabled(true);
        editor->setToolTip("Одна комбинация. Буквы и знаки соответствуют физическим клавишам US.");
        editor->setMaximumWidth(155);
        auto *row=new QHBoxLayout;
        row->addWidget(box);
        row->addWidget(editor);
        bindings.append({member,box,editor,name,0,{}});
        form->addRow(name,row);
        connect(editor,&QKeySequenceEdit::keySequenceChanged,this,[this]{refresh();});
        connect(box,&QComboBox::currentIndexChanged,this,[this]{refresh();});
    }
public:
    DialModule(QObject *parent, const KPluginMetaData &data) : KCModule(parent,data) {
        auto *root = new QVBoxLayout(widget());
        auto *switches=new QHBoxLayout;
        enabled=new QCheckBox("Включить DialPad");
        enabled->setObjectName("enabled");
        autoStart=new QCheckBox("Запускать при входе в KDE");
        autoStart->setObjectName("autoStart");
        autoStart->setToolTip("Автозапуск работает только при включённом DialPad.");
        start=new QPushButton("Запустить сейчас");
        start->hide();
        switches->addStretch();
        switches->addWidget(enabled);
        switches->addSpacing(12);
        switches->addWidget(autoStart);
        switches->addWidget(start);
        switches->addStretch();
        root->addLayout(switches);
        status=new QLabel(local ? "Локальный профиль · устройство не используется" : "Проверка подключения…");
        status->setObjectName("dialStatus");
        status->setAlignment(Qt::AlignCenter);
        status->setWordWrap(true);
        root->addWidget(status);
        replaceApps=new QCheckBox("Заменить повреждённые настройки при применении");
        replaceApps->setObjectName("replaceDamagedProfiles");
        root->addWidget(replaceApps,0,Qt::AlignHCenter);
        replaceApps->hide();
        connect(replaceApps,&QCheckBox::toggled,this,[this]{refresh();});
        connect(enabled,&QCheckBox::toggled,this,[this]{refresh();});
        connect(autoStart,&QCheckBox::toggled,this,[this]{refresh();});
        connect(start,&QPushButton::clicked,this,[this]{startSession();});
        if (!local) {
            connect(&statusTimer,&QTimer::timeout,this,&DialModule::checkStatus);
            widget()->installEventFilter(this);
        }
        preview = new Preview(widget());
        root->addWidget(preview,1);
        hint = new QLabel;
        hint->setObjectName("dialHint");
        hint->setWordWrap(true);
        hint->setAlignment(Qt::AlignCenter);
        root->addWidget(hint);
        auto *tabs = new QTabWidget;
        auto page = [tabs](QString name) {
            auto *panel = new QWidget;
            tabs->addTab(panel,name);
            auto *form = new QFormLayout(panel);
            form->setFormAlignment(Qt::AlignHCenter|Qt::AlignVCenter);
            form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
            form->setVerticalSpacing(9);
            return form;
        };
        auto *activationPage=page("Включение");
        activation=new QComboBox;
        activation->setObjectName("activation");
        activation->addItems({"Удержание правого верхнего угла","Удержание и жест вниз-влево ↙"});
        activationPage->addRow("Способ включения",activation);
        connect(activation,&QComboBox::currentIndexChanged,this,[this]{refresh();});
        auto *delay=field(activationPage,"Задержка включения",&Settings::holdMs,100,5000,50," мс");
        delay->setObjectName("activationMs");
        delay->setToolTip("Сколько времени держать палец в углу перед отпусканием или началом жеста.");
        auto *actions=page("Действия");
        auto *menuPage=page("Меню");
        radial=new QCheckBox("Использовать радиальное меню");
        radial->setObjectName("radialMenu");
        menuPage->addRow(radial);
        connect(radial,&QCheckBox::toggled,this,[this]{refresh();});
        groups=new QCheckBox("Разделить на две группы по два пункта");
        groups->setObjectName("menuGroups");
        menuPage->addRow(groups);
        connect(groups,&QCheckBox::toggled,this,[this]{refresh();});
        order=new QListWidget;
        order->setObjectName("menuOrder");
        order->setAccessibleName("Порядок функций по часовой стрелке");
        order->setFixedHeight(order->fontMetrics().height()*4+24);
        order->setMinimumWidth(245);
        auto *controls=new QVBoxLayout;
        up=new QPushButton("Выше");
        up->setObjectName("menuUp");
        down=new QPushButton("Ниже");
        down->setObjectName("menuDown");
        controls->addWidget(up);
        controls->addWidget(down);
        auto *items=new QHBoxLayout;
        items->setSpacing(8);
        items->addWidget(order);
        items->addLayout(controls);
        menuPage->addRow(items);
        sector=new QComboBox;
        sector->setObjectName("sector");
        for (int i=0;i<int(Menu::Item::First);++i) sector->addItem(Menu::label(Menu::Item(i)));
        menuPage->addRow("Выбранный сектор",sector);
        connect(sector,&QComboBox::currentIndexChanged,this,[this](int value){
            if (filling || !order->currentItem()) return;
            auto *item=order->currentItem();
            for (int i=0;i<order->count();++i)
                if (order->item(i)->data(Qt::UserRole).toInt()==value)
                    order->item(i)->setData(Qt::UserRole,item->data(Qt::UserRole));
            item->setData(Qt::UserRole,value);
            refresh();
        });
        connect(order,&QListWidget::currentRowChanged,this,[this]{updateArrows();});
        connect(up,&QPushButton::clicked,this,[this]{moveItem(-1);});
        connect(down,&QPushButton::clicked,this,[this]{moveItem(1);});
        binding(actions,"По часовой стрелке",&Settings::clockwise,"clockwise");
        binding(actions,"Против часовой стрелки",&Settings::counter,"counter");
        binding(actions,"Касание центра",&Settings::tap,"tap");
        centerTap=bindings.last().control;
        binding(actions,"Удержание центра",&Settings::longTap,"longTap");
        centerHold=bindings.last().control;
        light=new QCheckBox("Подсвечивать активное кольцо");
        light->setObjectName("light");
        activationPage->addRow(QString(),light);
        connect(light,&QCheckBox::toggled,this,[this]{refresh();});
        exitArea=new QComboBox;
        exitArea->setObjectName("exitArea");
        for (auto mode:{ExitArea::GestureOnly,ExitArea::Outside,ExitArea::Corner,ExitArea::Anywhere})
            exitArea->addItem(exitAreaName(mode),int(mode));
        exitArea->setToolTip("В режиме «Выключать жестом» повторите жест включения. В остальных режимах можно выйти и тапом.");
        actions->addRow("Способ выключения",exitArea);
        keyNote=new QLabel;
        keyNote->setObjectName("shortcutNote");
        keyNote->setWordWrap(true);
        actions->addRow(keyNote);
        desktopNote=new QLabel;
        desktopNote->setWordWrap(true);
        actions->addRow(desktopNote);
        connect(exitArea,&QComboBox::currentIndexChanged,this,[this]{refresh();});
        auto *gestures = page("Чувствительность");
        auto *row=new QHBoxLayout;
        auto *slider=new QSlider(Qt::Horizontal);
        slider->setAccessibleName("Чувствительность вращения");
        slider->setRange(5,180);
        slider->setMinimumWidth(130);
        slider->setToolTip("Чем правее, тем меньше угол для одного шага");
        auto *step=field(nullptr,{},&Settings::step,5,180,5,"°");
        slider->setValue(185-step->value());
        connect(slider,&QSlider::valueChanged,this,[step](int v){step->setValue(185-v);});
        connect(step,&QSpinBox::valueChanged,this,[slider](int v){slider->setValue(185-v);});
        row->addWidget(slider);
        row->addWidget(step);
        gestures->addRow("Угол одного шага",row);
        rate=new QLabel;
        gestures->addRow(QString(),rate);
        acceleration=new QComboBox;
        acceleration->setObjectName("acceleration");
        acceleration->addItems({"Выключено","До 2×","До 3×","До 4×"});
        acceleration->setToolTip("При быстром вращении увеличивает шаг громкости, яркости и прокрутки.");
        gestures->addRow("Ускорение вращения",acceleration);
        connect(acceleration,&QComboBox::currentIndexChanged,this,[this]{refresh();});
        field(gestures,"Минимальное касание центра",&Settings::tapMs,0,1000,10," мс");
        duration=field(gestures,"Удержание центра",&Settings::longMs,100,5000,50," мс");
        auto *exitDelay=field(gestures,"Удержание угла для выхода",&Settings::exitHoldMs,100,5000,50," мс");
        exitDelay->setObjectName("exitHoldMs");
        exitDelay->setToolTip("В режиме «Выключать жестом» удержание должно длиться дольше короткого тапа (300 мс).");
        field(gestures,"Таймер бездействия",&Settings::idleSec,0,600,5," с");
        auto *input=page("Ввод");
        scrollStep=new QSpinBox;
        scrollStep->setObjectName("scrollStep");
        scrollStep->setRange(1,4);
        input->addRow("Делений колеса за шаг",scrollStep);
        invertV=new QCheckBox("Инвертировать вертикальную прокрутку");
        invertH=new QCheckBox("Инвертировать горизонтальную прокрутку");
        input->addRow(invertV);
        input->addRow(invertH);
        for (auto *box:{invertV,invertH}) connect(box,&QCheckBox::toggled,this,[this]{refresh();});
        connect(scrollStep,&QSpinBox::valueChanged,this,[this]{refresh();});
        authorize=new QPushButton("Разрешить ввод…");
        permission=new QLabel;
        permission->setWordWrap(true);
        input->addRow(authorize);
        input->addRow(permission);
        connect(authorize,&QPushButton::clicked,this,[this] {
            if (local || !saved.enabled || values()!=saved) return;
            authorize->setEnabled(false);
            auto msg=QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,"ToggleInput");
            msg.setAutoStartService(false);
            QDBusConnection::sessionBus().asyncCall(msg);
        });
        auto *geometry = page("Геометрия");
        field(geometry,"Центр по X",&Settings::x,200,1800,1);
        field(geometry,"Центр по Y",&Settings::y,200,1500,1);
        field(geometry,"Диаметр кольца",&Settings::diameter,400,1600,5);
        field(geometry,"Диаметр кнопки",&Settings::center,80,1500,5);
        auto *profiles=page("Профили");
        auto *selection=new QHBoxLayout;
        selection->addStretch();
        selection->addWidget(new QLabel("Профиль"));
        profile=new QComboBox;
        profile->setObjectName("profile");
        profile->setMinimumContentsLength(20);
        profile->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        selection->addWidget(profile);
        selection->addStretch();
        root->addLayout(selection);
        connect(profile,&QComboBox::currentIndexChanged,this,[this] {
            if (!filling) fill(values(),profile->currentData().toString());
        });
        auto *noteApps=new QLabel("Выберите профиль над вкладками. Для него меняются действия и включение меню. "
                                   "Порядок секторов, жесты и чувствительность общие.");
        noteApps->setWordWrap(true);
        profiles->addRow(noteApps);
        auto *id=new QLineEdit;
        id->setObjectName("appId");
        id->setMaxLength(136);
        id->setMinimumWidth(210);
        id->setPlaceholderText("Например, org.kde.kate");
        auto *add=new QPushButton("Добавить");
        add->setObjectName("addProfile");
        removeApp=new QPushButton("Удалить");
        removeApp->setObjectName("removeProfile");
        auto *appRow=new QHBoxLayout;
        appRow->addWidget(id);
        appRow->addWidget(add);
        profiles->addRow("ID приложения",appRow);
        appRow->addWidget(removeApp);
        profiles->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        connect(add,&QPushButton::clicked,this,[this,id,tabs] {
            auto key=Profiles::normalize(id->text());
            auto s=values();
            if (!Profiles::validId(key) || s.apps.contains(key) || s.apps.size()>=Profiles::limit) {
                QMessageBox::warning(widget(),"DialPad","Задайте уникальный ID латиницей. Допустимо до 32 приложений.");
                return;
            }
            s.apps.insert(key,Profile::from(s));
            fill(s,key);
            id->clear();
            tabs->setCurrentIndex(1);
        });
        connect(removeApp,&QPushButton::clicked,this,[this] {
            auto s=values();
            s.apps.remove(currentId);
            fill(s);
        });
        auto *files=new QHBoxLayout;
        for (bool importing:{true,false}) {
            auto *button=new QPushButton(importing ? "Импорт…" : "Экспорт…");
            files->addWidget(button);
            connect(button,&QPushButton::clicked,this,[this,importing]{transfer(importing);});
        }
        profiles->addRow(files);
        focusStatus=new QLabel;
        focusStatus->setWordWrap(true);
        profiles->addRow(focusStatus);
        root->addWidget(tabs);
        auto *note = new QLabel(local ? "Проверка мышью. «Применить» сохраняет только локальный профиль." :
           "Пока кольцо активно, курсор неподвижен. После выключения он работает со следующего касания. Жесты можно проверить мышью на схеме.");
        note->setWordWrap(true);
        root->addWidget(note);
        auto localMarker=local ? qEnvironmentVariable("PX13_DIAL_CONFIG")+".logging" : QString{};
        journal=new px13::JournalPanel("dial","DialPad",false,localMarker);
        root->addWidget(journal);
        journal->changed=[this]{refresh();};
        if (!local) {
            desktop=new DesktopActions(this);
            connect(desktop,&DesktopActions::changed,this,&DialModule::desktopOptions);
        }
        desktopOptions();
        load();
    }
    void load() override {
        journal->load();
        saved=Settings::load(&damagedApps,&revision);
        QSignalBlocker block(replaceApps);
        replaceApps->setChecked(false);
        replaceApps->setVisible(damagedApps);
        fill(saved);
    }
    void defaults() override { journal->defaults(); fill(Settings{}); }
    void save() override {
        auto s = values();
        if (auto error=profileError(s); !error.isEmpty()) {hint->setText(error);setNeedsSave(true);return;}
        if (s==saved && !replaceApps->isChecked()) {journal->saveUser(); refresh(); return;}
        if (damagedApps && !replaceApps->isChecked()) {
            hint->setText("Сначала восстановите настройки или подтвердите замену повреждённых данных.");
            setNeedsSave(true);
            return;
        }
        bool conflict=false;
        if (!s.valid() || !s.save(damagedApps,&revision,&conflict)) {
            if (conflict) {
                hint->setText("Файл настроек изменился или занят. Черновик оставлен на странице. «Сбросить» перечитает файл и отменит правки.");
                setNeedsSave(true);
                return;
            }
            if (!local) px13::userEvent("dial","Не удалось сохранить профиль",true);
            QMessageBox::warning(widget(),"DialPad",s.valid() ? "Не удалось записать параметры. Проверьте файл и перечитайте настройки." : hint->text());
            setNeedsSave(true);
            return;
        }
        const bool updateSession=damagedApps || saved.enabled || s.enabled;
        damagedApps=false;
        saved = s;
        replaceApps->hide();
        replaceApps->setChecked(false);
        journal->saveUser();
        if (!local) px13::userEvent("dial",QString("Профиль сохранён · включён %1 · подсветка %2 · шаг %3°")
                                  .arg(int(s.enabled)).arg(int(s.light)).arg(s.step));
        refresh();
        if (updateSession) startSession();
    }
};

K_PLUGIN_CLASS_WITH_JSON(DialModule, "metadata.json")
#include "module.moc"
