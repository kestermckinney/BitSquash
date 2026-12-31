#pragma once

#include <QJsonObject>
#include <QJsonArray>
#include <QWebEngineView>
#include <functional>

namespace bs {

// Whether a part of the archive view shows, such as "sidebar", "inspector", "path-bar" or "hidden".
bool viewChoice(const QString& name);

class ArchiveScreen final : public QWebEngineView {
    Q_OBJECT

public:
    explicit ArchiveScreen(QWidget* parent = nullptr);
    void setArchive(const QJsonObject& archive);
    void viewCommand(const QString& command);
    void setEntryPreview(const QJsonObject& preview);
    void setThumbnails(const QJsonObject& thumbnails);
    void setFavorites(const QJsonArray& favorites);
    void setRecent(const QJsonArray& paths);

signals:
    void archiveAction(const QString& action, const QString& path);
    void helpRequested(const QString& text);

private:
    void renderArchive();

    QJsonObject archive_;
    QJsonArray favorites_;
    bool loaded_ = false;
};

void showPreferences(QWidget* parent, const QString& screen,
                     std::function<void(const QString&)> action = {});

} // namespace bs
