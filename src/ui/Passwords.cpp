#include "MainWindow.h"
#include "core/EditableArchive.h"

#include "HelpWindow.h"
#include "Preferences.h"
#include "PasswordSuggestion.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QSettings>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>
#include <algorithm>
#include <optional>

namespace bs {
namespace {

std::optional<QString> promptForVaultPassword(QWidget* parent, const QString& title, const QString& label) {
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    auto* layout = new QFormLayout(&dialog);
    layout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    auto* lock = new QLabel(&dialog);
    const QSize size(44, 44);
    const auto scale = dialog.devicePixelRatioF();
    QPixmap icon(size * scale);
    icon.setDevicePixelRatio(scale);
    icon.fill(Qt::transparent);
    {
        QPainter painter(&icon);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(size.width() / 24.0, size.height() / 24.0);
        painter.setPen(QPen(dialog.palette().color(QPalette::WindowText), 1.7, Qt::SolidLine,
                            Qt::RoundCap, Qt::RoundJoin));
        QPainterPath shackle;
        shackle.moveTo(8, 11);
        shackle.lineTo(8, 7);
        shackle.arcTo(QRectF(8, 3, 8, 8), 180, -180);
        shackle.lineTo(16, 11);
        painter.drawPath(shackle);
        painter.drawRect(QRectF(5, 11, 14, 10));
    }
    lock->setPixmap(icon);
    lock->setAlignment(Qt::AlignCenter);
    layout->addRow(lock);

    auto* password = new QLineEdit(&dialog);
    password->setEchoMode(QLineEdit::Password);
    layout->addRow(label, password);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    addHelpButton(buttons, HelpTopic::Passwords);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addRow(buttons);
    password->setFocus();
    if (dialog.exec() != QDialog::Accepted) return std::nullopt;
    return password->text();
}

} // namespace

bool MainWindow::unlockVault() {
    if (vault_.unlocked()) return true;
    const bool creating = !vault_.exists();
    const auto title = creating ? tr("Create Password Vault") : tr("Unlock Password Vault");
    const auto password = promptForVaultPassword(this, title, tr("Master password"));
    if (!password || password->isEmpty()) return false;
    if (creating) {
        const auto confirmation = promptForVaultPassword(this, title, tr("Confirm master password"));
        if (!confirmation) return false;
        if (confirmation != password) {
            QMessageBox::warning(this, title, tr("The two passwords differ."));
            return false;
        }
    }
    const auto minutes = std::clamp(preference("prefs-passwords", "minutes", 10).toInt(), 1, 240);
    const auto limit = preference("prefs-passwords", "after", true).toBool() ? minutes * 60 : 0;
    const auto error = vault_.unlock(*password, limit);
    if (error.isEmpty()) return true;
    QMessageBox::warning(this, title, creating ? error
        : error + tr("\n\nIf you forgot the master password, you can reset the vault in Settings, under Passwords."));
    return false;
}

void MainWindow::changeVaultPassword() {
    if (!vault_.exists()) {
        unlockVault();
        return;
    }
    const auto title = tr("Change Master Password");
    const auto current = promptForVaultPassword(this, title, tr("Current master password"));
    if (!current || current->isEmpty()) return;
    const auto replacement = promptForVaultPassword(this, title, tr("New master password"));
    if (!replacement || replacement->isEmpty()) return;
    const auto confirmation = promptForVaultPassword(this, title, tr("Confirm new master password"));
    if (!confirmation) return;
    if (confirmation != replacement) {
        QMessageBox::warning(this, title, tr("The two passwords differ."));
        return;
    }
    const auto error = vault_.changePassword(*current, *replacement);
    if (error.isEmpty()) statusBar()->showMessage(tr("The master password was changed."), 5000);
    else QMessageBox::warning(this, title, error);
}

void MainWindow::resetVault() {
    if (!vault_.exists()) {
        QMessageBox::information(this, tr("Reset Vault"), tr("There is no password vault yet."));
        return;
    }
    QMessageBox question(QMessageBox::Warning, tr("Reset Vault"), tr("Delete the vault and every password in it?"),
                         QMessageBox::Cancel, this);
    question.setInformativeText(tr("This cannot be undone. Your archives do not change, but you need their passwords to open them."));
    auto* erase = question.addButton(tr("Delete All Passwords"), QMessageBox::DestructiveRole);
    question.setDefaultButton(QMessageBox::Cancel);
    question.exec();
    if (question.clickedButton() != erase) return;
    const auto error = vault_.reset();
    if (error.isEmpty()) statusBar()->showMessage(tr("The password vault was deleted."), 5000);
    else QMessageBox::warning(this, tr("Reset Vault"), error);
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
    addHelpButton(buttons, HelpTopic::Passwords);
    auto* lock = buttons->addButton(tr("Lock Vault"), QDialogButtonBox::ActionRole);
    auto* change = buttons->addButton(tr("Master Password…"), QDialogButtonBox::ActionRole);
    connect(change, &QPushButton::clicked, &dialog, [&] { changeVaultPassword(); });
    auto* remove = buttons->addButton(tr("Remove Password"), QDialogButtonBox::DestructiveRole);
    auto* edit = buttons->addButton(tr("Edit as Text…"), QDialogButtonBox::ActionRole);
    auto* wordList = buttons->addButton(tr("Word List…"), QDialogButtonBox::ActionRole);
    connect(wordList, &QPushButton::clicked, &dialog, [&] {
        QMessageBox choice(QMessageBox::Question, tr("Password Suggestions"),
            tr("Choose a UTF-8 file with at least 2,048 unique words, one per line."),
            QMessageBox::Cancel, &dialog);
        auto* choose = choice.addButton(tr("Choose File…"), QMessageBox::AcceptRole);
        auto* reset = choice.addButton(tr("Use System Dictionary"), QMessageBox::ResetRole);
        choice.exec();
        const QString key = QStringLiteral("preferences/prefs-passwords/word-list-file");
        if (choice.clickedButton() == reset) QSettings().remove(key);
        if (choice.clickedButton() != choose) return;
        const auto path = QFileDialog::getOpenFileName(&dialog, tr("Choose Word List"));
        if (path.isEmpty()) return;
        if (loadPasswordWords(path).size() < 2048) {
            QMessageBox::warning(&dialog, tr("Word List"), tr("Choose a readable file under 8 MiB with at least 2,048 unique words."));
            return;
        }
        QSettings().setValue(key, path);
    });
    connect(edit, &QPushButton::clicked, &dialog, [&] {
        if (!unlockVault()) return;
        if (QMessageBox::question(&dialog, tr("Edit Passwords as Text"),
            tr("This editor displays saved passwords in plain text. Open it?")) != QMessageBox::Yes) return;
        QJsonObject previous;
        for (const auto& path : vault_.archives()) {
            const auto secret = vault_.password(path);
            if (secret.isEmpty()) {
                QMessageBox::warning(&dialog, tr("Password Vault"), tr("A saved password could not be read."));
                return;
            }
            previous.insert(path, secret);
        }
        QDialog editor(&dialog);
        editor.setWindowTitle(tr("Edit Passwords as Text"));
        editor.resize(620, 380);
        auto* form = new QVBoxLayout(&editor);
        auto* text = new QPlainTextEdit(QString::fromUtf8(QJsonDocument(previous).toJson()), &editor);
        form->addWidget(text);
        auto* actions = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &editor);
        form->addWidget(actions);
        connect(actions, &QDialogButtonBox::rejected, &editor, &QDialog::reject);
        connect(actions, &QDialogButtonBox::accepted, &editor, [&] {
            QJsonParseError error;
            const auto document = QJsonDocument::fromJson(text->toPlainText().toUtf8(), &error);
            const auto edited = document.object();
            if (!document.isObject() || std::any_of(edited.begin(), edited.end(), [](const auto& value) {
                    return !value.isString() || value.toString().isEmpty();
                }) || edited.contains(QString())) {
                QMessageBox::warning(&editor, tr("Password Vault"), tr("Enter a JSON object mapping archive paths to nonempty passwords."));
                return;
            }
            QJsonObject updated;
            for (const auto& path : edited.keys()) {
                const QFileInfo file(path);
                auto account = file.canonicalFilePath();
                if (account.isEmpty()) account = file.absoluteFilePath();
                if (!file.isAbsolute() || path.contains(QChar::Null) || updated.contains(account)) {
                    QMessageBox::warning(&editor, tr("Password Vault"), tr("Use unique absolute archive paths."));
                    return;
                }
                updated.insert(account, edited.value(path));
            }
            if (updated.isEmpty() && !previous.isEmpty() &&
                QMessageBox::question(&editor, tr("Remove All Passwords"),
                    tr("Remove every saved password from the vault?")) != QMessageBox::Yes) return;
            if (!vault_.unlocked()) {
                editor.reject();
                QMessageBox::warning(&dialog, tr("Password Vault"), tr("The vault locked while editing."));
                return;
            }
            for (const auto& path : previous.keys()) {
                if (vault_.password(path) != previous.value(path).toString()) {
                    editor.reject();
                    QMessageBox::warning(&dialog, tr("Password Vault"), tr("A saved password changed while editing."));
                    return;
                }
            }
            QString failure;
            QStringList changed;
            for (const auto& path : updated.keys()) {
                if (updated.value(path) == previous.value(path)) continue;
                failure = vault_.save(path, updated.value(path).toString());
                if (!failure.isEmpty()) break;
                changed << path;
            }
            for (const auto& path : previous.keys()) {
                if (!failure.isEmpty()) break;
                if (updated.contains(path)) continue;
                failure = vault_.remove(path);
                if (failure.isEmpty()) changed << path;
            }
            if (!failure.isEmpty()) {
                bool restored = true;
                for (const auto& path : changed) {
                    const auto rollback = previous.contains(path) ? vault_.save(path, previous.value(path).toString())
                                                                  : vault_.remove(path);
                    restored &= rollback.isEmpty();
                }
                QMessageBox::warning(&editor, tr("Password Vault"),
                    restored ? failure : tr("Some changes could not be restored. Reopen the editor to see the current vault."));
                if (!restored) editor.reject();
                return;
            }
            editor.accept();
        });
        QTimer vaultCheck(&editor);
        connect(&vaultCheck, &QTimer::timeout, &editor, [&] {
            if (!vault_.unlocked()) editor.reject();
        });
        vaultCheck.start(500);
        editor.exec();
        archives->clear();
        archives->addItems(vault_.archives());
    });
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
    if (secret.empty() || preference("prefs-passwords", "use", 0).toInt() == 2 || !unlockVault()) return;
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
    layout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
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
    addHelpButton(buttons, HelpTopic::Passwords);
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
