// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QStandardPaths>
#include <QFileInfo>
#include <QString>
#include <systemd/sd-journal.h>

namespace px13 {
inline QString userMarker(const QString &id) {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)+"/px13/"+id+"-logging";
}
inline bool userLogging(const QString &id) {
    QFileInfo f(userMarker(id));
    return f.isFile() && !f.isSymLink();
}
inline void userEvent(const QString &id,const QString &text,bool error=false,bool forced=false) {
    if (error || forced || userLogging(id))
        (sd_journal_send)("SYSLOG_IDENTIFIER=px13-%s",id.toUtf8().constData(),
                          "PRIORITY=%i",error?3:5,"MESSAGE=%s",text.toUtf8().constData(),nullptr);
}
}
