// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "JournalPanel.h"
#include <KCModule>
#include <QCoreApplication>
#include <QProcess>

namespace px13 {
// The page owns its draft and validates the result of its helper. These
// transitions are shared by all pages, including the synchronous DialPad.
class Q_DECL_HIDDEN SettingsModule : public KCModule {
    bool pending=false;
    bool reload=false;
    virtual void readSettings()=0;
    virtual void defaultSettings()=0;
    virtual void writeSettings()=0;
protected:
    using KCModule::KCModule;
    JournalPanel *journal=nullptr;
    void updateState(bool edited,bool defaults) {
        setNeedsSave(edited || (journal && journal->dirty()));
        setRepresentsDefaults(defaults && (!journal || !journal->requested()));
    }
    bool busy() const { return pending; }
    void beginOperation() {
        Q_ASSERT(!pending);
        pending=true;
        journal->freeze(true);
    }
    // Complete validation before unfreezing. A reset during authorization
    // must read the resulting profile, never a pre-commit snapshot.
    void finishOperation() {
        pending=false;
        journal->freeze(false);
        if (reload) load();
    }
    // Closing a KCM must not terminate a helper restoring the device.
    // Deliver errors to the page only while it is alive.
    template<class Failed>
    QProcess *helperProcess(Failed failed) {
        auto *proc=new QProcess(QCoreApplication::instance());
        connect(proc,&QProcess::errorOccurred,proc,[proc](auto error) {
            if (error==QProcess::FailedToStart) proc->deleteLater();
        });
        connect(proc,&QProcess::errorOccurred,this,[failed](auto error) {
            if (error==QProcess::FailedToStart) failed();
        });
        connect(proc,&QProcess::finished,proc,&QObject::deleteLater);
        return proc;
    }
public:
    void load() final {
        if (pending) {reload=true; return;}
        reload=false;
        journal->load();
        readSettings();
    }
    void defaults() final {
        if (pending) return;
        journal->defaults();
        defaultSettings();
    }
    void save() final {
        if (pending) return;
        journal->syncMarker();
        writeSettings();
    }
};
}
