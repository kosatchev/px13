#include "dial.h"
#include <KCModule>
#include <KPluginFactory>
#include <QElapsedTimer>
#include <QFormLayout>
#include <QLabel>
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
    QElapsedTimer clock;
    QTimer tick;
    QString feedback;
    QPointF pointer;
    bool pressed = false;

    QRectF pad() const {
        const double w = std::min(width()-24., (height()-24.) * 3911/2382);
        return {(width()-w)/2, (height()-w*2382/3911)/2, w, w*2382/3911};
    }
    void sample(QPointF pos, bool down) {
        const bool active = dial.active();
        pointer = (pos-pad().topLeft()) * (3911 / pad().width());
        pressed = down;
        auto event = dial.sample(qRound(pointer.x()), qRound(pointer.y()), down, clock.elapsed());
        if (!event.isEmpty()) feedback = event;
        else if (active && !dial.active()) feedback = "Таймер истёк";
        if (!event.isEmpty() || down || active != dial.active() || !tick.isActive()) update();
    }
public:
    explicit Preview(QWidget *parent) : QWidget(parent) {
        setMinimumSize(310, 196);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setCursor(Qt::PointingHandCursor);
        setAccessibleName("Проверка сенсорного кольца мышью");
        clock.start();
        connect(&tick, &QTimer::timeout, this, [this] {
            if (!pressed && dial.active()) sample({}, false);
        });
        tick.start(250);
    }
    void reset(Settings s) {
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
        const auto radius = settings.diameter*scale/2;
        const auto button = settings.center*scale/2;
        QColor fill = accent;
        fill.setAlpha(dial.active() ? 60 : 16);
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
        p.setPen(palette().text().color());
        p.drawText(rect.adjusted(0,0,0,-12), Qt::AlignBottom|Qt::AlignHCenter,
                   feedback.isEmpty() ? "Удерживайте верхний правый угол" : feedback);
        if (pressed) {
            p.setBrush(accent);
            p.drawEllipse(rect.topLeft()+pointer*scale,5,5);
        }
    }
};

class DialModule final : public KCModule {
    Q_OBJECT
    Settings saved;
    struct Field { int Settings::*member; QSpinBox *control; };
    QList<Field> fields;
    Preview *preview;
    QLabel *hint;
    bool filling = false;

    Settings values() const {
        Settings s;
        for (auto f : fields) s.*f.member = f.control->value();
        return s;
    }
    void refresh() {
        if (filling) return;
        auto s = values();
        bool valid = s.valid();
        setNeedsSave(s != saved);
        setRepresentsDefaults(s == Settings{});
        hint->setText(valid ? "Проверьте жесты мышью на схеме. Удерживайте угол и отпустите, затем нажмите центр или проведите по кольцу. Звук и подсветка не изменятся."
                            : "Проверьте геометрию. Кольцо должно помещаться на тачпаде, а кнопка должна быть меньше кольца.");
        preview->setEnabled(valid);
        if (valid) preview->reset(s);
    }
    void fill(Settings s) {
        filling = true;
        for (auto f : fields) f.control->setValue(s.*f.member);
        filling = false;
        refresh();
    }
    void field(QFormLayout *form, QString name, int Settings::*member,
               int lo, int hi, int step, QString unit = {}) {
        auto *box = new QSpinBox;
        box->setRange(lo,hi);
        box->setSingleStep(step);
        box->setSuffix(unit);
        if (member == &Settings::idleSec) box->setSpecialValueText("Отключён");
        fields.append({member,box});
        form->addRow(name,box);
        connect(box,&QSpinBox::valueChanged,this,[this]{refresh();});
    }
public:
    DialModule(QObject *parent, const KPluginMetaData &data) : KCModule(parent,data) {
        auto *root = new QVBoxLayout(widget());
        auto *device = new QLabel(devicePath().isEmpty() ? "Тачпад не найден · доступна проверка мышью"
            : "ProArt PX13   ·   PixArt 093A:3034   ·   " + devicePath());
        device->setWordWrap(true);
        root->addWidget(device);
        preview = new Preview(widget());
        root->addWidget(preview,1);
        hint = new QLabel;
        hint->setWordWrap(true);
        root->addWidget(hint);
        auto *tabs = new QTabWidget;
        auto page = [tabs](QString name) {
            auto *panel = new QWidget;
            tabs->addTab(panel,name);
            auto *form = new QFormLayout(panel);
            form->setFormAlignment(Qt::AlignHCenter|Qt::AlignVCenter);
            form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
            return form;
        };
        auto *gestures = page("Жесты");
        field(gestures,"Шаг вращения",&Settings::step,5,180,5,"°");
        field(gestures,"Минимальное касание центра",&Settings::tapMs,0,1000,10," мс");
        field(gestures,"Удержание правого угла",&Settings::holdMs,100,5000,100," мс");
        field(gestures,"Таймер бездействия",&Settings::idleSec,0,600,5," с");
        auto *geometry = page("Геометрия");
        field(geometry,"Центр по X",&Settings::x,200,1800,1);
        field(geometry,"Центр по Y",&Settings::y,200,1500,1);
        field(geometry,"Диаметр кольца",&Settings::diameter,400,1600,5);
        field(geometry,"Диаметр кнопки",&Settings::center,80,1500,5);
        root->addWidget(tabs);
        auto *note = new QLabel("Версия 0.1 · Параметры используются в диагностике PX13 при следующем запуске.");
        note->setWordWrap(true);
        root->addWidget(note);
        load();
    }
    void load() override { saved = Settings::load(); fill(saved); }
    void defaults() override { fill(Settings{}); }
    void save() override {
        auto s = values();
        if (!s.valid() || !s.save()) {
            QMessageBox::warning(widget(),"DialPad",s.valid() ? "Не удалось записать параметры." : hint->text());
            setNeedsSave(true);
            return;
        }
        saved = s;
        refresh();
    }
};

K_PLUGIN_CLASS_WITH_JSON(DialModule, "metadata.json")
#include "module.moc"
