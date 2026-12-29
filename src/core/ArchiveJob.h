#pragma once

#include "engine/ZipArchive.h"

#include <QFuture>

namespace bs {

using ArchiveOperation = std::function<Status(ProgressCallback)>;

QFuture<Status> runArchiveJob(ArchiveOperation operation);

} // namespace bs
