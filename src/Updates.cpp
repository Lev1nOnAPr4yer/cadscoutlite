#include "Updates.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QMessageBox>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QVersionNumber>
#include <memory>

namespace Updates {
namespace {
const QString kAvailable = "updates/available";
const QString kNotified = "updates/notified";

QString helper() {
    return QDir(QCoreApplication::applicationDirPath()).filePath("CADscoutUpdate.exe");
}

bool newer(const QString& candidate, const QString& installed) {
    static const QRegularExpression version(R"(^[0-9]+\.[0-9]+\.[0-9]+$)");
    return version.match(candidate).hasMatch() &&
           QVersionNumber::fromString(candidate) > QVersionNumber::fromString(installed);
}

void showAvailable(QToolButton* button, const QString& version) {
    button->setToolTip("Update to CADscout " + version);
    button->setAccessibleName(button->toolTip());
    button->show();
}

void download(QToolButton* button) {
    const QString version = QSettings().value(kAvailable).toString();
    if (!newer(version, CADSCOUT_VERSION)) return;
    auto dir = std::make_shared<QTemporaryDir>(QDir::tempPath() + "/CADscoutUpdate-XXXXXX");
    if (!dir->isValid()) {
        QMessageBox::warning(button, "CADscout update", "Cannot create a temporary folder for the download.");
        return;
    }
    const QString zip = QDir::toNativeSeparators(dir->filePath("CADscout.zip"));
    auto* progress = new QProgressDialog("Downloading and verifying CADscout " + version + " from GitHub…",
                                         "Cancel", 0, 0, button->window());
    progress->setWindowTitle("CADscout update");
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(0);
    progress->setMinimumWidth(400);
    button->setEnabled(false);
    auto* process = new QProcess(progress);
    QObject::connect(progress, &QProgressDialog::canceled, process, &QProcess::kill);
    auto finish = [button, progress, dir, version, zip](bool ok) {
        const bool cancelled = progress->wasCanceled();
        progress->hide();
        progress->deleteLater();
        button->setEnabled(true);
        if (cancelled) return;
        if (ok && QProcess::startDetached(helper(), {"--finish", version, zip, QString::number(QCoreApplication::applicationPid())},
                                           QCoreApplication::applicationDirPath())) {
            dir->setAutoRemove(false);  // the helper removes the ZIP after installation
            button->window()->close();
            return;
        }
        QMessageBox::warning(button, "CADscout update",
            "The update could not be downloaded, verified or started. Your installation is unchanged. "
            "Try again later or download the ZIP from GitHub.");
    };
    QObject::connect(process, &QProcess::errorOccurred, button, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish(false);
    });
    QObject::connect(process, &QProcess::finished, button, [finish](int code, QProcess::ExitStatus status) {
        finish(status == QProcess::NormalExit && code == 0);
    });
    progress->show();
    process->start(helper(), {"--download", version, zip});
}

void prompt(QToolButton* button) {
    const QString version = QSettings().value(kAvailable).toString();
    QMessageBox question(QMessageBox::Information, "New version available",
                         "CADscout " + version + " is available.", QMessageBox::NoButton, button->window());
    question.setInformativeText("Update will download the ZIP from GitHub, replace the program files and restart CADscout. "
                                "Close other CADscout windows first. Windows may ask for administrator approval.");
    auto* update = question.addButton("Update", QMessageBox::AcceptRole);
    auto* later = question.addButton("Later", QMessageBox::RejectRole);
    question.setDefaultButton(later);
    question.exec();
    if (question.clickedButton() == update) download(button);
}

void checked(QToolButton* button, const QString& version) {
    if (!newer(version, CADSCOUT_VERSION)) return;
    // Opening several files from Explorer can launch several processes together.
    QDir data(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    if (!data.mkpath(".")) return;
    QLockFile lock(data.filePath("update-notice.lock"));
    if (!lock.tryLock(500)) return;
    QSettings settings;
    settings.sync();
    if (newer(settings.value(kAvailable).toString(), version)) return;
    settings.setValue(kAvailable, version);
    showAvailable(button, version);
    if (!newer(version, settings.value(kNotified).toString())) return;
    settings.setValue(kNotified, version);
    settings.sync();
    lock.unlock();
    prompt(button);
}
}  // namespace

void attach(QToolButton* button) {
    button->hide();
    QObject::connect(button, &QToolButton::clicked, button, [button] { prompt(button); });
    QTimer::singleShot(1000, button, [button] {
        if (QCoreApplication::arguments().contains("--screenshot") || !QFileInfo::exists(helper())) return;
        const QString known = QSettings().value(kAvailable).toString();
        if (newer(known, CADSCOUT_VERSION)) showAvailable(button, known);
        auto* check = new QProcess(button);
        QObject::connect(check, &QProcess::errorOccurred, check, [check](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) check->deleteLater();
        });
        QObject::connect(check, &QProcess::finished, button, [button, check](int code, QProcess::ExitStatus status) {
            check->deleteLater();
            if (status == QProcess::NormalExit && code == 0)
                checked(button, QString::fromUtf8(check->readAllStandardOutput()).trimmed());
        });
        QTimer::singleShot(15000, check, &QProcess::kill);
        check->start(helper(), {"--check"});
    });
}
}  // namespace Updates
