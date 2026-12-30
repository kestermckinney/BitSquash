#include "PasswordVault.h"

namespace bs {

struct PasswordVault::Impl {};

PasswordVault::PasswordVault() = default;
PasswordVault::~PasswordVault() = default;
bool PasswordVault::exists() const { return false; }
bool PasswordVault::unlocked() const { return false; }
QString PasswordVault::unlock(const QString&, int) { return QStringLiteral("The password vault requires macOS."); }
void PasswordVault::lock() {}
QString PasswordVault::changePassword(const QString&, const QString&) { return unlock({}, 0); }
QString PasswordVault::reset() { return unlock({}, 0); }
QString PasswordVault::password(const QString&) const { return {}; }
QString PasswordVault::save(const QString&, const QString&) { return unlock({}, 0); }
QString PasswordVault::remove(const QString&) { return unlock({}, 0); }
QStringList PasswordVault::archives() const { return {}; }

} // namespace bs
