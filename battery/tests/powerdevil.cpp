#include "powerdevil.h"
#include <QCoreApplication>
#include <QTimer>
class MockPowerDevil final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface","org.kde.Solid.PowerManagement")
public slots:
    void refreshStatus() { QCoreApplication::exit(0); }
};
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    if (argc!=2 || !QByteArray(argv[1]).startsWith("unix:path=")) return 1;
    auto mock=QDBusConnection::connectToBus(argv[1],"mock");
    auto sender=QDBusConnection::connectToBus(argv[1],"sender");
    MockPowerDevil obj;
    if (!mock.registerObject("/org/kde/Solid/PowerManagement",&obj,QDBusConnection::ExportAllSlots)
        || !mock.registerService("org.kde.Solid.PowerManagement") || !sender.isConnected()) return 2;
    QTimer::singleShot(0,&app,[&]{battery::refreshPowerDevil(sender);});
    QTimer::singleShot(3000,&app,[]{QCoreApplication::exit(3);});
    return app.exec();
}
#include "powerdevil.moc"
