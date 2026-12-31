#pragma once

#include "core/Presets.h"

#include <atomic>
#include "core/ArchiveJob.h"
#include "platform/PasswordVault.h"
#include "CompletionAction.h"

#include <QMainWindow>
#include <QHash>
#include <QTemporaryDir>
#include <QStringList>

class QAction;
class QCloseEvent;
class QDragEnterEvent;
class QDropEvent;
class QHideEvent;
class QNetworkAccessManager;
class QProgressBar;
class QPushButton;
class QShowEvent;
class QSystemTrayIcon;
class QTabBar;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;

namespace bs {

struct AppLink;
class HelpLine;

class ArchiveScreen;
class EditableArchive;
class OperationsQueue;

class MainWindow final : public QMainWindow {
public:
    MainWindow();
    void openArchive(const QString& path, const std::string& password = {});
    void openWithAction(const QString& action, const QStringList& paths);
    void openLink(const AppLink& link);

    bool hasMenuBarIcon() const;

protected:
    bool event(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void changeEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void buildMenus();
    void runMenuCommand(const QString& action, const QString& place = {});
    void selectPath(const QString& path);
    void selectPaths(const QStringList& paths);
    // Makes the next startJob() show a Cancel button. The job checks the returned function.
    std::function<bool()> cancellableJob();
    void cancelJob();
    void requestLivePreview(const QString& path);
    void startLivePreview();
    void requestThumbnails(const QString& paths);
    void dragEntry(const QString& path);
    enum class TabChange { Keep, Append, Activate };
    struct ArchiveTab {
        QString path;
        QStringList versions;
        QStringList cutPaths;
        QString cutArchive;
        int version = -1;
        int savedVersion = -1;
        bool direct = false;
        std::string password;

        bool modified() const { return version != savedVersion; }
        QString dataPath() const { return versions.value(version, path); }
    };

    void loadArchive(const QString& displayPath, const QString& dataPath, bool newDocument,
                     TabChange change = TabChange::Keep, int tab = -1,
                     const std::string& password = {}, bool remember = false);
    void stashCurrentTab();
    void setActiveTab(int index);
    void updateTabLabel();
    void activateTab(int index);
    void closeTab(int index);
    void editArchive(const QString& label, std::function<Status(EditableArchive&)> edit, bool saveImmediately = false);
    void saveArchive(bool saveAs = false);
    bool confirmCloseArchive();
    void closeArchive();
    void addFiles(QStringList files = {}, bool interactive = true);
    void removeEntries(const QString& scope);
    void renameEntries();
    void pasteEntries();
    void newFolder();
    void previewEntry(bool external = false, bool checksum = false);
    void showTranscript();
    void appendTranscript(const QString& message, const QString& archive = {});
    OperationsQueue* operationsQueue();
    void showQueue();
    void updateMenuBarIcon();
    void quitApplication();
    void toggleCollectMode();
    void startCollecting(const QStringList& paths);
    void collectClipboard();
    void runBatch(bool extracting);
    void slideshow();
    void archiveComment();
    void watchExternalEdit(const QString& path, const QString& entry, bool encrypted);
    void showHash();
    void extractTo(const QString& destination, ExtractOptions settings, bool showFiles = false, bool remember = false,
                   CompletionAction completion = {}, int archiveDisposition = 0, const QString& archiveFolder = {}, bool closeWhenDone = false,
                   bool openFiles = false);
    void queueExtraction(const Preset& preset, const QStringList& paths, QWidget* parent, const QStringList& items = {});
    void cleanTranscripts();
    void extractPreset(const QString& directory);
    QString dataPath() const;
    void addRecent(const QString& path);
    void setRecent(const QStringList& paths);
    void updateRecentMenu();
    void createArchive(QStringList inputs = {}, bool zipPreset = false, bool encrypted = false,
                       const QString& presetId = {});
    void extractArchive(const QString& presetId = {});
    void testArchive();
    void filterEntries(const QString& query);
    void startJob(const QString& label, ArchiveOperation operation,
                  std::function<void()> onSuccess, const QString& extractionDestination = {},
                  std::function<bool(const Error&)> onFailure = {});
    void updateActions();
    bool askPassword(std::string& password, bool* remember = nullptr, bool trySaved = true);
    bool unlockVault();
    void rememberPassword(const QString& archive, const std::string& secret);
    void showVault();
    void changeVaultPassword();
    void resetVault();
    void showAbout();
    void showWelcome();
    void manageCli(bool install);
    void checkForUpdates(bool manual);
    void manageFavorites();
    void manageFileRules();
    void activateEntry(const QString& path);
    enum class Place { Sidebar, MoveMenu, ExtractMenu };
    QStringList favoriteFolders(Place surface = Place::Sidebar) const;
    void updateFavorites();
    void changePassword();

    PasswordVault vault_;
    HelpLine* helpLine_ = nullptr;
    bool attemptSavedPassword_ = true;
    QTemporaryDir workDirectory_;
    QTemporaryDir previews_;
    QStringList versions_;
    QStringList transcript_;
    QStringList cutPaths_;
    QStringList collectedPaths_;
    QString collectArchive_;
    QTimer* collectTimer_ = nullptr;
    qint64 clipboardRevision_ = 0;
    QString cutArchive_;
    int version_ = -1;
    int savedVersion_ = -1;
    bool zip_ = false;
    bool editableSevenZip_ = false;
    std::string archivePassword_;
    bool direct_ = false;
    QString archivePath_;
    std::vector<ArchiveEntry> archiveEntries_;
    QString archiveSearch_;
    QHash<QString, QTreeWidgetItem*> entryItems_;
    QStringList recentPaths_;
    bool busy_ = false;
    bool encrypted_ = false;
    unsigned documentGeneration_ = 0;
    QString previewSelection_;
    bool previewRunning_ = false;
    bool thumbnailsRunning_ = false;
    QString pendingThumbnails_;
    unsigned previewRevision_ = 0;
    QHash<QString, QAction*> commands_; // Menu items by the command they run
    QMenu* recent_ = nullptr;
    QTreeWidget* tree_ = nullptr;

    ArchiveScreen* screen_ = nullptr;
    QTabBar* tabBar_ = nullptr;
    QList<ArchiveTab> tabs_;
    int activeTab_ = -1;
    QProgressBar* progress_ = nullptr;
    QPushButton* cancelJob_ = nullptr;
    std::shared_ptr<std::atomic_bool> nextCancel_;
    std::shared_ptr<std::atomic_bool> activeCancel_;
    OperationsQueue* queue_ = nullptr;
    QSystemTrayIcon* tray_ = nullptr;
    QAction* trayMainWindow_ = nullptr;
    QAction* trayWorkQueue_ = nullptr;
    QNetworkAccessManager* updateManager_ = nullptr;
    bool updateCheckRunning_ = false;
};

} // namespace bs
