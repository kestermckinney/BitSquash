#include "PasswordVault.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>

#include <optional>

namespace bs {
namespace {

QString vaultPath() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
        .filePath(QStringLiteral("archive-passwords.dpapi"));
}

QString account(const QString& archive) {
    const QFileInfo info(archive);
    const auto canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
}

void clear(QByteArray& bytes) {
    if (!bytes.isEmpty()) SecureZeroMemory(bytes.data(), static_cast<size_t>(bytes.size()));
    bytes.clear();
}

DATA_BLOB blob(const QByteArray& bytes) {
    return {static_cast<DWORD>(bytes.size()), reinterpret_cast<BYTE*>(const_cast<char*>(bytes.constData()))};
}

std::optional<QJsonObject> readVault(const QByteArray& password) {
    QFile file(vaultPath());
    if (!file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024 * 1024) return {};
    const auto cipher = file.readAll();
    auto input = blob(cipher);
    auto entropy = blob(password);
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) return {};
    auto json = QByteArray(reinterpret_cast<const char*>(output.pbData), output.cbData);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    const auto document = QJsonDocument::fromJson(json);
    clear(json);
    if (!document.isObject()) return {};
    return document.object();
}

QString writeVault(const QJsonObject& entries, const QByteArray& password) {
    auto json = QJsonDocument(entries).toJson(QJsonDocument::Compact);
    if (json.size() > 15 * 1024 * 1024) {
        clear(json);
        return QStringLiteral("The password vault is full.");
    }
    auto input = blob(json);
    auto entropy = blob(password);
    DATA_BLOB output{};
    const bool protectedData = CryptProtectData(&input, L"BitSquash Archive Passwords", &entropy, nullptr,
                                                nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output);
    clear(json);
    if (!protectedData) return QStringLiteral("Windows could not protect the password vault.");
    QSaveFile file(vaultPath());
    const auto written = file.open(QIODevice::WriteOnly) &&
        file.write(reinterpret_cast<const char*>(output.pbData), output.cbData) == output.cbData && file.commit();
    LocalFree(output.pbData);
    return written ? QString() : QStringLiteral("Cannot write the password vault.");
}

QString unavailable() {
    return QStringLiteral("The password vault is locked or could not be read.");
}

} // namespace

struct PasswordVault::Impl {
    QByteArray password;
    QElapsedTimer idle;
    int timeout = 0;
};

PasswordVault::PasswordVault() : impl_(std::make_unique<Impl>()) {}
PasswordVault::~PasswordVault() { lock(); }

bool PasswordVault::exists() const { return QFileInfo::exists(vaultPath()); }

bool PasswordVault::unlocked() const {
    if (impl_->timeout > 0 && impl_->idle.isValid() && impl_->idle.elapsed() >= qint64(impl_->timeout) * 1000) {
        clear(impl_->password);
        impl_->idle.invalidate();
    }
    return !impl_->password.isEmpty();
}

QString PasswordVault::unlock(const QString& password, int idleSeconds) {
    lock();
    if (password.isEmpty()) return QStringLiteral("Enter a master password.");
    if (!QDir().mkpath(QFileInfo(vaultPath()).absolutePath())) return QStringLiteral("Cannot create the vault folder.");
    QLockFile guard(vaultPath() + ".lock");
    if (!guard.tryLock()) return QStringLiteral("The password vault is in use.");
    auto secret = password.toUtf8();
    const auto error = exists() ? (readVault(secret) ? QString() : unavailable()) : writeVault({}, secret);
    if (!error.isEmpty()) {
        clear(secret);
        return error;
    }
    impl_->password = std::move(secret);
    impl_->timeout = idleSeconds;
    impl_->idle.start();
    return {};
}

void PasswordVault::lock() {
    clear(impl_->password);
    impl_->idle.invalidate();
}

QString PasswordVault::changePassword(const QString& current, const QString& replacement) {
    if (!exists()) return unavailable();
    if (replacement.isEmpty()) return QStringLiteral("Enter a new master password.");
    QLockFile guard(vaultPath() + ".lock");
    if (!guard.tryLock()) return QStringLiteral("The password vault is in use.");
    auto oldSecret = current.toUtf8();
    const auto entries = readVault(oldSecret);
    clear(oldSecret);
    if (!entries) return unavailable();
    const bool wasUnlocked = unlocked();
    auto newSecret = replacement.toUtf8();
    const auto error = writeVault(*entries, newSecret);
    if (error.isEmpty() && wasUnlocked) {
        clear(impl_->password);
        impl_->password = std::move(newSecret);
        impl_->idle.restart();
    }
    clear(newSecret);
    return error;
}

QString PasswordVault::reset() {
    if (!exists()) {
        lock();
        return {};
    }
    QLockFile guard(vaultPath() + ".lock");
    if (!guard.tryLock()) return QStringLiteral("The password vault is in use.");
    lock();
    return !exists() || QFile::remove(vaultPath()) ? QString() : QStringLiteral("Cannot remove the password vault.");
}

QString PasswordVault::password(const QString& archive) const {
    if (!unlocked()) return {};
    const auto entries = readVault(impl_->password);
    if (!entries) return {};
    impl_->idle.restart();
    return entries->value(account(archive)).toString();
}

QString PasswordVault::save(const QString& archive, const QString& password) {
    if (!unlocked()) return unavailable();
    QLockFile guard(vaultPath() + ".lock");
    if (!guard.tryLock()) return QStringLiteral("The password vault is in use.");
    auto entries = readVault(impl_->password);
    if (!entries) return unavailable();
    entries->insert(account(archive), password);
    impl_->idle.restart();
    return writeVault(*entries, impl_->password);
}

QString PasswordVault::remove(const QString& archive) {
    if (!unlocked()) return unavailable();
    QLockFile guard(vaultPath() + ".lock");
    if (!guard.tryLock()) return QStringLiteral("The password vault is in use.");
    auto entries = readVault(impl_->password);
    if (!entries) return unavailable();
    entries->remove(account(archive));
    impl_->idle.restart();
    return writeVault(*entries, impl_->password);
}

QStringList PasswordVault::archives() const {
    if (!unlocked()) return {};
    const auto entries = readVault(impl_->password);
    return entries ? entries->keys() : QStringList{};
}

} // namespace bs
