// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QDBusConnection>
#include <QDBusMessage>

namespace battery {
inline void refreshPowerDevil(QDBusConnection bus) {
    auto message=QDBusMessage::createMethodCall("org.kde.Solid.PowerManagement",
        "/org/kde/Solid/PowerManagement","org.kde.Solid.PowerManagement","refreshStatus");
    message.setAutoStartService(false);
    bus.call(message,QDBus::NoBlock);
}
}
