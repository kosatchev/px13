// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "LogMarker.h"
#include "JournalEvents.h"
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileSystemWatcher>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QTimer>
#include <QVBoxLayout>
#include <functional>

namespace px13 {
inline QStringList journalArgs(const QString &id) {
    QStringList args{"--no-pager","--output=short-iso-precise","--lines=500"};
    if (id=="battery") {
        args << "--grep=PX13: .*BAT0|BAT0 watch ready" << "_TRANSPORT=kernel" << "+"
             << "_SYSTEMD_UNIT=px13-battery-watch.service" << "+";
    } else if (id=="gpu") {
        args << "_SYSTEMD_UNIT=px13-gpud.service" << "+";
    } else if (id=="dial") {
        args << "SYSLOG_IDENTIFIER=px13-dial-worker" << "+";
    }
    return args << "SYSLOG_IDENTIFIER=px13-"+id;
}
inline bool saveLog(const QString &path,const QByteArray &data) {
    QSaveFile out(path);
    return out.open(QIODevice::WriteOnly) &&
        out.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner) &&
        out.write(data)==data.size() && out.commit();
}

class Q_DECL_HIDDEN JournalPanel final : public QWidget {
    QString id,title,marker;
    bool systemWide;
    bool local;
    QCheckBox *enabled;
    QPushButton *view,*save;
    QLabel *notice;
    QFileSystemWatcher changes;
    bool saved=false;
    void exportText(const QByteArray &data) {
        auto path=QFileDialog::getSaveFileName(this,"Экспорт журнала · "+title,
                                              "px13-"+id+".txt","Текстовые файлы (*.txt)");
        if (!path.isEmpty() && !saveLog(path,data))
            QMessageBox::warning(this,"Экспорт журнала","Не удалось сохранить файл.");
    }
    void display(const QByteArray &data,const QString &warning) {
        auto *dialog=new QDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle("Журнал · "+title);
        auto *layout=new QVBoxLayout(dialog);
        auto *summary=new QLabel(warning.isEmpty() ?
            "До 500 последних доступных записей" : warning);
        summary->setWordWrap(true);
        summary->setTextFormat(Qt::PlainText);
        layout->addWidget(summary);
        auto *content=new QPlainTextEdit;
        content->setReadOnly(true);
        content->setPlainText(QString::fromUtf8(data));
        content->moveCursor(QTextCursor::End);
        layout->addWidget(content);
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Close);
        auto *exportButton=buttons->addButton("Экспортировать…",QDialogButtonBox::ActionRole);
        exportButton->setEnabled(!data.isEmpty());
        connect(exportButton,&QPushButton::clicked,this,[this,data]{exportText(data);});
        connect(buttons,&QDialogButtonBox::rejected,dialog,&QDialog::close);
        layout->addWidget(buttons);
        dialog->resize(780,480);
        dialog->show();
    }
    void fetch(bool write) {
        if (local) return;
        view->setEnabled(false);
        save->setEnabled(false);
        auto *p=new QProcess(this);
        auto finish=[this,p,write](QString error) {
            p->deleteLater();
            view->setEnabled(true);
            save->setEnabled(true);
            auto data=p->readAllStandardOutput();
            if (data.isEmpty() && error.isEmpty()) error="Нет доступных записей для этого модуля.";
            if (error.isEmpty() && !p->readAllStandardError().isEmpty())
                error="Возможен неполный результат. Показаны записи, доступные вашему пользователю.";
            if (write && error.isEmpty()) exportText(data);
            else display(data,error);
        };
        connect(p,&QProcess::errorOccurred,this,[finish](QProcess::ProcessError e){
            if (e==QProcess::FailedToStart) finish("Не удалось запустить journalctl.");
        });
        connect(p,&QProcess::finished,this,[finish](int rc,QProcess::ExitStatus exit){
            finish(exit==QProcess::NormalExit && rc==0 ? QString{} :
                "Журнал недоступен или нет подходящих записей. Проверьте права на чтение.");
        });
        QTimer::singleShot(10000,p,[p]{if (p->state()!=QProcess::NotRunning) p->kill();});
        p->start("/usr/bin/journalctl",journalArgs(id));
    }
    void watchMarker() {
        // A second editor may create the settings directory for the first
        // time. Watch the closest existing parent without creating anything.
        QString path=QFileInfo(marker).absolutePath();
        QStringList missing;
        while (!QDir(path).exists()) {
            const auto parent=QFileInfo(path).absolutePath();
            if (parent==path) return;
            missing.prepend(path);
            path=parent;
        }
        // Check descendants again after subscribing to their parent to
        // cover a mkdir racing with addPath(). Keep only one watch.
        missing.prepend(path);
        for (const auto &dir:missing) {
            const auto previous=changes.directories();
            if (previous.contains(dir)) continue;
            if (!QDir(dir).exists() || !changes.addPath(dir)) break;
            if (!previous.isEmpty()) changes.removePaths(previous);
        }
    }
    void readMarker() {
        watchMarker();
        saved=enabledAt(marker.toStdString());
    }
public:
    std::function<void()> changed;
    bool dirty() const { return saved!=enabled->isChecked(); }
    bool requested() const { return enabled->isChecked(); }
    QString mode() const { return requested() ? "on" : "off"; }
    void syncMarker() {
        // The baseline follows the file, even when the editor has a draft.
        // Only a previously clean form follows the new value automatically.
        const bool keepDraft=dirty(),previous=saved;
        readMarker();
        if (previous==saved) return;
        if (!keepDraft) enabled->setChecked(saved);
        if (!dirty()) notice->hide();
        if (changed) changed();
    }
    void freeze(bool busy) {
        enabled->setEnabled(!busy);
        // A directory notification delivered during authorization or a
        // trial need not be repeated. Keep any local logging draft intact.
        if (!busy) syncMarker();
    }
    void load() {
        readMarker();
        enabled->setChecked(saved);
        notice->hide();
    }
    void defaults() { readMarker(); enabled->setChecked(false); notice->hide(); }
    bool confirm() {
        readMarker();
        if (dirty()) {
            notice->setText("Изменение журнала не подтверждено. Повторите сохранение.");
            notice->show();
            return false;
        }
        notice->hide();
        return true;
    }
    bool saveUser() {
        if (!dirty()) return true;
        if (!local && systemWide) return false;
        try {
            if (requested() && !QDir().mkpath(QFileInfo(marker).absolutePath()))
                throw std::runtime_error("Не удалось создать каталог настройки журнала.");
            diagnosticsAt(marker.toStdString(),requested());
            if (!local) userEvent(id,requested()?"Подробная запись включена":"Подробная запись выключена",false,true);
            return confirm();
        } catch (const std::exception &e) {
            notice->setText(QString::fromUtf8(e.what()));
            notice->show();
            return false;
        }
    }
    JournalPanel(QString key,QString name,bool system=false,QString localFile={})
        : id(key),title(name),systemWide(system),local(!localFile.isEmpty()) {
        marker=local ? localFile : systemWide ? "/etc/px13/"+id+"-diagnostics" : userMarker(id);
#ifdef PX13_JOURNAL_TEST
        if (!local) marker=QDir::current().filePath(id+"-diagnostics");
#endif
        auto *layout=new QVBoxLayout(this);
        layout->setContentsMargins(0,0,0,0);
        layout->setSpacing(4);
        enabled=new QCheckBox("Вести подробный журнал событий");
        enabled->setObjectName("logging");
        auto info=systemWide ? "Для всего компьютера. Нужны права администратора. " : "Для вашего пользователя. ";
        enabled->setToolTip(QString(info)+"Сохраняется по кнопке «Применить». Ошибки записываются всегда.");
        layout->addWidget(enabled,0,Qt::AlignHCenter);
        auto *row=new QHBoxLayout;
        row->addStretch();
        view=new QPushButton("Открыть журнал");
        view->setObjectName("openJournal");
        save=new QPushButton("Экспортировать…");
        save->setObjectName("exportJournal");
        for (auto *b:{view,save}) {
            b->setEnabled(!local);
            b->setToolTip(local ? "В локальном режиме системный журнал недоступен." :
                                  "Последние 500 доступных записей этого модуля.");
            row->addWidget(b);
        }
        row->addStretch();
        layout->addLayout(row);
        notice=new QLabel;
        notice->setTextFormat(Qt::PlainText);
        notice->setAlignment(Qt::AlignCenter);
        notice->setWordWrap(true);
        notice->hide();
        layout->addWidget(notice);
        connect(&changes,&QFileSystemWatcher::directoryChanged,this,[this] {
            if (enabled->isEnabled()) syncMarker();
        });
        connect(enabled,&QCheckBox::clicked,this,[this]{
            // The event loop may still have the directory change queued.
            readMarker();
            notice->hide();
            if (changed) changed();
        });
        connect(view,&QPushButton::clicked,this,[this]{fetch(false);});
        connect(save,&QPushButton::clicked,this,[this]{fetch(true);});
        load();
    }
};
}
