#pragma once
#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QTimer>
#include <QVariantMap>

// User session only. No persisted token, clipboard or screen capture.
class InputPortal final : public QObject {
    Q_OBJECT
public:
    enum Device : uint { Keyboard=1, Pointer=2 };
    enum Status { Idle, Pending, Granted, Denied, Failed };
    explicit InputPortal(QObject *parent=nullptr,QDBusConnection connection=QDBusConnection::sessionBus());
    ~InputPortal() override;
    void request(uint devices);
    void close();
    Status status() const { return state; }
    bool scroll(uint axis,int steps);
    bool shortcut(int value);
signals:
    void changed();
private slots:
    void response(uint code,const QVariantMap &data);
    void closed(const QVariantMap &);
private:
    enum Phase { Create, Select, Start } phase=Create;
    QDBusConnection bus;
    Status state=Idle;
    QString pending,session;
    uint mask=0;
    int inFlight=0;
    QTimer timeout;
    void begin(Phase next);
    void clearRequest();
    void finish(Status result);
    bool send(const QString &method,const QVariantList &args);
};
