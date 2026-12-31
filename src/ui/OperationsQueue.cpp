#include "OperationsQueue.h"
#include "HelpWindow.h"

#include "Preferences.h"
#include "core/ArchiveJob.h"
#include "core/ArchiveAccess.h"
#include "platform/DesktopServices.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QHideEvent>
#include <QInputDialog>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QShowEvent>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QSet>
#include <QVBoxLayout>

#include <algorithm>
#include <condition_variable>
#include <array>
#include <climits>
#include <mutex>

namespace bs {
namespace {

enum class State { Waiting, Running, Paused, Password, Cancelling, Cancelled, Complete, Failed };

constexpr int cancelled = -1;
constexpr int needsPassword = -2;

struct JobControl {
    std::mutex mutex;
    std::condition_variable changed;
    bool paused = false;
    bool cancelled = false;

    bool wait() {
        std::unique_lock lock(mutex);
        changed.wait(lock, [this] { return !paused || cancelled; });
        return !cancelled;
    }
};

QString operationName(BatchOperation operation) {
    switch (operation) {
    case BatchOperation::Extract: return QDialog::tr("Extract");
    case BatchOperation::Compress: return QDialog::tr("Compress");
    case BatchOperation::Test: return QDialog::tr("Test");
    }
}

QString stateName(State state) {
    switch (state) {
    case State::Waiting: return QDialog::tr("Waiting");
    case State::Running: return QDialog::tr("Running");
    case State::Paused: return QDialog::tr("Paused");
    case State::Password: return QDialog::tr("Waiting for password");
    case State::Cancelling: return QDialog::tr("Cancelling");
    case State::Cancelled: return QDialog::tr("Cancelled");
    case State::Complete: return QDialog::tr("Complete");
    case State::Failed: return QDialog::tr("Failed");
    }
}

Status perform(BatchOperation operation, const QString& input, const QString& target,
               const std::string& password, const ExtractOptions& extract, JobControl& control, ProgressCallback progress) {
    auto checkpoint = [&](std::uint64_t current, std::uint64_t total) {
        if (control.wait()) progress(current, total);
    };
    if (!control.wait()) return Status::failure(cancelled, {});
    Result<ArchiveAccess> reader = Error{};
    if (operation != BatchOperation::Compress) {
        reader = ArchiveAccess::open(input.toStdString(), password);
        if (!reader && reader.error().code == archivePasswordRequired) return Status::failure(needsPassword, {});
        if (!reader) return Status::failure(reader.error().code, reader.error().message);
        if (password.empty()) {
            const auto entries = reader.value().entries();
            if (!entries) return Status::failure(entries.error().code, entries.error().message);
            if (std::ranges::any_of(entries.value(), &ArchiveEntry::isEncrypted)) {
                return Status::failure(needsPassword, {});
            }
        }
    }
    const auto cancel = [&control] { return !control.wait(); };
    if (operation == BatchOperation::Test) return reader.value().test(password, checkpoint, cancel);

    const auto dest = QFileInfo(target).absoluteDir();
    QTemporaryDir stage(dest.filePath(QStringLiteral(".bitsquash-XXXXXX")));
    if (!stage.isValid()) return Status::failure(1, stage.errorString().toStdString());
    const auto staged = stage.filePath(QStringLiteral("result"));
    Status result;
    if (operation == BatchOperation::Extract) {
        auto settings = extract;
        settings.password = password;
        settings.overwrite = false;
        settings.progress = checkpoint;
        settings.shouldCancel = cancel;
        result = reader.value().extract(staged.toStdString(), settings);
    } else {
        AddOptions settings;
        settings.shouldCancel = cancel;
        result = createArchiveFile(std::filesystem::u8path(staged.toStdString()), {std::filesystem::u8path(input.toStdString())}, ArchiveFormat::Zip, settings, checkpoint);
    }
    if (!result) return result;
    std::unique_lock lock(control.mutex);
    control.changed.wait(lock, [&control] { return !control.paused || control.cancelled; });
    if (control.cancelled) return Status::failure(cancelled, {});
    const auto published = operation == BatchOperation::Extract ? QDir().rename(staged, target)
                                                                 : QFile::rename(staged, target);
    if (!published) return Status::failure(1, QDialog::tr("Cannot write %1").arg(target).toStdString());
    return result;
}

} // namespace

struct OperationsQueue::Job {
    BatchOperation operation;
    QString input;
    QString target;
    ExtractOptions extract;
    std::function<QString(const QString&, const QString&)> whenComplete;
    int row;
    State state = State::Waiting;
    QString message;
    std::string password;
    int progress = 0;
    QElapsedTimer elapsed;
    std::shared_ptr<JobControl> control = std::make_shared<JobControl>();
    bool active = false;
    bool observeOnly = false;
    std::shared_ptr<std::atomic_bool> cancelObserved; // Shared with the Cancel button of the main window.
    mutable int lastBadge = -3;
};

OperationsQueue::OperationsQueue(QWidget* parent, std::function<void(const QString&, const QString&)> log)
    : QDialog(parent), log_(std::move(log)) {
    setWindowTitle(tr("Work Queue"));
    resize(780, 440);
    setAcceptDrops(true);
    auto* layout = new QVBoxLayout(this);
    auto* buttons = new QHBoxLayout;
    layout->addLayout(buttons);
    auto addButton = [this, &buttons](const QString& title, auto action) {
        auto* button = new QPushButton(title, this);
        buttons->addWidget(button);
        connect(button, &QPushButton::clicked, this, action);
        return button;
    };
    addButton(tr("Extract…"), [this] { choose(BatchOperation::Extract); });
    addButton(tr("Compress…"), [this] { choose(BatchOperation::Compress); });
    addButton(tr("Test…"), [this] { choose(BatchOperation::Test); });
    buttons->addStretch();

    table_ = new QTableWidget(0, 5, this);
    table_->setHorizontalHeaderLabels({tr("File"), tr("Operation"), tr("Status"), tr("Progress"), tr("Time left")});
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(table_);
    buttons = new QHBoxLayout;
    layout->addLayout(buttons);
    pause_ = addButton(tr("Pause"), [this] { pauseOrResume(); });
    cancel_ = addButton(tr("Cancel Job"), [this] { cancel(); });
    password_ = addButton(tr("Enter Password…"), [this] { providePassword(); });
    reveal_ = addButton(tr("Show Result"), [this] {
        const auto* job = selected();
        if (job) revealInFileManager(job->target);
    });
    details_ = addButton(tr("View Error"), [this] {
        const auto* job = selected();
        if (job) QMessageBox::warning(this, tr("Job Failed"), job->message);
    });
    buttons->addStretch();
    auto* help = new QDialogButtonBox(this);
    addHelpButton(help, HelpTopic::Queue);
    buttons->addWidget(help);
    connect(table_, &QTableWidget::itemSelectionChanged, this, [this] { updateButtons(); });
    auto* badgeTimer = new QTimer(this);
    badgeTimer->setInterval(2500);
    connect(badgeTimer, &QTimer::timeout, this, [this] {
        QSet<QString> activePaths;
        for (const auto& job : jobs_) if (job->active) activePaths.insert(job->input);
        for (const auto& path : activePaths) refreshFinder(path);
    });
    badgeTimer->start();
    updateButtons();
}

OperationsQueue::~OperationsQueue() {
    for (const auto& job : jobs_) {
        if (!job->active) continue;
        {
            std::lock_guard lock(job->control->mutex);
            job->control->cancelled = true;
        }
        job->control->changed.notify_all();
        publishFinderProgress(job->input, -2);
    }
}

void OperationsQueue::choose(BatchOperation operation, QStringList paths) {
    if (paths.isEmpty()) paths = QFileDialog::getOpenFileNames(this, tr("Choose Files"));
    if (paths.isEmpty()) return;
    QString output;
    if (operation != BatchOperation::Test) {
        output = QFileDialog::getExistingDirectory(this, tr("Choose Output Folder"));
        if (output.isEmpty()) return;
    }
    add(operation, paths, output);
}

void OperationsQueue::add(BatchOperation operation, const QStringList& paths, const QString& output,
                          const ExtractOptions& settings, std::function<QString(const QString&, const QString&)> whenComplete) {
    for (const auto& input : paths) {
        const auto path = QDir::cleanPath(input); // Folders dropped from Finder end with a slash.
        auto job = std::make_shared<Job>();
        job->operation = operation;
        job->input = path;
        job->extract = settings;
        job->whenComplete = whenComplete;
        job->row = table_->rowCount();
        const auto name = QFileInfo(path).fileName();
        if (operation != BatchOperation::Test) {
            const QDir folder(output.isEmpty() ? QFileInfo(path).absolutePath() : output);
            const auto extension = operation == BatchOperation::Extract ? QStringLiteral(".contents") : QStringLiteral(".zip");
            const auto taken = [this](const QString& target) {
                return QFileInfo::exists(target) || std::ranges::any_of(jobs_, [&](const auto& other) {
                    return other->target == target && other->state != State::Failed && other->state != State::Cancelled &&
                           other->state != State::Complete;
                });
            };
            job->target = folder.filePath(name + extension);
            // People often take several items from one archive, one after another.
            for (int number = 2; !settings.onlyPaths.empty() && taken(job->target); ++number) {
                job->target = folder.filePath(QStringLiteral("%1 %2%3").arg(name).arg(number).arg(extension));
            }
            if (taken(job->target)) {
                job->state = State::Failed;
                job->message = tr("An output already exists or is queued at %1.").arg(job->target);
                log_(job->message, job->input);
            }
        }
        table_->insertRow(job->row);
        for (int col = 0; col < table_->columnCount(); ++col) {
            table_->setItem(job->row, col, new QTableWidgetItem);
        }
        table_->item(job->row, 0)->setText(name);
        table_->item(job->row, 0)->setToolTip(path);
        table_->item(job->row, 1)->setText(operationName(operation));
        jobs_.push_back(job);
        refresh(*job);
    }
    if (!jobs_.empty() && !selected()) table_->selectRow(jobs_.front()->row);
    dispatch();
}

void OperationsQueue::observeExtraction(const QString& input, const QString& target, const QFuture<Status>& future,
                                        std::shared_ptr<std::atomic_bool> cancel) {
    auto job = std::make_shared<Job>();
    job->operation = BatchOperation::Extract;
    job->input = input;
    job->target = target;
    job->row = table_->rowCount();
    job->active = true;
    job->observeOnly = true;
    job->cancelObserved = std::move(cancel);
    job->state = State::Running;
    job->elapsed.start();
    table_->insertRow(job->row);
    for (int column = 0; column < table_->columnCount(); ++column) {
        table_->setItem(job->row, column, new QTableWidgetItem);
    }
    table_->item(job->row, 0)->setText(QFileInfo(input).fileName());
    table_->item(job->row, 0)->setToolTip(input);
    table_->item(job->row, 1)->setText(operationName(job->operation));
    jobs_.push_back(job);
    refresh(*job);
    auto* watcher = new QFutureWatcher<Status>(this);
    connect(watcher, &QFutureWatcher<Status>::progressValueChanged, this, [this, job](int value) {
        job->progress = value;
        refresh(*job);
    });
    connect(watcher, &QFutureWatcher<Status>::finished, this, [this, job, watcher] {
        const auto result = watcher->result();
        watcher->deleteLater();
        job->active = false;
        job->state = result ? State::Complete : job->cancelObserved && job->cancelObserved->load() ? State::Cancelled : State::Failed;
        job->message = QString::fromStdString(result ? result.warning : result.error.message);
        if (result) job->progress = 1000;
        refresh(*job);
        dispatch();
    });
    watcher->setFuture(future);
}

bool OperationsQueue::hasWork() const {
    return std::ranges::any_of(jobs_, [](const auto& job) {
        return job->active || job->state == State::Waiting || job->state == State::Paused ||
               job->state == State::Password;
    });
}

void OperationsQueue::dispatch() {
    constexpr std::array jobLimits{2, 1, 2, 3, 4, 6, 8, 16};
    const auto setting = preference("prefs-advanced", "jobs-at-once", 0).toInt();
    const auto maxJobs = jobLimits[std::clamp(setting, 0, static_cast<int>(jobLimits.size()) - 1)];
    auto running = std::ranges::count_if(jobs_, [](const auto& job) { return job->active; });
    for (const auto& job : jobs_) {
        if (running >= maxJobs) break;
        if (job->state != State::Waiting) continue;
        ++running;
        job->active = true;
        job->state = State::Running;
        job->progress = 0;
        job->elapsed.start();
        refresh(*job);
        auto* watcher = new QFutureWatcher<Status>(this);
        connect(watcher, &QFutureWatcher<Status>::progressValueChanged, this, [this, job](int value) {
            job->progress = value;
            refresh(*job);
        });
        connect(watcher, &QFutureWatcher<Status>::finished, this, [this, job, watcher] {
            const auto result = watcher->result();
            watcher->deleteLater();
            job->active = false;
            job->password.clear();
            if (result && job->state != State::Cancelling) {
                job->state = State::Complete;
                job->progress = 1000;
            } else if (result.error.code == needsPassword && job->state != State::Cancelling) {
                job->state = State::Password;
            } else if (job->state == State::Cancelling &&
                       (!result || job->operation == BatchOperation::Test)) {
                job->state = State::Cancelled;
            } else if (result) {
                // The operation had already published its output when cancellation arrived.
                job->state = State::Complete;
                job->progress = 1000;
            } else {
                job->state = State::Failed;
                job->message = QString::fromStdString(result.error.message);
            }
            if (job->state == State::Complete) {
                job->message = QString::fromStdString(result.warning);
                // A warning means something was left out, so the original must stay.
                if (job->whenComplete && result.warning.empty()) job->message = job->whenComplete(job->input, job->target);
            }
            auto message = tr("%1 — %2").arg(QFileInfo(job->input).fileName(), stateName(job->state));
            if (!job->message.isEmpty()) message += QStringLiteral(". ") + job->message;
            log_(message, job->input);
            refresh(*job);
            dispatch();
        });
        watcher->setFuture(runArchiveJob([job, password = job->password](ProgressCallback progress) {
            return perform(job->operation, job->input, job->target, password, job->extract, *job->control, std::move(progress));
        }));
    }
}

void OperationsQueue::refreshFinder(const QString& path) {
    int progress = -2;
    for (const auto& job : jobs_) {
        if (job->input == path && job->active) progress = std::max(progress, job->progress > 0 ? job->progress / 100 : -1);
    }
    publishFinderProgress(path, progress);
}

void OperationsQueue::refresh(const Job& job) {
    const int progress = !job.active ? -2 : job.progress > 0 ? job.progress / 100 : -1;
    if (progress != job.lastBadge) {
        job.lastBadge = progress;
        refreshFinder(job.input);
    }
    table_->item(job.row, 2)->setText(stateName(job.state));
    table_->item(job.row, 2)->setToolTip(job.message);
    table_->item(job.row, 3)->setText(job.progress > 0 ? QStringLiteral("%1%").arg(job.progress / 10) : QString());
    QString remaining;
    if (job.state == State::Running && job.progress > 0 && job.progress < 1000) {
        const auto seconds = job.elapsed.elapsed() * (1000 - job.progress) / job.progress / 1000;
        remaining = tr("%n s", nullptr, static_cast<int>(std::min<qint64>(seconds, INT_MAX)));
    }
    table_->item(job.row, 4)->setText(remaining);
    updateButtons();
}

OperationsQueue::Job* OperationsQueue::selected() const {
    const int row = table_->currentRow();
    return row >= 0 && static_cast<std::size_t>(row) < jobs_.size() ? jobs_[row].get() : nullptr;
}

void OperationsQueue::updateButtons() {
    const auto* job = selected();
    const auto state = job ? job->state : State::Complete;
    const bool canPause = job && !job->observeOnly &&
        (state == State::Waiting || state == State::Running || state == State::Paused);
    pause_->setEnabled(canPause);
    pause_->setText(state == State::Paused ? tr("Resume") : tr("Pause"));
    cancel_->setEnabled(canPause || state == State::Password || (state == State::Running && job->cancelObserved));
    password_->setEnabled(state == State::Password);
    reveal_->setEnabled(state == State::Complete && job && !job->target.isEmpty());
    details_->setEnabled(state == State::Failed);
}

void OperationsQueue::pauseOrResume() {
    auto* job = selected();
    if (!job) return;
    {
        std::lock_guard lock(job->control->mutex);
        if (job->state == State::Paused) {
            job->control->paused = false;
            job->state = job->active ? State::Running : State::Waiting;
        } else {
            job->control->paused = true;
            job->state = State::Paused;
        }
    }
    job->control->changed.notify_all();
    refresh(*job);
    dispatch();
}

void OperationsQueue::cancel() {
    auto* job = selected();
    if (!job) return;
    if (job->active && QMessageBox::question(this, tr("Cancel Job"), tr("Cancel the selected job?")) != QMessageBox::Yes) return;
    if (job->state != State::Waiting && job->state != State::Running &&
        job->state != State::Paused && job->state != State::Password) return;
    {
        std::lock_guard lock(job->control->mutex);
        job->control->cancelled = true;
    }
    job->control->changed.notify_all();
    if (job->cancelObserved) job->cancelObserved->store(true);
    job->state = job->active ? State::Cancelling : State::Cancelled;
    job->password.clear();
    refresh(*job);
    dispatch();
}

void OperationsQueue::providePassword() {
    auto* job = selected();
    if (!job || job->state != State::Password) return;
    bool accepted = false;
    const auto password = QInputDialog::getText(this, tr("Archive Password"), QFileInfo(job->input).fileName(),
                                                QLineEdit::Password, {}, &accepted);
    if (!accepted || password.isEmpty() || job->state != State::Password) return;
    job->password = password.toStdString();
    job->state = State::Waiting;
    refresh(*job);
    dispatch();
}

void OperationsQueue::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (visibilityChanged_) visibilityChanged_();
}

void OperationsQueue::hideEvent(QHideEvent* event) {
    QDialog::hideEvent(event);
    if (visibilityChanged_) visibilityChanged_();
}

void OperationsQueue::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void OperationsQueue::dropEvent(QDropEvent* event) {
    QStringList paths;
    for (const auto& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) paths << url.toLocalFile();
    }
    if (paths.isEmpty()) return;
    event->acceptProposedAction();
    bool accepted = false;
    const QStringList choices{tr("Extract"), tr("Compress"), tr("Test")};
    const auto choice = QInputDialog::getItem(this, tr("Queue Files"), tr("Operation"), choices, 0, false, &accepted);
    if (accepted) choose(static_cast<BatchOperation>(choices.indexOf(choice)), paths);
}

} // namespace bs
