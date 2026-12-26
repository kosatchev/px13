// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "menu.h"
#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>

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

    QRectF pad() const;
    void sample(QPointF pos,bool down);
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void paintEvent(QPaintEvent *) override;
public:
    explicit Preview(QWidget *parent);
    void reset(Settings s);
};
