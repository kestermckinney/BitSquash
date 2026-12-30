#include "PasswordVault.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include <climits>

#import <AppKit/AppKit.h>
#import <Security/Security.h>

// Exported by the Security framework but missing from its public headers.
extern "C" OSStatus SecKeychainChangePassword(SecKeychainRef keychain, UInt32 oldLength, const void* oldPassword,
                                              UInt32 newLength, const void* newPassword) __attribute__((weak_import));

namespace bs {
namespace {

NSString* const service = @"org.bitsquash.BitSquash.ArchivePasswords";

QString errorText(OSStatus status) {
    if (status == errSecSuccess) return {};
    NSString* message = CFBridgingRelease(SecCopyErrorMessageString(status, nullptr));
    return message ? QString::fromNSString(message) : QStringLiteral("Keychain error %1").arg(status);
}

QString filePath() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("Archive Passwords.keychain-db"));
}

NSString* account(const QString& archive) {
    const QFileInfo info(archive);
    auto path = info.canonicalFilePath();
    if (path.isEmpty()) path = info.absoluteFilePath();
    return path.toNSString();
}

NSMutableDictionary* query(SecKeychainRef keychain, NSString* archive = nil) {
    auto* attributes = [@{
        (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService: service,
        (__bridge id)kSecMatchSearchList: @[(__bridge id)keychain]
    } mutableCopy];
    if (archive) attributes[(__bridge id)kSecAttrAccount] = archive;
    return attributes;
}

} // namespace

struct PasswordVault::Impl {
    SecKeychainRef keychain = nullptr;
    id sleepObserver = nil;
    bool opened = false;
};

PasswordVault::PasswordVault() : impl_(std::make_unique<Impl>()) {
    impl_->sleepObserver = [NSWorkspace.sharedWorkspace.notificationCenter
        addObserverForName:NSWorkspaceWillSleepNotification object:nil queue:NSOperationQueue.mainQueue
        usingBlock:^(NSNotification*) { lock(); }];
}

PasswordVault::~PasswordVault() {
    [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:impl_->sleepObserver];
    lock();
    if (impl_->keychain) CFRelease(impl_->keychain);
}

bool PasswordVault::exists() const {
    return QFileInfo::exists(filePath());
}

bool PasswordVault::unlocked() const {
    SecKeychainStatus status = 0;
    return impl_->opened && impl_->keychain && SecKeychainGetStatus(impl_->keychain, &status) == errSecSuccess &&
           (status & kSecUnlockStateStatus);
}

QString PasswordVault::unlock(const QString& password, int idleSeconds) {
    const auto file = filePath();
    if (password.isEmpty()) return QStringLiteral("Enter a master password.");
    if (!QDir().mkpath(QFileInfo(file).absolutePath())) return QStringLiteral("Cannot create the vault folder.");
    const auto filename = QFile::encodeName(file);
    auto secret = password.toUtf8();
    OSStatus status = errSecSuccess;
    if (!impl_->keychain) {
        if (exists()) {
            status = SecKeychainOpen(filename.constData(), &impl_->keychain);
        } else {
            status = SecKeychainCreate(filename.constData(), static_cast<UInt32>(secret.size()), secret.constData(),
                                       false, nullptr, &impl_->keychain);
        }
    }
    if (status == errSecSuccess) {
        SecKeychainLock(impl_->keychain);
        status = SecKeychainUnlock(impl_->keychain, static_cast<UInt32>(secret.size()), secret.constData(), true);
    }
    secret.fill('\0');
    if (status != errSecSuccess) {
        impl_->opened = false;
        return errorText(status);
    }
    SecKeychainSettings settings{};
    settings.version = SEC_KEYCHAIN_SETTINGS_VERS1;
    settings.lockOnSleep = true;
    settings.useLockInterval = idleSeconds > 0;
    // Zero would lock the keychain at once, even when the interval is off.
    settings.lockInterval = idleSeconds > 0 ? static_cast<UInt32>(idleSeconds) : INT_MAX;
    status = SecKeychainSetSettings(impl_->keychain, &settings);
    impl_->opened = status == errSecSuccess;
    if (!impl_->opened) SecKeychainLock(impl_->keychain);
    return errorText(status);
}

void PasswordVault::lock() {
    if (impl_->keychain) SecKeychainLock(impl_->keychain);
    impl_->opened = false;
}

QString PasswordVault::changePassword(const QString& current, const QString& replacement) {
    if (replacement.isEmpty()) return QStringLiteral("Enter a new master password.");
    if (!exists()) return QStringLiteral("There is no password vault yet.");
    if (!SecKeychainChangePassword) return QStringLiteral("This version of macOS cannot change the vault password.");
    if (!impl_->keychain) {
        const auto status = SecKeychainOpen(QFile::encodeName(filePath()).constData(), &impl_->keychain);
        if (status != errSecSuccess) return errorText(status);
    }
    const bool wasUnlocked = unlocked();
    auto before = current.toUtf8();
    auto after = replacement.toUtf8();
    // After one wrong password, macOS 15 refuses to change a locked keychain even with the right one.
    // Unlocking first avoids that and checks the current password.
    SecKeychainLock(impl_->keychain);
    auto status = SecKeychainUnlock(impl_->keychain, static_cast<UInt32>(before.size()), before.constData(), true);
    if (status == errSecSuccess) {
        status = SecKeychainChangePassword(impl_->keychain, static_cast<UInt32>(before.size()), before.constData(),
                                           static_cast<UInt32>(after.size()), after.constData());
    }
    before.fill('\0');
    after.fill('\0');
    if (!wasUnlocked) lock();
    return errorText(status);
}

QString PasswordVault::reset() {
    lock();
    if (!exists()) return {};
    if (!impl_->keychain) {
        const auto status = SecKeychainOpen(QFile::encodeName(filePath()).constData(), &impl_->keychain);
        if (status != errSecSuccess) return errorText(status);
    }
    const auto status = SecKeychainDelete(impl_->keychain);
    if (status != errSecSuccess) return errorText(status);
    CFRelease(impl_->keychain);
    impl_->keychain = nullptr;
    return {};
}

QString PasswordVault::password(const QString& archive) const {
    if (!unlocked()) return {};
    auto* attributes = query(impl_->keychain, account(archive));
    attributes[(__bridge id)kSecReturnData] = @YES;
    attributes[(__bridge id)kSecMatchLimit] = (__bridge id)kSecMatchLimitOne;
    CFTypeRef found = nullptr;
    if (SecItemCopyMatching((__bridge CFDictionaryRef)attributes, &found) != errSecSuccess) return {};
    NSData* secret = CFBridgingRelease(found);
    return QString::fromUtf8(static_cast<const char*>(secret.bytes), secret.length);
}

QString PasswordVault::save(const QString& archive, const QString& password) {
    if (!unlocked()) return QStringLiteral("Unlock the vault first.");
    auto secret = password.toUtf8();
    auto* value = [NSData dataWithBytes:secret.constData() length:secret.size()];
    secret.fill('\0');
    auto* attributes = query(impl_->keychain, account(archive));
    auto status = SecItemUpdate((__bridge CFDictionaryRef)attributes,
                                 (__bridge CFDictionaryRef)@{(__bridge id)kSecValueData: value});
    if (status == errSecItemNotFound) {
        [attributes removeObjectForKey:(__bridge id)kSecMatchSearchList];
        attributes[(__bridge id)kSecUseKeychain] = (__bridge id)impl_->keychain;
        attributes[(__bridge id)kSecValueData] = value;
        status = SecItemAdd((__bridge CFDictionaryRef)attributes, nullptr);
    }
    return errorText(status);
}

QString PasswordVault::remove(const QString& archive) {
    if (!unlocked()) return QStringLiteral("Unlock the vault first.");
    auto* attributes = query(impl_->keychain, account(archive));
    return errorText(SecItemDelete((__bridge CFDictionaryRef)attributes));
}

QStringList PasswordVault::archives() const {
    QStringList files;
    if (!unlocked()) return files;
    auto* attributes = query(impl_->keychain);
    attributes[(__bridge id)kSecReturnAttributes] = @YES;
    attributes[(__bridge id)kSecMatchLimit] = (__bridge id)kSecMatchLimitAll;
    CFTypeRef found = nullptr;
    if (SecItemCopyMatching((__bridge CFDictionaryRef)attributes, &found) != errSecSuccess) return files;
    NSArray<NSDictionary*>* records = CFBridgingRelease(found);
    for (NSDictionary* record in records) {
        NSString* name = record[(__bridge id)kSecAttrAccount];
        if (name) files << QString::fromNSString(name);
    }
    files.sort(Qt::CaseInsensitive);
    return files;
}

} // namespace bs
