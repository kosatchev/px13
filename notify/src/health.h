// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QList>
#include <QMap>
#include <QSet>
#include <QStringList>

namespace notify {
struct Issue {
    QString key, title, reason, next;
    int grace=5000;
};
struct Report {
    QList<Issue> issues;
    QStringList facts;
    QSet<QString> keys() const {
        QSet<QString> result;
        for (const auto &issue:issues) result.insert(issue.key);
        return result;
    }
};

// Only facts the public driver attributes cannot express. Never forward
// journal text, executable names or PIDs to the desktop.
struct Evidence {
    enum Fallback { None, Firmware, Method, Unstable };
    Fallback fallback=None;
    bool pwmFault=false;
    bool kernelVisible=false;
    int dial=-1;
    bool dialWasRunning=false;
    bool gpuAbsent=false, batteryInactive=false;
    bool consume(const QByteArray &line);
};

Report inspect(const Evidence &evidence);
QStringList watchedFiles();

// A new or changed fault needs an independent read after a grace period.
// Keys identify a cause, not a changing percentage or a log record.
class Episodes {
    QMap<QString,qint64> since;
    QSet<QString> delivered;
    QMap<QString,qint64> last;
public:
    struct Result {
        QList<Issue> ready;
        int checkIn=-1;
    };
    Result update(const Report &report,qint64 now);
    void acknowledge(const QList<Issue> &issues,qint64 now);
    void suspend() { since.clear(); }
};
}
