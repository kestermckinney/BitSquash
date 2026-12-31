#include "MainWindow.h"

#include "Preferences.h"

#include <QDesktopServices>
#include <QCoreApplication>
#include <QDateTime>
#include <QInputDialog>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QSettings>
#include <QVersionNumber>
#include <QtGlobal>

namespace bs {

void MainWindow::checkForUpdates(bool manual) {
#ifndef Q_OS_LINUX
    if (updateCheckRunning_) return;
    auto feed = QUrl(preference("prefs-general", "update-feed").toString());
#ifdef BITSQUASH_RELEASE_FEED
    if (feed.isEmpty()) feed = QUrl(QString::fromUtf8(BITSQUASH_RELEASE_FEED));
#endif
    if (feed.isEmpty() && manual) {
        bool accepted = false;
        const auto address = QInputDialog::getText(this, tr("Update Feed"), tr("HTTPS URL for the release feed"),
                                                   QLineEdit::Normal, {}, &accepted);
        if (!accepted) return;
        feed = QUrl(address.trimmed());
        if (feed.isValid() && feed.scheme() == "https" && !feed.host().isEmpty()) {
            QSettings().setValue("preferences/prefs-general/update-feed", feed.toString());
        }
    }
    if (!feed.isValid() || feed.scheme() != "https" || feed.host().isEmpty()) {
        if (manual) QMessageBox::warning(this, tr("Check for Updates"), tr("Choose a valid HTTPS release feed."));
        return;
    }
    if (!updateManager_) updateManager_ = new QNetworkAccessManager(this);
    QNetworkRequest request(feed);
    request.setTransferTimeout(10000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    auto* reply = updateManager_->get(request);
    updateCheckRunning_ = true;
    constexpr qsizetype maximum = 192 * 1024;
    connect(reply, &QNetworkReply::readyRead, this, [reply] {
        if (reply->bytesAvailable() > maximum) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, manual] {
        updateCheckRunning_ = false;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            if (manual) QMessageBox::warning(this, tr("Check for Updates"), reply->errorString());
            return;
        }
        const auto bytes = reply->read(maximum + 1);
        const auto response = bytes.size() <= maximum ? QJsonDocument::fromJson(bytes).object() : QJsonObject();
        const auto versionText = response.value("version").toString();
        const auto release = QVersionNumber::fromString(QStringView(versionText));
        const auto installedText = QCoreApplication::applicationVersion();
        const auto installed = QVersionNumber::fromString(QStringView(installedText));
        const QUrl url(response.value("releaseUrl").toString());
        if (release.isNull() || !url.isValid() || url.scheme() != "https" || url.host().isEmpty()) {
            if (manual) QMessageBox::warning(this, tr("Check for Updates"),
                tr("The feed must provide a version and an HTTPS releaseUrl."));
            return;
        }
        QSettings().setValue("updates/lastCheck", QDateTime::currentDateTimeUtc());
        if (release <= installed || (response.value("prerelease").toBool() &&
            !preference("prefs-general", "include-early-versions", false).toBool())) {
            if (manual) QMessageBox::information(this, tr("Check for Updates"), tr("You have the latest eligible release."));
            return;
        }
        QMessageBox update(QMessageBox::Information, tr("BitSquash Update"),
            tr("BitSquash %1 is available.").arg(versionText), QMessageBox::Close, this);
        update.setIconPixmap(QIcon(QStringLiteral(":/bitsquash/assets/BitSquash.png")).pixmap(QSize(64, 64), devicePixelRatioF()));
        update.setTextFormat(Qt::PlainText);
        update.setInformativeText(response.value("releaseNotes").toString().left(12000));
        auto* details = update.addButton(tr("Open Release Page"), QMessageBox::ActionRole);
        update.exec();
        if (update.clickedButton() == details) QDesktopServices::openUrl(url);
    });
#else
    // Linux packages update through their distribution's package manager.
    Q_UNUSED(manual);
#endif
}

} // namespace bs
