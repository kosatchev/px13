#pragma once
#include "menu.h"
#include <QPainter>
#include <QPalette>

namespace Menu {
QString label(Item);
void paint(QPainter &,const QRectF &,const QPalette &,View);
}
