#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>

namespace bs {

struct KdeMenuTarget {
    QString directory;
    int plasmaVersion = 6;
};

// True in a Plasma/KDE desktop session.
bool runningOnKdeDesktop();

// The user service-menu directory for the given Plasma generation.
QString kdeServiceMenuDirectory(const QString& dataHome, int plasmaVersion);

// Directories that should receive generated Dolphin service menus. Empty when
// the KDE integration package is not installed on this system.
QList<KdeMenuTarget> kdeServiceMenuTargets();

// Writes or removes the generated Dolphin service menus from the shared
// desktop-integration state. Only the user configuration directory is
// touched; the system menu cache is refreshed when available.
void publishKdeServiceMenus(const QJsonObject& state);

} // namespace bs
