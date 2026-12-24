#include "radial.h"
#include <QPainterPath>
#include <cmath>
#include <numbers>

namespace Menu {
QString label(Item item) {
    switch (item) {
    case Item::Volume: return "Громкость";
    case Item::Brightness: return "Яркость";
    case Item::Tracks: return "Треки";
    case Item::Custom: return "Мои действия";
    case Item::Vertical: return "Вверх / вниз";
    case Item::Horizontal: return "Влево / вправо";
    case Item::Windows: return "Окна";
    case Item::Desktops: return "Рабочие столы";
    case Item::First: return "Основные";
    case Item::Second: return "Другие";
    case Item::Back: return "Назад";
    default: return {};
    }
}
static void icon(QPainter &p,Item item,QColor color) {
    p.save();
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(color,2.4,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    switch (item) {
    case Item::Volume:
        p.drawPolygon(QPolygonF{{-13,-4},{-8,-4},{-1,-10},{-1,10},{-8,4},{-13,4}});
        for (int r:{8,13}) p.drawArc(QRectF(-r,-r,2*r,2*r),-42*16,84*16);
        break;
    case Item::Brightness:
        p.drawEllipse(QPointF(),6,6);
        for (int i=0;i<8;i++) {p.drawLine(0,10,0,13);p.rotate(45);}
        break;
    case Item::Tracks:
        p.drawPolygon(QPolygonF{{-9,-10},{5,0},{-9,10}});
        p.drawLine(10,-10,10,10);
        break;
    case Item::Custom:
        for (int y:{-8,0,8}) {
            int x=y==0 ? 5 : -5;
            p.drawLine(-12,y,x-3,y);p.drawLine(x+3,y,12,y);
            p.drawEllipse(QPointF(x,y),2.8,2.8);
        }
        break;
    case Item::Horizontal:
    case Item::Vertical:
        if (item==Item::Horizontal) p.rotate(90);
        p.drawLine(0,-12,0,12);
        for (int d:{-1,1}) {
            p.drawLine(-6,6*d,0,12*d);
            p.drawLine(6,6*d,0,12*d);
        }
        break;
    case Item::Windows:
        p.drawRoundedRect(QRectF(-12,-10,17,14),2,2);
        p.drawRoundedRect(QRectF(-5,-4,17,14),2,2);
        break;
    case Item::Desktops:
        p.drawRoundedRect(QRectF(-13,-10,26,17),2,2);
        p.drawLine(0,7,0,11);
        p.drawLine(-6,11,6,11);
        break;
    case Item::First:
    case Item::Second:
        for (int x:{-6,6}) for (int y:{-6,6}) {
            p.setBrush((item==Item::First)==(y<0) ? QBrush(color) : QBrush(Qt::NoBrush));
            p.drawRoundedRect(QRectF(x-4,y-4,8,8),2,2);
        }
        break;
    case Item::Back:
        p.drawLine(-11,0,11,0);
        p.drawLine(-11,0,-2,-9);
        p.drawLine(-11,0,-2,9);
        break;
    default: break;
    }
    p.restore();
}
void paint(QPainter &p,const QRectF &bounds,const QPalette &palette,View view) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(bounds.center());
    const double scale=qMin(bounds.width(),bounds.height())/328.;
    p.scale(scale,scale);
    const auto accent=palette.highlight().color();
    const auto text=palette.windowText().color();
    const auto bg=palette.window().color();
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0,0,0,38));
    p.drawEllipse(QPointF(0,3),160,160);
    p.setBrush(bg);
    p.setPen(QPen(palette.mid().color(),1));
    p.drawEllipse(QPointF(),158,158);
    const double step=360./view.size;
    for (int i=0;i<view.size;i++) {
        const double a=90-step*i, angle=a*std::numbers::pi/180.;
        QPainterPath wedge;
        wedge.arcMoveTo({-151,-151,302,302},a-step/2+1);
        wedge.arcTo({-151,-151,302,302},a-step/2+1,step-2);
        wedge.arcTo({-72,-72,144,144},a+step/2-1,2-step);
        wedge.closeSubpath();
        p.setPen(Qt::NoPen);
        p.fillPath(wedge,i==view.index ? accent : palette.alternateBase().color());
        p.save();
        p.translate(111*std::cos(angle),-111*std::sin(angle));
        icon(p,view.items[i],i==view.index ? palette.highlightedText().color() : text);
        p.restore();
    }
    QFont f=p.font();
    f.setBold(true);
    f.setPixelSize(16);
    p.setFont(f);
    p.setPen(text);
    p.drawText(QRectF(-68,-24,136,30),Qt::AlignCenter,label(view.current()));
    f.setBold(false);
    f.setPixelSize(12);
    p.setFont(f);
    p.drawText(QRectF(-64,4,128,24),Qt::AlignCenter,view.current()>=Item::First ? "Перейти" : "Выбрать");
    p.restore();
}
}
