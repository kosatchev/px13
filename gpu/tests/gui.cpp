// SPDX-License-Identifier: GPL-2.0-or-later
#include <KPluginFactory>
#include <KPluginMetaData>
#include <QApplication>
#include <QDebug>

// Load the shipped factory. Instantiating the actual KCM would read the host's
// configuration, and showing it would open GPU telemetry.
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    if (argc!=2) return 1;
    KPluginMetaData meta(QString::fromLocal8Bit(argv[1]));
    if (!meta.isValid() || meta.value("X-KDE-System-Settings-Parent-Category")!="px13"
        || meta.version()!=PX13_VERSION || meta.pluginId()!="kcm_px13_gpu") return 2;
    auto factory=KPluginFactory::loadFactory(meta);
    if (!factory.plugin) {
        qCritical()<<factory.errorString;
        return 3;
    }
    qInfo()<<"PASS KDE factory"<<meta.pluginId()<<meta.version();
}
