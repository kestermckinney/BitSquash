#pragma once

#include "core/AppLink.h"

#include <QList>
#include <QObject>
#include <QStringList>

#include <functional>
#include <optional>

namespace bs {

// Parses the arguments passed by the desktop file and by the file-manager
// integration (--bitsquash-action, --preset, --to, --bitsquash-link).
std::optional<AppLink> parseLinuxArguments(const QStringList& arguments);

// Owns the session-bus name used for single-instance activation and for
// requests from desktop integration helpers.
class LinuxIntegration final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.bitsquash.BitSquash")
public:
    explicit LinuxIntegration(QObject* parent = nullptr);

    bool registerService();
    void setHandlers(std::function<void(const AppLink&)> open, std::function<void()> activate);

    static bool busAvailable();
    static bool serviceRunning();
    static bool sendLink(const AppLink& link);
    static bool sendActivate();

public slots:
    Q_SCRIPTABLE void Action(const QString& action, const QStringList& files, const QStringList& items,
                             const QString& preset, const QString& place, bool trusted);
    Q_SCRIPTABLE void Activate();

private:
    void deliver(const AppLink& link);

    std::function<void(const AppLink&)> open_;
    std::function<void()> activate_;
    QList<AppLink> pending_;
    bool pendingActivate_ = false;
};

} // namespace bs
