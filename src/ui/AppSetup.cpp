#include "MainWindow.h"

#include "platform/DesktopServices.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QVBoxLayout>

namespace bs {

void MainWindow::showAbout() {
    QMessageBox about(QMessageBox::Information, tr("About BitSquash"), {}, QMessageBox::Close, this);
    about.setTextFormat(Qt::RichText);
    about.setIconPixmap(QIcon(QStringLiteral(":/bitsquash/assets/BitSquash.png")).pixmap(QSize(64, 64), devicePixelRatioF()));
    about.setText(tr("<h2>BitSquash %1</h2><p>Free, open-source archive manager.</p>"
                     "<p><a href=\"https://www.gnu.org/licenses/gpl-3.0.html\">GNU General Public License, version 3</a></p>"
                     "<p>Built with Qt, libzip, libarchive, Brotli, XZ Utils and Zstandard.</p>")
                  .arg(QApplication::applicationVersion().toHtmlEscaped()));
    about.setTextInteractionFlags(Qt::TextBrowserInteraction);
    about.exec();
}

void MainWindow::showWelcome() {
    QDialog welcome(this);
    welcome.setWindowTitle(tr("Welcome to BitSquash"));
    welcome.resize(490, 270);
    auto* layout = new QVBoxLayout(&welcome);
    auto* title = new QLabel(tr("<h2>Welcome to BitSquash</h2>"), &welcome);
#ifdef Q_OS_WIN
    auto* text = new QLabel(tr("Open an archive to browse its contents, or drop in files to create one. "
                               "File Explorer commands and archive previews are installer options."), &welcome);
#elif defined(Q_OS_LINUX)
    auto* text = new QLabel(tr("Open an archive to browse its contents, or drop in files to create one. "
                               "GNOME Files actions and archive previews come with the GNOME integration package."), &welcome);
#else
    auto* text = new QLabel(tr("Open an archive to browse its contents, or drop in files to create one. "
                               "macOS may ask for access when you first open or save in a protected folder."), &welcome);
#endif
    text->setWordWrap(true);
    layout->addWidget(title);
    layout->addWidget(text);
    auto* associations = new QPushButton(tr("Choose Default Archive Types…"), &welcome);
    connect(associations, &QPushButton::clicked, &welcome, [&] { manageArchiveTypes(&welcome); });
    layout->addWidget(associations);
#ifdef Q_OS_MACOS
    auto* extensions = new QPushButton(tr("Enable Finder and Quick Look Extensions…"), &welcome);
    connect(extensions, &QPushButton::clicked, &welcome, [] { openExtensionSettings(); });
    layout->addWidget(extensions);
#endif
#ifdef Q_OS_WIN
    auto* icon = new QCheckBox(tr("Show BitSquash in the notification area"), &welcome);
#elif defined(Q_OS_LINUX)
    QCheckBox* icon = nullptr;
    layout->addWidget(new QLabel(tr("BitSquash closes when its last window closes. GNOME Files actions reopen it when needed."), &welcome));
#else
    auto* icon = new QCheckBox(tr("Show BitSquash in the menu bar"), &welcome);
#endif
    if (icon) {
        icon->setChecked(QSettings().value("preferences/prefs-general/show-icon-in-the-menu-bar", true).toBool());
        layout->addWidget(icon);
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &welcome);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Get Started"));
    connect(buttons, &QDialogButtonBox::accepted, &welcome, [&, icon] {
        if (icon) {
            QSettings().setValue("preferences/prefs-general/show-icon-in-the-menu-bar", icon->isChecked());
            updateMenuBarIcon();
        }
        welcome.accept();
    });
    layout->addWidget(buttons);
    welcome.exec();
    QSettings().setValue("welcomeShown", true);
    updateFavorites();
}

void MainWindow::manageCli(bool install) {
    const auto dir = QDir::home().filePath(".local/bin");
    const auto link = QDir(dir).filePath("bitsquash");
    const auto bundled = QDir::cleanPath(QDir(QCoreApplication::applicationDirPath()).filePath("../Helpers/bitsquash"));
    const QFileInfo existing(link);
    if (!QFileInfo(bundled).isExecutable()) {
        QMessageBox::warning(this, tr("Command-Line Tool"), tr("The bundled command-line tool is missing."));
        return;
    }

    const bool pointsToBundle = existing.isSymLink() && existing.symLinkTarget() == bundled;
    if (install) {
        if (!pointsToBundle && (existing.exists() || existing.isSymLink())) {
            QMessageBox::warning(this, tr("Command-Line Tool"), tr("A different file already exists at %1.").arg(link));
            return;
        }
        if (!pointsToBundle && (!QDir().mkpath(dir) || !QFile::link(bundled, link))) {
            QMessageBox::warning(this, tr("Command-Line Tool"), tr("Could not create %1.").arg(link));
            return;
        }
        QMessageBox::information(this, tr("Command-Line Tool"),
                                 tr("Installed at %1. Run it by that path, or add %2 to your shell’s PATH.").arg(link, dir));
        return;
    }
    if (pointsToBundle && QFile::remove(link)) {
        QMessageBox::information(this, tr("Command-Line Tool"), tr("Removed %1.").arg(link));
    } else {
        QMessageBox::information(this, tr("Command-Line Tool"), tr("No removable BitSquash link was found at %1.").arg(link));
    }
}

} // namespace bs
