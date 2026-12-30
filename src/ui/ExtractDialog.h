#pragma once

#include "CompletionAction.h"

#include "engine/ZipArchive.h"

#include <QStringList>

class QWidget;

namespace bs {

struct ExtractionRequest {
    QString destination;
    ExtractOptions options;
    bool showFiles = false;
    bool openFiles = false;
    bool closeWhenDone = false;
    bool passwordRequired = false;
    CompletionAction completion;
    int archiveDisposition = 0;
    QString archiveFolder;
};

std::optional<ExtractionRequest> chooseExtraction(
    QWidget* parent, const QString& archivePath, const std::vector<ArchiveEntry>& entries,
    const QStringList& selected, const QString& presetId = {});

} // namespace bs
