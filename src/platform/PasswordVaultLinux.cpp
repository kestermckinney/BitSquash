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

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <array>
#include <optional>

namespace bs {
namespace {

constexpr auto magic = "BSVault1";
constexpr qsizetype magicSize = 8;
constexpr qsizetype saltSize = 16;
constexpr qsizetype nonceSize = 12;
constexpr qsizetype tagSize = 16;
constexpr int iterations = 200000;
constexpr qsizetype maximumVaultSize = 16 * 1024 * 1024;

QString vaultPath() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("archive-passwords.vault"));
}

QString account(const QString& archive) {
    const QFileInfo info(archive);
    const auto canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
}

void clear(QByteArray& bytes) {
    if (!bytes.isEmpty()) OPENSSL_cleanse(bytes.data(), static_cast<std::size_t>(bytes.size()));
    bytes.clear();
}

bool deriveKey(const QByteArray& password, const QByteArray& salt, std::array<unsigned char, 32>& key) {
    return PKCS5_PBKDF2_HMAC(password.constData(), password.size(),
                             reinterpret_cast<const unsigned char*>(salt.constData()), salt.size(),
                             iterations, EVP_sha256(), static_cast<int>(key.size()), key.data()) == 1;
}

std::optional<QByteArray> decrypt(const QByteArray& data, const QByteArray& password) {
    if (data.size() < magicSize + saltSize + nonceSize + tagSize || data.left(magicSize) != QByteArray(magic)) return {};
    const auto salt = data.mid(magicSize, saltSize);
    const auto nonce = data.mid(magicSize + saltSize, nonceSize);
    const auto tag = data.mid(magicSize + saltSize + nonceSize, tagSize);
    const auto ciphertext = data.mid(magicSize + saltSize + nonceSize + tagSize);
    std::array<unsigned char, 32> key{};
    if (!deriveKey(password, salt, key)) return {};
    EVP_CIPHER_CTX* context = EVP_CIPHER_CTX_new();
    if (!context) {
        OPENSSL_cleanse(key.data(), key.size());
        return {};
    }
    QByteArray plaintext(static_cast<qsizetype>(ciphertext.size()) + EVP_MAX_BLOCK_LENGTH, Qt::Uninitialized);
    int written = 0;
    int total = 0;
    bool ok = EVP_DecryptInit_ex(context, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
        EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(nonce.size()), nullptr) == 1 &&
        EVP_DecryptInit_ex(context, nullptr, nullptr, key.data(),
                           reinterpret_cast<const unsigned char*>(nonce.constData())) == 1 &&
        EVP_DecryptUpdate(context, reinterpret_cast<unsigned char*>(plaintext.data()), &written,
                          reinterpret_cast<const unsigned char*>(ciphertext.constData()),
                          static_cast<int>(ciphertext.size())) == 1;
    total = written;
    if (ok) {
        ok = EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_GCM_SET_TAG, static_cast<int>(tag.size()),
                                 const_cast<char*>(tag.constData())) == 1 &&
            EVP_DecryptFinal_ex(context, reinterpret_cast<unsigned char*>(plaintext.data()) + total, &written) == 1;
    }
    EVP_CIPHER_CTX_free(context);
    OPENSSL_cleanse(key.data(), key.size());
    if (!ok) {
        clear(plaintext);
        return {};
    }
    plaintext.truncate(total + written);
    return plaintext;
}

QByteArray encrypt(const QByteArray& plaintext, const QByteArray& password) {
    std::array<unsigned char, saltSize> salt{};
    std::array<unsigned char, nonceSize> nonce{};
    if (RAND_bytes(salt.data(), static_cast<int>(salt.size())) != 1 ||
        RAND_bytes(nonce.data(), static_cast<int>(nonce.size())) != 1) return {};
    const QByteArray saltBytes(reinterpret_cast<const char*>(salt.data()), saltSize);
    std::array<unsigned char, 32> key{};
    if (!deriveKey(password, saltBytes, key)) return {};
    EVP_CIPHER_CTX* context = EVP_CIPHER_CTX_new();
    if (!context) {
        OPENSSL_cleanse(key.data(), key.size());
        return {};
    }
    QByteArray output;
    output.append(magic, magicSize);
    output.append(saltBytes);
    output.append(reinterpret_cast<const char*>(nonce.data()), nonceSize);
    QByteArray ciphertext(plaintext.size() + EVP_MAX_BLOCK_LENGTH, Qt::Uninitialized);
    std::array<unsigned char, tagSize> tag{};
    int written = 0;
    int total = 0;
    bool ok = EVP_EncryptInit_ex(context, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
        EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(nonce.size()), nullptr) == 1 &&
        EVP_EncryptInit_ex(context, nullptr, nullptr, key.data(), nonce.data()) == 1 &&
        EVP_EncryptUpdate(context, reinterpret_cast<unsigned char*>(ciphertext.data()), &written,
                          reinterpret_cast<const unsigned char*>(plaintext.constData()),
                          static_cast<int>(plaintext.size())) == 1;
    total = written;
    if (ok) {
        ok = EVP_EncryptFinal_ex(context, reinterpret_cast<unsigned char*>(ciphertext.data()) + total, &written) == 1;
    }
    total += written;
    if (ok) {
        ok = EVP_CIPHER_CTX_ctrl(context, EVP_CTRL_GCM_GET_TAG, static_cast<int>(tag.size()), tag.data()) == 1;
    }
    EVP_CIPHER_CTX_free(context);
    OPENSSL_cleanse(key.data(), key.size());
    if (!ok) {
        clear(ciphertext);
        return {};
    }
    output.append(reinterpret_cast<const char*>(tag.data()), tagSize);
    output.append(ciphertext.constData(), total);
    clear(ciphertext);
    return output;
}

QString errorText() {
    return QStringLiteral("The password vault is locked or could not be read.");
}

std::optional<QJsonObject> readVault(const QByteArray& password) {
    QFile file(vaultPath());
    if (!file.open(QIODevice::ReadOnly) || file.size() > maximumVaultSize) return {};
    const auto data = file.readAll();
    auto plaintext = decrypt(data, password);
    if (!plaintext) return {};
    const auto document = QJsonDocument::fromJson(*plaintext);
    clear(*plaintext);
    if (!document.isObject()) return {};
    return document.object();
}

QString writeVault(const QJsonObject& entries, const QByteArray& password) {
    auto json = QJsonDocument(entries).toJson(QJsonDocument::Compact);
    auto encrypted = encrypt(json, password);
    clear(json);
    if (encrypted.isEmpty()) return QStringLiteral("Linux could not protect the password vault.");
    QSaveFile file(vaultPath());
    const auto written = file.open(QIODevice::WriteOnly) &&
        file.write(encrypted) == encrypted.size() && file.commit();
    clear(encrypted);
    if (!written) return QStringLiteral("Cannot write the password vault.");
    QFile::setPermissions(vaultPath(), QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return {};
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
    const auto error = exists() ? (readVault(secret) ? QString() : errorText()) : writeVault({}, secret);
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
    if (!exists()) return errorText();
    if (replacement.isEmpty()) return QStringLiteral("Enter a new master password.");
    QLockFile guard(vaultPath() + ".lock");
    if (!guard.tryLock()) return QStringLiteral("The password vault is in use.");
    auto oldSecret = current.toUtf8();
    const auto entries = readVault(oldSecret);
    clear(oldSecret);
    if (!entries) return errorText();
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
    if (!unlocked()) return errorText();
    QLockFile guard(vaultPath() + ".lock");
    if (!guard.tryLock()) return QStringLiteral("The password vault is in use.");
    auto entries = readVault(impl_->password);
    if (!entries) return errorText();
    entries->insert(account(archive), password);
    impl_->idle.restart();
    return writeVault(*entries, impl_->password);
}

QString PasswordVault::remove(const QString& archive) {
    if (!unlocked()) return errorText();
    QLockFile guard(vaultPath() + ".lock");
    if (!guard.tryLock()) return QStringLiteral("The password vault is in use.");
    auto entries = readVault(impl_->password);
    if (!entries) return errorText();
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
