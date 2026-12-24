#pragma once
#include "dial.h"
#include <QDBusConnection>
#include <QObject>
#include <QStringList>

class DesktopActions final : public QObject {
    Q_OBJECT
    QDBusConnection bus;
    QStringList names;
    unsigned revision=0;
    uint count=0;
    void refresh();
private slots:
    void countChanged(uint value);
public:
    explicit DesktopActions(QObject *parent=nullptr,QDBusConnection connection=QDBusConnection::sessionBus());
    static QString id(Action);
    uint desktopCount() const { return count; }
    bool supports(Action a) const {return names.contains(id(a));}
    bool invoke(Event);
signals:
    void changed();
};
