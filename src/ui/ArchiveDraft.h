#pragma once

#include <QStringList>
#include <optional>

class QWidget;

namespace bs {

struct ArchiveDraft {
    QString name;
    QStringList inputs;
};

std::optional<ArchiveDraft> prepareArchive(QWidget* parent, const QStringList& inputs = {});

} // namespace bs
