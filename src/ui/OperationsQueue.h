#pragma once

#include <QDialog>
#include <QFuture>
#include "engine/ZipArchive.h"

#include <atomic>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

class QTableWidget;
class QPushButton;
class QDropEvent;
class QDragEnterEvent;
class QShowEvent;
class QHideEvent;

namespace bs {

enum class BatchOperation { Extract, Compress, Test };

class OperationsQueue final : public QDialog {
public:
    explicit OperationsQueue(QWidget* parent, std::function<void(const QString&, const QString&)> log);
    ~OperationsQueue() override;
    void add(BatchOperation operation, const QStringList& paths, const QString& output,
             const ExtractOptions& settings = {}, std::function<QString(const QString& input, const QString& target)> whenComplete = {});
    bool hasWork() const;
    void observeExtraction(const QString& input, const QString& target, const QFuture<Status>& future,
                           std::shared_ptr<std::atomic_bool> cancel = {});
    void setVisibilityChanged(std::function<void()> changed) { visibilityChanged_ = std::move(changed); }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    struct Job;
    void choose(BatchOperation operation, QStringList paths = {});
    void dispatch();
    void refresh(const Job& job);
    void refreshFinder(const QString& path);
    void updateButtons();
    void pauseOrResume();
    void cancel();
    void providePassword();
    Job* selected() const;

    std::vector<std::shared_ptr<Job>> jobs_;
    std::function<void(const QString&, const QString&)> log_;
    std::function<void()> visibilityChanged_;
    QTableWidget* table_ = nullptr;
    QPushButton* pause_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPushButton* password_ = nullptr;
    QPushButton* reveal_ = nullptr;
    QPushButton* details_ = nullptr;
};

} // namespace bs
