#include "ArchiveJob.h"
#include "Presets.h"

#include <QPromise>
#include <QtConcurrentRun>

#include <algorithm>
#include <exception>
#ifdef __APPLE__
#include <pthread/qos.h>
#endif

namespace bs {

namespace {

// Lowers the priority of the current pool thread until the job ends.
class JobPriority {
public:
    JobPriority() {
#ifdef __APPLE__
        if (!preference("prefs-advanced", "run-at-low-priority", false).toBool()) return;
        previous_ = qos_class_self();
        lowered_ = pthread_set_qos_class_self_np(QOS_CLASS_BACKGROUND, 0) == 0;
#endif
    }
    ~JobPriority() {
#ifdef __APPLE__
        if (lowered_) pthread_set_qos_class_self_np(previous_ == QOS_CLASS_UNSPECIFIED ? QOS_CLASS_DEFAULT : previous_, 0);
#endif
    }
    JobPriority(const JobPriority&) = delete;
    JobPriority& operator=(const JobPriority&) = delete;

private:
#ifdef __APPLE__
    qos_class_t previous_ = QOS_CLASS_DEFAULT;
    bool lowered_ = false;
#endif
};

} // namespace

QFuture<Status> runArchiveJob(ArchiveOperation operation) {
    return QtConcurrent::run([operation = std::move(operation)](QPromise<Status>& promise) {
        const JobPriority priority;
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
