#include "ArchiveJob.h"

#include <QPromise>
#include <QtConcurrentRun>

#include <algorithm>
#include <exception>

namespace bs {

QFuture<Status> runArchiveJob(ArchiveOperation operation) {
    return QtConcurrent::run([operation = std::move(operation)](QPromise<Status>& promise) {
        constexpr int scale = 1000;
        promise.setProgressRange(0, scale);
        try {
            promise.addResult(operation([&](std::uint64_t current, std::uint64_t total) {
                if (total) {
                    const double fraction = static_cast<double>(std::min(current, total)) / total;
                    promise.setProgressValue(static_cast<int>(fraction * scale));
                }
            }));
        } catch (const std::exception& error) {
            promise.addResult(Status::failure(1, error.what()));
        }
    });
}

} // namespace bs
