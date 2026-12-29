#include "MainWindow.h"
#include "core/EditableArchive.h"

#include "Preferences.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <algorithm>

namespace bs {

bool MainWindow::unlockVault() {
    if (vault_.unlocked()) return true;
    const bool creating = !vault_.exists();
    bool accepted = false;
    const auto title = creating ? tr("Create Password Vault") : tr("Unlock Password Vault");
    const auto password = QInputDialog::getText(this, title, tr("Master password"),
                                                QLineEdit::Password, {}, &accepted);
    if (!accepted || password.isEmpty()) return false;
    if (creating) {
        const auto confirmation = QInputDialog::getText(this, title, tr("Confirm master password"),
                                                       QLineEdit::Password, {}, &accepted);
        if (!accepted) return false;
        if (confirmation != password) {
            QMessageBox::warning(this, title, tr("The two passwords differ."));
            return false;
        }
    }
    const auto minutes = std::clamp(preference("prefs-passwords", "minutes", 10).toInt(), 1, 240);
    const auto limit = preference("prefs-passwords", "after", true).toBool() ? minutes * 60 : 0;
    const auto error = vault_.unlock(password, limit);
    if (error.isEmpty()) return true;
    QMessageBox::warning(this, title, error);
    return false;
}

void MainWindow::showVault() {
    if (!unlockVault()) return;
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Password Vault"));
    dialog.resize(530, 335);
    auto* layout = new QVBoxLayout(&dialog);
    auto* archives = new QListWidget(&dialog);
    archives->addItems(vault_.archives());
    layout->addWidget(archives);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto* lock = buttons->addButton(tr("Lock Vault"), QDialogButtonBox::ActionRole);
    auto* remove = buttons->addButton(tr("Remove Password"), QDialogButtonBox::DestructiveRole);
    remove->setEnabled(false);
    connect(archives, &QListWidget::itemSelectionChanged, &dialog, [archives, remove] {
        remove->setEnabled(archives->currentItem() != nullptr);
    });
    connect(lock, &QPushButton::clicked, &dialog, [&] { vault_.lock(); dialog.close(); });
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        const auto* item = archives->currentItem();
        if (!item || QMessageBox::question(&dialog, tr("Remove Password"),
                                          tr("Remove the saved password for this archive?")) != QMessageBox::Yes) return;
        const auto error = vault_.remove(item->text());
        if (!error.isEmpty()) QMessageBox::warning(&dialog, tr("Remove Password"), error);
        else delete archives->takeItem(archives->currentRow());
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

void MainWindow::rememberPassword(const QString& archive, const std::string& secret) {
    if (secret.empty() || !unlockVault()) return;
    const auto error = vault_.save(archive, QString::fromStdString(secret));
    if (!error.isEmpty()) QMessageBox::warning(this, tr("Save Password"), error);
}

bool MainWindow::askPassword(std::string& password, bool* remember, bool trySaved) {
    if (remember) *remember = false;
    if (trySaved && attemptSavedPassword_ && !archivePassword_.empty()) {
        password = archivePassword_;
        return true;
    }
    const auto policy = preference("prefs-passwords", "use", 0).toInt();
    if (trySaved && attemptSavedPassword_ && policy == 0) {
        const auto saved = vault_.password(archivePath_);
        if (!saved.isEmpty()) {
            password = saved.toStdString();
            return true;
        }
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Archive Password"));
    auto* layout = new QFormLayout(&dialog);
    auto* field = new QLineEdit(&dialog);
    field->setEchoMode(QLineEdit::Password);
    layout->addRow(tr("Password"), field);
    auto* show = new QCheckBox(tr("Show password"), &dialog);
    layout->addRow(show);
    connect(show, &QCheckBox::toggled, field, [field](bool shown) {
        field->setEchoMode(shown ? QLineEdit::Normal : QLineEdit::Password);
    });
    if (trySaved && policy != 2 && vault_.exists()) {
        auto* useVault = new QPushButton(tr("Use Saved Password"), &dialog);
        layout->addRow(useVault);
        connect(useVault, &QPushButton::clicked, &dialog, [&] {
            if (!unlockVault()) return;
            const auto saved = vault_.password(archivePath_);
            if (!saved.isEmpty()) field->setText(saved);
            else QMessageBox::information(&dialog, tr("Password Vault"), tr("There is no saved password for this archive."));
        });
    }
    auto* save = new QCheckBox(tr("Remember in password vault"), &dialog);
    save->setChecked(preference("prefs-passwords", "save-every-password-i-type", false).toBool());
    if (remember && policy != 2) layout->addRow(save);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted || field->text().isEmpty()) return false;
    password = field->text().toStdString();
    if (remember) *remember = policy != 2 && save->isChecked();
    return true;
}

void MainWindow::changePassword() {
    if (!zip_ || !encrypted_) {
        QMessageBox::information(this, tr("Change Password"), tr("Open a password-protected ZIP archive."));
        return;
    }
    std::string previous;
    if (!askPassword(previous)) return;
    bool accepted = false;
    const auto password = QInputDialog::getText(this, tr("Change Password"), tr("New password"),
                                               QLineEdit::Password, {}, &accepted);
    if (!accepted || password.isEmpty()) return;
    const auto confirmation = QInputDialog::getText(this, tr("Change Password"), tr("Confirm new password"),
                                                   QLineEdit::Password, {}, &accepted);
    if (!accepted) return;
    if (password != confirmation) {
        QMessageBox::warning(this, tr("Change Password"), tr("The two passwords differ."));
        return;
    }
    editArchive(tr("Changing archive password"), [previous, replacement = password.toStdString()](EditableArchive& zip) {
        return zip.changePassword(previous, replacement);
    });
}

} // namespace bs
