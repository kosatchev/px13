// SPDX-License-Identifier: GPL-2.0-or-later
#include "preview.h"
#include "radial.h"
#include <QMouseEvent>

QRectF Preview::pad() const {
    const double room=settings.menu ? width()*.59 : width();
    const double w = std::min(room-24., (height()-24.) * 3911/2382);
    return {(room-w)/2, (height()-w*2382/3911)/2, w, w*2382/3911};
}

void Preview::sample(QPointF pos, bool down) {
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

Preview::Preview(QWidget *parent) : QWidget(parent) {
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

void Preview::reset(Settings s) {
    menuTimer.stop();
    menu.reset();
    tick.stop();
    settings = s;
    dial = Dial(s);
    pressed = false;
    feedback.clear();
    update();
}

void Preview::mousePressEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton) sample(e->position(), true);
}

void Preview::mouseMoveEvent(QMouseEvent *e) {
    if (pressed) sample(e->position(), true);
}

void Preview::mouseReleaseEvent(QMouseEvent *e) {
    if (pressed && e->button() == Qt::LeftButton) { sample(e->position(), false); update(); }
}

void Preview::paintEvent(QPaintEvent *) {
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
