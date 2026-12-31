#pragma once

#include "CompletionAction.h"

#include "core/ArchiveLayout.h"
#include "engine/ArchiveReader.h"

#include <QStringList>

class QWidget;

namespace bs {

struct SaveRequest {
    QStringList inputs;
    QString path;
    ArchiveFormat format;
    QString suffix;
    AddOptions options;
    ArchiveLayout layout;
    bool closeWhenDone = false;
    bool rememberPassword = false;
    bool onePerItem = false;
    QString moveOriginalsTo;
    bool trashOriginals = false;
    CompletionAction completion;
};

// Lets the user choose the files and all options of a new archive.
std::optional<SaveRequest> chooseSave(QWidget* parent, const QStringList& inputs, bool zipPreset,
                                      bool encrypted, const QString& presetId);

} // namespace bs
