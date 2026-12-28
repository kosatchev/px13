// SPDX-License-Identifier: GPL-2.0-or-later
#include "sources.h"
#include <QFileInfo>
#include <QTimer>
#include <sys/inotify.h>
#include <systemd/sd-journal.h>
#include <unistd.h>

namespace notify {
Files::Files() {
    fd=inotify_init1(IN_NONBLOCK|IN_CLOEXEC);
    if (fd<0) return;
    subscribe();
    socket=std::make_unique<QSocketNotifier>(fd,QSocketNotifier::Read);
    connect(socket.get(),&QSocketNotifier::activated,this,&Files::receive);
}
Files::~Files() {
    socket.reset();
    if (fd>=0) close(fd);
}

void Files::subscribe() {
    constexpr auto mask=IN_CREATE|IN_MOVED_TO|IN_DELETE|IN_MOVED_FROM|IN_CLOSE_WRITE|
                        IN_MODIFY|IN_ATTRIB|IN_MOVE_SELF|IN_DELETE_SELF|IN_ONLYDIR;
    QMap<int,QSet<QByteArray>> next;
    for (const auto &path:watchedFiles()) {
        auto file=path;
        bool retried=false;
        for (;;) {
            const QFileInfo target(file);
            const auto directory=target.absolutePath();
            const auto wd=inotify_add_watch(fd,QFile::encodeName(directory),mask);
            if (wd>=0) {
                next[wd].insert(QFile::encodeName(target.fileName()));
                // A missing component may have appeared while we installed the watch.
                if (!retried && file!=path && target.isDir()) {
                    retried=true;
                    file=path;
                    continue;
                }
                break;
            }
            if (directory==file) break;
            file=directory;
        }
    }
    for (int wd:names.keys()) if (!next.contains(wd)) inotify_rm_watch(fd,wd);
    names=std::move(next);
}

void Files::receive() {
    bool relevant=false,refresh=false;
    alignas(inotify_event) char data[16384];
    for (;;) {
        auto n=read(fd,data,sizeof(data));
        if (n<0 && errno==EINTR) continue;
        if (n<=0) break;
        for (ssize_t pos=0;pos<n;) {
            const auto *event=reinterpret_cast<const inotify_event*>(data+pos);
            pos+=sizeof(*event)+event->len;
            if (event->mask&IN_Q_OVERFLOW) { relevant=refresh=true; continue; }
            const auto it=names.constFind(event->wd);
            if (it==names.cend()) continue;
            if (!event->len) {
                if (event->mask&(IN_MOVE_SELF|IN_DELETE_SELF|IN_IGNORED)) {
                    if (it.value().contains("px13_steps")) emit keyboardRemoved();
                    relevant=refresh=true;
                }
                continue;
            }
            if (!it.value().contains(event->name)) continue;
            relevant=true;
            if (event->mask&(IN_DELETE|IN_MOVED_FROM|IN_CREATE|IN_MOVED_TO)) refresh=true;
        }
    }
    if (refresh) subscribe();
    if (relevant) emit changed();
}

Kernel::Kernel(Evidence &state):evidence(state) {
#ifndef PX13_FIXTURE
    // No kmsg, sudo, journal subprocess or access to older boots. If KDE's
    // user cannot see the system journal, the attribute checks still work.
    sd_id128_t boot;
    char id[SD_ID128_STRING_MAX];
    if (sd_id128_get_boot(&boot)<0 ||
        sd_journal_open(&journal,SD_JOURNAL_LOCAL_ONLY|SD_JOURNAL_SYSTEM)<0 ||
        sd_journal_add_match(journal,"_TRANSPORT=kernel",0)<0 ||
        sd_journal_add_match(journal,QByteArray("_BOOT_ID=")+sd_id128_to_string(boot,id),0)<0)
        return;
    const auto fd=sd_journal_get_fd(journal);
    if (fd<0 || sd_journal_seek_tail(journal)<0) return;
    socket=std::make_unique<QSocketNotifier>(fd,QSocketNotifier::Read);
    connect(socket.get(),&QSocketNotifier::activated,this,[this] {
        const auto result=sd_journal_process(journal);
        if (result<0) {socket->setEnabled(false); return;}
        if (result!=SD_JOURNAL_NOP) drain();
    });
    if (sd_journal_previous_skip(journal,4096)>0) consume();
    drain();
#endif
}
Kernel::~Kernel() {
    socket.reset();
    sd_journal_close(journal);
}
bool Kernel::consume() {
    const void *value=nullptr;
    size_t n=0;
    if (sd_journal_get_data(journal,"MESSAGE",&value,&n)<0 || n<8) return false;
    return evidence.consume(QByteArray::fromRawData(static_cast<const char*>(value)+8,qMin(n-8,size_t(512))));
}
void Kernel::drain() {
    bool found=false;
    int count=0;
    while (count<512 && sd_journal_next(journal)>0) {
        found|=consume();
        ++count;
    }
    if (found) emit changed();
    if (count==512) QTimer::singleShot(0,this,&Kernel::drain);
}
}
