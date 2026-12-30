#pragma once

#include <QStringList>
#include <memory>

namespace bs {

class PasswordVault {
public:
    PasswordVault();
    ~PasswordVault();
    bool exists() const;
    bool unlocked() const;
    QString unlock(const QString& masterPassword, int idleSeconds);
    void lock();
    QString changePassword(const QString& current, const QString& replacement);
    QString reset(); // Deletes the vault and every password in it.
    QString password(const QString& archive) const;
    QString save(const QString& archive, const QString& password);
    QString remove(const QString& archive);
    QStringList archives() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace bs
