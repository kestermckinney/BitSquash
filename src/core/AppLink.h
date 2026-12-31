#pragma once

#include "Presets.h"

#include <QStringList>
#include <QUrl>

#include <optional>

namespace bs {

// A request that another program sends to the app, such as
//   bitsquash://open/Users/me/photos.zip
//   bitsquash://extract/Unpack%20and%20tidy?/Users/me/photos.zip
//   bitsquash://collect
// The extensions use the longer form with file=, item=, preset=, to= and key= values.
struct AppLink {
    QString action;
    QStringList files;
    QStringList items;    // Entries to extract. Empty means the entire archive.
    QString preset;       // Preset identifier or name
    QString place;        // "here" or "desktop"
    bool missing = false; // The link names a file that does not exist
    bool trusted = false; // The link comes from one of our own extensions
};

AppLink parseAppLink(const QUrl& url);

#ifdef Q_OS_WIN
// Reads the arguments that the File Explorer menu starts the app with. Large selections come in a file, which this removes.
std::optional<AppLink> parseExplorerArguments(const QStringList& arguments);
#endif

// Secret that the extensions add to their links. Web pages cannot read it.
QString appLinkKey();

// Finds a preset by identifier, or by name without regard to case.
std::optional<Preset> findPreset(const QString& kind, const QString& name);

} // namespace bs
