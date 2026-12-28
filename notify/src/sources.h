// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "health.h"
#include <QObject>
#include <QSocketNotifier>
#include <QSet>
#include <memory>

struct sd_journal;

namespace notify {
// One fd for all paths. Select the affected name before reading any state.
// An atomic profile replacement must be observed even if no file existed.
class Files final : public QObject {
    Q_OBJECT
    int fd=-1;
    QMap<int,QSet<QByteArray>> names;
    std::unique_ptr<QSocketNotifier> socket;
    void subscribe();
    void receive();
public:
    Files();
    ~Files() override;
    bool available() const { return socket!=nullptr; }
signals:
    void changed();
    void keyboardRemoved();
};

class Kernel final : public QObject {
    Q_OBJECT
    sd_journal *journal=nullptr;
    std::unique_ptr<QSocketNotifier> socket;
    Evidence &evidence;
    void drain();
    bool consume();
public:
    explicit Kernel(Evidence &state);
    ~Kernel() override;
signals:
    void changed();
};
}
