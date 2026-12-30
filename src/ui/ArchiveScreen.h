#pragma once

#include <QJsonObject>
#include <QJsonArray>
#include <QWebEngineView>
#include <functional>

namespace bs {

class ArchiveScreen final : public QWebEngineView {
    Q_OBJECT

public:
    explicit ArchiveScreen(QWidget* parent = nullptr);
    void setArchive(const QJsonObject& archive);
    void viewCommand(const QString& command);
    void setEntryPreview(const QJsonObject& preview);
    void setThumbnails(const QJsonObject& thumbnails);
    void setFavorites(const QJsonArray& favorites);

signals:
    void archiveAction(const QString& action, const QString& path);
    void previewRequested(const QString& screen);
    void helpRequested(const QString& text);

private:
    void renderArchive();

    QJsonObject archive_;
    QJsonArray favorites_;
    bool loaded_ = false;
};

void showPreferences(QWidget* parent, const QString& screen,
                     std::function<void(const QString&)> action = {});
void showScreenGallery(QWidget* parent, const QString& screen = {});

} // namespace bs
