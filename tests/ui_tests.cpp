#include "engine/ArchiveReader.h"
#include "core/ArchiveAccess.h"
#include "core/ArchiveJob.h"
#include "core/ArchiveNames.h"
#include "core/PresetRules.h"
#include "core/AppLink.h"
#include "platform/PasswordVault.h"
#include "engine/ExtractionWriter.h"
#include "ui/ExtractDialog.h"
#include "ui/SaveDialog.h"
#ifdef Q_OS_MACOS
#include "platform/SharedSettings.h"
#include <pthread/qos.h>
#endif
#include <archive.h>
#include <archive_entry.h>
#include <zip.h>
#include "core/EditableArchive.h"
#include "ui/ArchiveFilters.h"
#include "ui/ChecksumsDialog.h"
#include "ui/HelpLine.h"
#include "ui/HelpWindow.h"
#include "ui/ArchiveScreen.h"
#include "ui/MainWindow.h"
#include "ui/OperationsQueue.h"
#include "ui/PreferencesDialog.h"
#include "ui/Theme.h"
#include "ui/Slideshow.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QRegularExpression>
#include <QSet>
#include <QSpinBox>
#include <QEventLoop>
#include <QDropEvent>
#include <QImage>
#include <QInputDialog>
#include <QJsonObject>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QUrl>
#include <QTimer>
#include <QPointer>
#include <QProcess>
#include <QWebEnginePage>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QEnterEvent>
#include <QStatusBar>
#include <QMenuBar>
#include <QStyleHints>
#include <QUrlQuery>
#include <QAbstractButton>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>
#include <QTabBar>
#include <QTableWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

QVariant browserValue(QWebEngineView* screen, const QString& script) {
    QEventLoop loop;
    auto result = std::make_shared<QVariant>();
    const QPointer<QEventLoop> lifetime(&loop);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit); // Debug builds of the page engine are slow.
    screen->page()->runJavaScript(script, [lifetime, result](const QVariant& value) {
        *result = value;
        if (lifetime) lifetime->quit();
    });
    loop.exec();
    return *result;
}

QString takeAction(QSignalSpy& spy, const QString& expected) {
    for (int wait = 0; wait < 100 && spy.isEmpty(); ++wait) QTest::qWait(20);
    if (spy.isEmpty()) {
        QTest::qFail(qPrintable(QStringLiteral("No action; expected %1").arg(expected)), __FILE__, __LINE__);
        return {};
    }
    const auto args = spy.takeFirst();
    const auto actual = args.at(0).toString();
    if (actual != expected) {
        QTest::qFail(qPrintable(QStringLiteral("Expected action %1, got %2").arg(expected, actual)), __FILE__, __LINE__);
        return {};
    }
    return args.size() > 1 ? args.at(1).toString() : QString();
}

QAction* findMenuAction(QWidget& window, const QString& title) {
    for (auto* action : window.findChildren<QAction*>()) {
        if (!action->menu() && action->text().remove('&') == title) return action;
    }
    return nullptr;
}

QPushButton* findButton(QWidget* parent, const QString& text) {
    for (auto* button : parent->findChildren<QPushButton*>()) {
        if (button->text().remove('&') == text) return button;
    }
    return nullptr;
}

class UiTests : public QObject {
    Q_OBJECT
private slots:
    void checksumsCompare();
    void queueRunsOneRowPerInput();
    void opensAndSwitchesArchiveTabs();
    void checksFilenameEncryptedSevenZip();
    void editsNonSolidSevenZip();
    void sevenZipEntryNames();
    void opensSevenZipWithLargeListing();
    void sevenZipLinksAndPermissions();
    void failedSevenZipExtractionKeepsExistingFile();
    void renamedLayoutKeepsLinks_data();
    void renamedLayoutKeepsLinks();
    void extractionRenamesLinkTargets();
    void savesFilteredLayout();
    void refusesRenamedPathCollision();
    void appliesLegacyZipEncoding();
    void stagesExtractFolderReplacement();
    void validatesExtraSaveParameters();
    void matchesExtendedFilterRules();
    void movesArchiveToFavoriteFolder();
    void routesEmptyWorkspaceActions();
    void finderSelectionPrefillsNewArchive();
    void quitOnLastWindowSettingAppliesImmediately();
    void colorsFollowTheSystem();
    void recentArchivesCanBeRemoved();
    void folderNamesTheArchive();
    void newArchiveNeedsAName();
    void menusShowTheirState();
    void newArchiveTakesFilesInOneWindow();
    void settingsPageShowsStoredValues();
    void everySettingHasAnEffect();
    void namingAndEncodingSettings();
    void packagesStayClosed();
    void documentsExtractAtOnceWhenChosen();
    void speedSettingsReachTheJob();
    void convertsMenuSettings();
    void settingsPageMatchesPresetDefaults_data();
    void settingsPageMatchesPresetDefaults();
    void dialogsFollowBuiltInPresets();
    void queueRunsFollowUpAfterSuccess();
    void viewChoicesAreRemembered();
    void extensionsReadAppSettings();
    void extractedFilesInheritQuarantine_data();
    void extractedFilesInheritQuarantine();
    void savedArchiveKeepsQuarantine();
    void selectsSeveralEntries();
    void cancelsMainWindowExtraction();
    void parsesLinks();
    void linksExtractWithPresets();
    void linksAskBeforeExtracting();
    void linksCollectFiles();
    void publishesPresetsForExtensions();
    void queuedPresetMovesArchive();
    void vaultPasswordChangesAndResets();
    void everyMenuItemHasHelp();
    void linuxUsesPackageManagerForUpdates();
    void kdeShowsDolphinIntegration();
    void everyArchiveButtonHasHelp();
    void everySettingsButtonHasHelp();
    void everyDialogButtonHasHelp();
    void helpKeepsOtherMessages();
    void saveFieldsShowTheirText();
    void helpPageIsComplete();
    void helpButtonOpensItsTopic();
    void scrollsAndSearchesLargeListings();
    void archiveViewCommandsWork();
    void archivePageActionsRouteCorrectly();
    void preferencesBridgeValidatesAndRoutes();
    void preferencesControlsWork();
    void settingsButtonsOpenTheirWindow();
    void settingsChangesReachMainWindow();
    void mainWindowViewMenuReachesPage();
    void checksumsDialogActions();
    void favoritesAndFileRulesDialogs();
    void archiveFilterDialogActions();
    void operationsQueueButtonsAndDrop();
    void operationsQueuePauseResumeAndCancelRunning();
    void operationsQueueSchedulesAndNamesOutputs();
    void operationsQueueObservesExtraction();
    void transcriptDialogActions();
    void slideshowControls();
    void benchmarkArchive();
};

void UiTests::checksumsCompare() {
    QTemporaryDir temp;
    const auto input = temp.filePath("fixture.txt");
    QFile file(input);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write("123456789") == 9);
    file.close();

    QDialog parent;
    bs::showChecksums(&parent, {input});
    auto* dialog = parent.findChild<QDialog*>();
    QVERIFY(dialog);
    auto* hash = dialog->findChild<QLineEdit*>();
    auto* algorithm = dialog->findChild<QComboBox*>();
    auto* table = dialog->findChild<QTableWidget*>();
    QVERIFY(hash && algorithm && table);
    hash->setText("CBF43926");
    QTRY_COMPARE(algorithm->currentText(), "CRC32");
    QTRY_COMPARE(table->rowCount(), 1);
    QCOMPARE(table->item(0, 1)->text(), "cbf43926");
    QCOMPARE(table->item(0, 2)->text(), "✓ Match");
    hash->setText("ffffffff");
    QCOMPARE(table->item(0, 2)->text(), "✗ Mismatch");
}

void UiTests::queueRunsOneRowPerInput() {
    QTemporaryDir temp;
    const auto first = temp.filePath("first.txt");
    const auto second = temp.filePath("second.txt");
    for (const auto& path : {first, second}) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(path.toUtf8()) > 0);
    }

    QStringList messages;
    bs::OperationsQueue queue(nullptr, [&messages](const QString& message, const QString&) { messages << message; });
    queue.add(bs::BatchOperation::Compress, {first, second}, temp.path());
    QVERIFY(queue.hasWork());
    QTRY_VERIFY(!queue.hasWork());
    auto* table = queue.findChild<QTableWidget*>();
    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(table->item(0, 2)->text(), "Complete");
    QCOMPARE(table->item(1, 2)->text(), "Complete");
    QCOMPARE(messages.size(), 2);
    for (const auto& path : {first, second}) {
        auto archive = bs::ArchiveReader::open((path + ".zip").toStdString());
        QVERIFY(archive);
        QVERIFY(archive.value().test(""));
    }
}

void UiTests::opensAndSwitchesArchiveTabs() {
    QTemporaryDir temp;
    const auto file = temp.filePath("notes.txt");
    QFile notes(file);
    QVERIFY(notes.open(QIODevice::WriteOnly));
    QVERIFY(notes.write("testing") == 7);
    notes.close();

    const auto first = temp.filePath("First.zip");
    const auto second = temp.filePath("Second.zip");
    QVERIFY(bs::createArchiveFile(first.toStdString(), {file.toStdString()}, bs::ArchiveFormat::Zip));
    QVERIFY(bs::createArchiveFile(second.toStdString(), {file.toStdString()}, bs::ArchiveFormat::Zip));

    bs::MainWindow window;
    auto* tabs = window.findChild<QTabBar*>();
    QVERIFY(tabs);
    window.openArchive(first);
    QTRY_COMPARE(tabs->count(), 1);
    window.openArchive(second);
    QTRY_COMPARE(tabs->count(), 2);
    QTRY_VERIFY(window.windowTitle().startsWith("Second.zip"));
    auto* screen = window.findChild<bs::ArchiveScreen*>();
    QVERIFY(screen);
    const auto eval = [screen](const QString& script) { return browserValue(screen, script); };
    QTRY_VERIFY_WITH_TIMEOUT(eval("Boolean(document.querySelector('button[data-k=\"notes.txt\"]'))").toBool(), 4000);
    eval("document.querySelector('button[data-k=\"notes.txt\"]').click(); true");
    QTRY_VERIFY_WITH_TIMEOUT(eval("document.querySelector('#live-preview')?.textContent.includes('testing') || false").toBool(), 4000);
    tabs->setCurrentIndex(0);
    QTRY_VERIFY(window.windowTitle().startsWith("First.zip"));
    QCOMPARE(tabs->count(), 2);
}

void UiTests::checksFilenameEncryptedSevenZip() {
    if (bs::sevenZipExecutable().isEmpty()) QSKIP("7-Zip console tool not bundled");
    QTemporaryDir temp;
    const auto name = QStringLiteral("nonpublic-filename.txt");
    const auto input = temp.filePath(name);
    QFile file(input);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("archive data"), 12);
    file.close();

    bs::AddOptions options;
    options.password = "test passphrase";
    const auto archive = temp.filePath("locked.7z");
    auto created = bs::createArchive(archive.toStdString(), {input.toStdString()}, bs::ArchiveFormat::SevenZip, options);
    QVERIFY2(created, created.error.message.c_str());
    QFile raw(archive);
    QVERIFY(raw.open(QIODevice::ReadOnly));
    QVERIFY(!raw.readAll().contains(name.toUtf8()));
    const auto locked = bs::ArchiveAccess::open(archive.toStdString());
    QVERIFY(!locked);
    QCOMPARE(locked.error().code, bs::archivePasswordRequired);
    const auto wrong = bs::ArchiveAccess::open(archive.toStdString(), "wrong test passphrase");
    QVERIFY(!wrong);
    auto opened = bs::ArchiveAccess::open(archive.toStdString(), options.password);
    QVERIFY2(opened, opened ? "" : opened.error().message.c_str());
    QVERIFY(!opened.value().isEditableSevenZip());
    auto entries = opened.value().entries();
    QCOMPARE(entries.value().size(), 1u);
    QCOMPARE(entries.value().front().path, name.toStdString());
    QVERIFY(entries.value().front().isEncrypted);
    QVERIFY(opened.value().test({}));
    const auto destination = temp.filePath("unpacked");
    auto extracted = opened.value().extract(destination.toStdString(), {});
    QVERIFY2(extracted, extracted.error.message.c_str());
    QFile result(QDir(destination).filePath(name));
    QVERIFY(result.open(QIODevice::ReadOnly));
    QCOMPARE(result.readAll(), QByteArray("archive data"));
}

void UiTests::editsNonSolidSevenZip() {
    if (bs::sevenZipExecutable().isEmpty()) QSKIP("7-Zip console tool not bundled");
    QTemporaryDir temp;
    QVERIFY(QDir(temp.path()).mkdir("original"));
    for (const auto& path : {"original/keep.txt", "original/delete.txt", "new.txt"}) {
        QFile file(temp.filePath(path));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("test"), 4);
    }
    const auto archive = temp.filePath("editable.7z");
    auto created = bs::createArchive(archive.toStdString(), {temp.filePath("original").toStdString()}, bs::ArchiveFormat::SevenZip);
    QVERIFY2(created, created.error.message.c_str());
    auto open = bs::EditableArchive::open(archive, true);
    QVERIFY2(open, open ? "" : open.error().message.c_str());
    auto& editable = open.value();
    QVERIFY(editable.removeEntry("original/delete.txt"));
    const auto added = editable.addPath(temp.filePath("new.txt").toStdString(), "original/new.txt");
    QVERIFY2(added, added.error.message.c_str());
    QVERIFY(editable.renameEntry("original", "renamed"));
    QVERIFY(editable.renameEntry("original/keep.txt", "renamed/keep.txt"));
    QVERIFY(editable.renameEntry("original/new.txt", "renamed/new.txt"));
    const auto saved = editable.save();
    QVERIFY2(saved, saved.error.message.c_str());
    auto after = bs::ArchiveAccess::open(archive.toStdString());
    QVERIFY(after);
    QVERIFY(after.value().isEditableSevenZip());
    const auto listing = after.value().entries();
    QStringList names;
    for (const auto& entry : listing.value()) names << QString::fromStdString(entry.path);
    QVERIFY(names.contains("renamed/keep.txt"));
    QVERIFY(names.contains("renamed/new.txt"));
    QVERIFY(!names.contains("original/delete.txt"));
    QVERIFY(!names.contains("renamed/delete.txt"));
}

bool writeText(const QString& path, const QByteArray& content) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

QByteArray readText(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<unreadable>");
}

void UiTests::sevenZipEntryNames() {
    if (bs::sevenZipExecutable().isEmpty()) QSKIP("7-Zip console tool not bundled");
    QTemporaryDir temp;
    namespace fs = std::filesystem;
    // std::filesystem keeps the exact bytes. QFile would decompose accented names on macOS.
    const std::vector<std::string> names{"caf\xc3\xa9.txt", "cafe\xcc\x81 2.txt", "\xe6\x97\xa5\xe6\x9c\xac.txt",
        "@at.txt", "-dash.txt", " leading.txt",
#ifndef Q_OS_WIN
        "st*r.txt", "\"quoted\"", " spaces ", // Windows does not allow these names.
#endif
    };
    const fs::path source = temp.filePath("names").toStdString();
    fs::create_directories(source);
    for (const auto& name : names) std::ofstream(source / fs::u8path(name)) << "data " << name;
    const auto path = temp.filePath("names.7z");
    const auto created = bs::createArchive(path.toStdString(), {source}, bs::ArchiveFormat::SevenZip);
    QVERIFY2(created, created.error.message.c_str());
    const auto entryNames = [&path] {
        std::set<std::string> result;
        auto archive = bs::ArchiveAccess::open(path.toStdString());
        if (!archive) return result;
        const auto entries = archive.value().entries();
        for (const auto& entry : entries.value()) result.insert(entry.path);
        return result;
    };
    for (const auto& name : names) QVERIFY2(entryNames().contains("names/" + name), name.c_str());

    auto archive = bs::ArchiveAccess::open(path.toStdString());
    QVERIFY(archive);
    const auto extracted = archive.value().extract(temp.filePath("out").toStdString(), {});
    QVERIFY2(extracted, extracted.error.message.c_str());
    for (const auto& name : names) {
        std::ifstream file(fs::path(temp.filePath("out").toStdString()) / "names" / fs::u8path(name));
        QCOMPARE(std::string(std::istreambuf_iterator<char>(file), {}), "data " + name);
    }

    // Editing must reach the same entries.
    auto editable = bs::EditableArchive::open(path, true);
    QVERIFY(editable);
    QVERIFY(editable.value().removeEntry("names/caf\xc3\xa9.txt"));
    QVERIFY(editable.value().renameEntry("names/@at.txt", "names/r\xc3\xa9sum\xc3\xa9.txt"));
    std::ofstream(fs::path(temp.path().toStdString()) / "added") << "added";
    const auto added = editable.value().addPath(temp.filePath("added").toStdString(), "names/\xc3\xbc.txt");
    QVERIFY2(added, added.error.message.c_str());
    const auto saved = editable.value().save();
    QVERIFY2(saved, saved.error.message.c_str());
    const auto after = entryNames();
    QVERIFY(!after.contains("names/caf\xc3\xa9.txt"));
    QVERIFY(!after.contains("names/@at.txt"));
    QVERIFY(after.contains("names/r\xc3\xa9sum\xc3\xa9.txt"));
    QVERIFY(after.contains("names/\xc3\xbc.txt"));
}

void UiTests::opensSevenZipWithLargeListing() {
    if (bs::sevenZipExecutable().isEmpty()) QSKIP("7-Zip console tool not bundled");
    QTemporaryDir temp;
    const auto path = temp.filePath("large.7z").toStdString();
    // Long names make 7-Zip print more than 32 MB without needing many entries.
    constexpr int count = 40'000;
    const std::string folder(1'000, 'n');
    std::unique_ptr<archive, decltype(&archive_write_free)> writer(archive_write_new(), archive_write_free);
    QCOMPARE(archive_write_set_format_7zip(writer.get()), ARCHIVE_OK);
    QCOMPARE(archive_write_open_filename(writer.get(), path.c_str()), ARCHIVE_OK);
    std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(archive_entry_new(), archive_entry_free);
    for (int index = 0; index < count; ++index) {
        archive_entry_clear(entry.get());
        archive_entry_set_pathname(entry.get(), (folder + '/' + std::to_string(index)).c_str());
        archive_entry_set_filetype(entry.get(), AE_IFREG);
        archive_entry_set_perm(entry.get(), 0644);
        archive_entry_set_size(entry.get(), 0);
        if (archive_write_header(writer.get(), entry.get()) != ARCHIVE_OK) QFAIL(archive_error_string(writer.get()));
    }
    QCOMPARE(archive_write_close(writer.get()), ARCHIVE_OK);

    const auto opened = bs::ArchiveAccess::open(path);
    QVERIFY2(opened, opened ? "" : opened.error().message.c_str());
    QCOMPARE(opened.value().stats().value().fileCount, count);
}

void UiTests::sevenZipLinksAndPermissions() {
    if (bs::sevenZipExecutable().isEmpty()) QSKIP("7-Zip console tool not bundled");
    namespace fs = std::filesystem;
    QTemporaryDir temp;
    const fs::path root = temp.path().toStdString();
    QVERIFY(writeText(temp.filePath("input/bin/run.sh"), "#!/bin/sh\n"));
    QVERIFY(writeText(temp.filePath("input/plain.txt"), "plain"));
    fs::permissions(root / "input/bin/run.sh", fs::perms(0755));
    fs::create_symlink("bin/run.sh", root / "input/link");
    fs::create_directory_symlink("bin", root / "input/folder");
    fs::create_symlink("missing", root / "input/dangling");
    for (const std::string password : {"", "test passphrase"}) {
        bs::AddOptions options;
        options.password = password;
        const auto path = root / (password.empty() ? "open.7z" : "locked.7z");
        const auto created = bs::createArchive(path, {root / "input"}, bs::ArchiveFormat::SevenZip, options);
        QVERIFY2(created, created.error.message.c_str());
        auto archive = bs::ArchiveAccess::open(path.string(), password);
        QVERIFY(archive);
        const auto output = root / (path.stem().string() + "-out");
        const auto extracted = archive.value().extract(output.string(), {});
        QVERIFY2(extracted, extracted.error.message.c_str());
        QCOMPARE(fs::read_symlink(output / "input/link"), fs::path("bin/run.sh"));
        QCOMPARE(fs::read_symlink(output / "input/folder"), fs::path("bin"));
        QCOMPARE(fs::read_symlink(output / "input/dangling"), fs::path("missing"));
        QCOMPARE(readText(QString::fromStdString((output / "input/link").string())), QByteArray("#!/bin/sh\n"));
        QVERIFY(fs::is_regular_file(output / "input/folder/run.sh"));
#ifndef Q_OS_WIN // Windows has no execute permission.
        QVERIFY(QFileInfo(QString::fromStdString((output / "input/bin/run.sh").string())).isExecutable());
        QVERIFY(!QFileInfo(QString::fromStdString((output / "input/plain.txt").string())).isExecutable());
#endif
    }
}

void UiTests::failedSevenZipExtractionKeepsExistingFile() {
    if (bs::sevenZipExecutable().isEmpty()) QSKIP("7-Zip console tool not bundled");
    QTemporaryDir temp;
    QByteArray payload(400000, Qt::Uninitialized);
    unsigned state = 7;
    for (auto& byte : payload) byte = static_cast<char>((state = state * 1103515245u + 12345u) >> 16);
    QVERIFY(writeText(temp.filePath("doc.bin"), payload));
    const auto path = temp.filePath("a.7z");
    QVERIFY(bs::createArchive(path.toStdString(), {temp.filePath("doc.bin").toStdString()}, bs::ArchiveFormat::SevenZip));
    auto bytes = readText(path);
    bytes[bytes.size() / 2] = static_cast<char>(bytes[bytes.size() / 2] ^ 0x55);
    QVERIFY(writeText(path, bytes));
    QVERIFY(writeText(temp.filePath("out/doc.bin"), "my original"));
    auto archive = bs::ArchiveAccess::open(path.toStdString());
    QVERIFY(archive);
    QVERIFY(!archive.value().extract(temp.filePath("out").toStdString(), {}));
    QCOMPARE(readText(temp.filePath("out/doc.bin")), QByteArray("my original"));
    QCOMPARE(QDir(temp.filePath("out")).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
             QStringList{"doc.bin"});
}

void UiTests::renamedLayoutKeepsLinks_data() {
    QTest::addColumn<int>("format");
    QTest::addColumn<QString>("name");
    QTest::newRow("zip") << int(bs::ArchiveFormat::Zip) << "a.zip";
    QTest::newRow("tar") << int(bs::ArchiveFormat::Tar) << "a.tar";
    QTest::newRow("7z") << int(bs::ArchiveFormat::SevenZip) << "a.7z";
}

void UiTests::renamedLayoutKeepsLinks() {
    QFETCH(int, format);
    QFETCH(QString, name);
    namespace fs = std::filesystem;
    QTemporaryDir temp;
    const fs::path root = temp.path().toStdString();
    QVERIFY(writeText(temp.filePath("input/my folder/my file.txt"), "data"));
    fs::create_symlink("my folder/my file.txt", root / "input/top link");
    fs::create_symlink("../top link", root / "input/my folder/up link");
    fs::create_symlink("not here", root / "input/dangling link");
    bs::ArchiveLayout layout;
    layout.rename = bs::ArchiveRename::SpacesToUnderscores;
    layout.omitRoot = true;
    layout.dateFromNewestFile = true;
    const auto created = bs::createArchive(root / name.toStdString(), {root / "input"}, bs::ArchiveFormat(format), {}, {}, layout);
    QVERIFY2(created, created.error.message.c_str());
    auto archive = bs::ArchiveAccess::open((root / name.toStdString()).string());
    QVERIFY(archive);
    const auto extracted = archive.value().extract((root / "out").string(), {});
    QVERIFY2(extracted && extracted.warning.empty(), extracted.error.message.c_str());
    QCOMPARE(fs::read_symlink(root / "out/top_link"), fs::path("my_folder/my_file.txt"));
    QCOMPARE(fs::read_symlink(root / "out/dangling_link"), fs::path("not_here"));
    QCOMPARE(readText(temp.filePath("out/my_folder/up_link")), QByteArray("data"));
}

void UiTests::extractionRenamesLinkTargets() {
    namespace fs = std::filesystem;
    QTemporaryDir temp;
    const fs::path root = temp.path().toStdString();
    QVERIFY(writeText(temp.filePath("input/my folder/my file.txt"), "data"));
    fs::create_symlink("my folder/my file.txt", root / "input/my link");
    QVERIFY(bs::createArchive(root / "a.zip", {root / "input"}, bs::ArchiveFormat::Zip));
    auto archive = bs::ArchiveAccess::open((root / "a.zip").string());
    QVERIFY(archive);
    bs::ExtractOptions options;
    options.renameEntry = bs::archivePathMapping(archive.value().entries().value(), 0, bs::ArchiveRename::SpacesToUnderscores);
    const auto renamed = archive.value().extract((root / "out").string(), options);
    QVERIFY2(renamed, renamed.error.message.c_str());
    QCOMPARE(fs::read_symlink(root / "out/input/my_link"), fs::path("my_folder/my_file.txt"));

    // Replacing a folder extracts into a staging folder first. Links must fit the final location.
    options.replaceFolders = {"input"};
    const auto replaced = archive.value().extract((root / "out").string(), options);
    QVERIFY2(replaced && replaced.warning.empty(), replaced.error.message.c_str());
    QCOMPARE(fs::read_symlink(root / "out/input/my_link"), fs::path("my_folder/my_file.txt"));
    QCOMPARE(readText(temp.filePath("out/input/my_link")), QByteArray("data"));
}

void UiTests::savesFilteredLayout() {
    if (QStandardPaths::findExecutable("git").isEmpty()) QSKIP("Git is unavailable");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir source(temp.filePath("Source Folder"));
    QVERIFY(source.mkpath("Nested Folder/empty"));
    const QList<QPair<QString, QByteArray>> inputs{
        {".gitignore", "*.log\n!keep.log\nignored/\n"},
        {"ignored/leak.txt", "ignored directory"},
        {"Nested Folder/.gitignore", "/local.txt\n"},
        {"Nested Folder/local.txt", "nested ignore"},
        {"Nested Folder/drop.log", "ignored"},
        {"Nested Folder/keep.log", "negated ignore"},
        {"Nested Folder/Hello world.txt", "keep me"},
        {"Nested Folder/photo.png", "excluded by keep-only rule"},
    };
    QVERIFY(source.mkdir("ignored"));
    for (const auto& [name, data] : inputs) {
        QFile file(source.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(data), data.size());
    }

    namespace fs = std::filesystem;
    const auto modified = fs::file_time_type::clock::now() - std::chrono::hours(48);
    fs::last_write_time(source.filePath("Nested Folder/Hello world.txt").toStdString(), modified);
    fs::last_write_time(source.filePath("Nested Folder/keep.log").toStdString(), modified - std::chrono::hours(1));

    bs::ArchiveLayout layout;
    layout.rename = bs::ArchiveRename::SpacesToUnderscores;
    layout.dateFromNewestFile = true;
    layout.omitRoot = true;
    layout.respectGitIgnore = true;
    layout.pruneEmptyFolders = true;
    layout.keepEntry = [](const bs::ArchiveEntry& entry) {
        return entry.path.ends_with(".txt") || entry.path.ends_with(".log");
    };
    const auto output = source.filePath("result.zip").toStdString();
    const auto created = bs::createArchive(output, {source.path().toStdString()}, bs::ArchiveFormat::Zip, {}, {}, layout);
    QVERIFY2(created, created.error.message.c_str());
    const auto actual = fs::last_write_time(output);
    QVERIFY(actual <= modified && actual > modified - std::chrono::seconds(1));
    auto opened = bs::ArchiveAccess::open(output);
    QVERIFY(opened);
    auto entries = opened.value().entries();
    QVERIFY(entries);
    QStringList files;
    QStringList folders;
    for (const auto& entry : entries.value()) {
        (entry.isDirectory ? folders : files).append(QString::fromStdString(entry.path));
    }
    files.sort();
    QCOMPARE(files, (QStringList{"Nested_Folder/Hello_world.txt", "Nested_Folder/keep.log"}));
    QCOMPARE(folders, QStringList{"Nested_Folder"});
    QVERIFY(opened.value().extract(temp.filePath("extracted").toStdString(), {}));
    QFile extracted(temp.filePath("extracted/Nested_Folder/Hello_world.txt"));
    QVERIFY(extracted.open(QIODevice::ReadOnly));
    QCOMPARE(extracted.readAll(), QByteArray("keep me"));
    QVERIFY(source.exists("Nested Folder/Hello world.txt"));
    QVERIFY(source.exists("Nested Folder/drop.log"));

    opened = bs::Error(1, "closed"); // Windows does not remove a file that is still open.
    QVERIFY(QFile::remove(QString::fromStdString(output)));
    bs::AddOptions splitOptions;
    splitOptions.splitBytes = 128;
    const auto splitPath = temp.filePath("split.zip");
    const auto split = bs::createArchive(splitPath.toStdString(), {source.path().toStdString()},
                                        bs::ArchiveFormat::Zip, splitOptions, {}, layout);
    QVERIFY2(split, split.error.message.c_str());
    QVERIFY(QFile::exists(splitPath + ".002"));
    for (const auto& volume : QDir(temp.path()).entryList({"split.zip.*"}, QDir::Files)) {
        const auto stamp = fs::last_write_time(temp.filePath(volume).toStdString());
        QVERIFY(stamp <= modified && stamp > modified - std::chrono::seconds(1));
    }

}

void UiTests::appliesLegacyZipEncoding() {
    QTemporaryDir temp;
    const auto path = temp.filePath("legacy.zip").toStdString();
    auto* zip = zip_open(path.c_str(), ZIP_CREATE, nullptr);
    QVERIFY(zip);
    auto* payload = zip_source_buffer(zip, "test", 4, 0);
    QVERIFY(payload);
    QVERIFY(zip_file_add(zip, "caf\xe9.txt", payload, ZIP_FL_ENC_CP437) >= 0);
    QCOMPARE(zip_close(zip), 0);

    auto archive = bs::ArchiveAccess::open(path);
    QVERIFY(archive);
    const auto entries = archive.value().entries();
    QVERIFY(entries);
    bs::ExtractOptions options;
    options.renameEntry = bs::archivePathMapping(entries.value(), 2, bs::ArchiveRename::Keep);
    const auto output = temp.filePath("out");
    const auto result = archive.value().extract(output.toStdString(), options);
    QVERIFY2(result, result.error.message.c_str());
    QVERIFY(QFileInfo::exists(output + QString::fromUtf8("/caf\xc3\xa9.txt")));
}

void UiTests::stagesExtractFolderReplacement() {
    QTemporaryDir temp;
    QDir directory(temp.path());
    QVERIFY(directory.mkpath("input/folder"));
    QVERIFY(directory.mkpath("out/folder"));
    for (const auto& name : {"input/folder/new.txt", "out/folder/old.txt"}) {
        QFile file(directory.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("test"), 4);
    }
    const auto path = temp.filePath("archive.zip").toStdString();
    const auto created = bs::createArchive(path, {directory.filePath("input/folder").toStdString()},
                                           bs::ArchiveFormat::Zip);
    QVERIFY2(created, created.error.message.c_str());
    auto archive = bs::ArchiveAccess::open(path);
    QVERIFY(archive);

    bs::ExtractOptions options;
    options.replaceFolders = {"folder"};
    const auto destination = directory.filePath("out").toStdString();
    options.shouldCancel = [] { return true; };
    QVERIFY(!archive.value().extract(destination, options));
    QVERIFY(directory.exists("out/folder/old.txt"));
    options.shouldCancel = {};
    const auto extracted = archive.value().extract(destination, options);
    QVERIFY2(extracted, extracted.error.message.c_str());
    QVERIFY(directory.exists("out/folder/new.txt"));
    QVERIFY(!directory.exists("out/folder/old.txt"));
}

void UiTests::validatesExtraSaveParameters() {
    if (bs::sevenZipExecutable().isEmpty()) QSKIP("7-Zip helper is unavailable");
    QTemporaryDir temp;
    const auto input = temp.filePath("input.txt");
    QFile source(input);
    QVERIFY(source.open(QIODevice::WriteOnly));
    QCOMPARE(source.write("bitmap"), 6);
    source.close();
    const auto path = temp.filePath("archive.7z").toStdString();
    bs::AddOptions options;
    options.extraParameters = "-sdel";
    QVERIFY(!bs::createArchive(path, {input.toStdString()}, bs::ArchiveFormat::SevenZip, options));
    QVERIFY(QFileInfo::exists(input));
    options.extraParameters = "-m0=LZMA2 -mmt=2";
    const auto created = bs::createArchive(path, {input.toStdString()}, bs::ArchiveFormat::SevenZip, options);
    QVERIFY2(created, created.error.message.c_str());
    QVERIFY(bs::ArchiveAccess::open(path));
}

void UiTests::refusesRenamedPathCollision() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto first = temp.filePath("one two.txt");
    const auto second = temp.filePath("one_two.txt");
    for (const auto& path : {first, second}) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("fixture") > 0);
    }

    bs::ArchiveLayout layout;
    layout.rename = bs::ArchiveRename::SpacesToUnderscores;
    const auto destination = temp.filePath("collision.tar");
    const auto result = bs::createArchive(destination.toStdString(),
        {first.toStdString(), second.toStdString()}, bs::ArchiveFormat::Tar, {}, {}, layout);
    QVERIFY(!result);
    QVERIFY(QString::fromStdString(result.error.message).contains("one_two.txt"));
    QVERIFY(!QFile::exists(destination));
    QVERIFY(QFile::exists(first));
    QVERIFY(QFile::exists(second));
}

void UiTests::matchesExtendedFilterRules() {
    bs::ArchiveEntry file;
    file.path = "folder/sample.PNG";
    file.size = 1024 * 1024;
    file.modified = QDateTime::currentDateTime().addDays(-6).toSecsSinceEpoch();
    const auto pictures = bs::archiveFilters().constLast();
    QVERIFY(pictures.keepOnly);
    QVERIFY(bs::filterMatches(pictures.expression, file));
    const auto size = [](const QString& value) {
        return QVariantMap{{"field", 3}, {"op", 9}, {"value", value}};
    };
    QVERIFY(bs::filterMatches(size("1 MiB"), file));
    QVERIFY(!bs::filterMatches(size("1 MB"), file));
    const auto modified = [](const QString& value) {
        return QVariantMap{{"field", 4}, {"op", 11}, {"value", value}};
    };
    QVERIFY(bs::filterMatches(modified("1 week"), file));
    QVERIFY(!bs::filterMatches(modified("2 days"), file));

    // A rule for a folder also covers everything below it.
    const QVariantMap build{{"field", 0}, {"op", 0}, {"value", "build"}};
    file.path = "app/build/deep/object.o";
    QVERIFY(bs::filterMatchesPath(build, file));
    file.path = "app/source/deep/main.cpp";
    QVERIFY(!bs::filterMatchesPath(build, file));
    file.isDirectory = true;
    QVERIFY(!bs::filterMatchesPath(build, file));

    const auto expression = [](const QString& id) {
        const auto filters = bs::archiveFilters();
        const auto found = std::ranges::find(filters, id, &bs::SavedFilter::id);
        return found == filters.end() ? QVariantMap{} : found->expression;
    };
    for (const auto* name : {"Thumbs.db", "desktop.ini", "~$Report.docx", "data/$RECYCLE.BIN/x"}) {
        bs::ArchiveEntry item;
        item.path = name;
        QVERIFY2(bs::filterMatchesPath(expression(QStringLiteral("builtin-windows")), item), name);
    }
    for (const auto* name : {".directory", ".nfs0001", ".fuse_hidden0001", "lost+found/old", ".Trash-1000/old"}) {
        bs::ArchiveEntry item;
        item.path = name;
        QVERIFY2(bs::filterMatchesPath(expression(QStringLiteral("builtin-linux")), item), name);
    }
    for (const auto* name : {".Spotlight-V100/index", ".DS_Store", "__MACOSX/junk"}) {
        bs::ArchiveEntry item;
        item.path = name;
        QVERIFY2(bs::filterMatchesPath(expression(QStringLiteral("builtin-mac")), item), name);
    }
    bs::ArchiveEntry normal;
    normal.path = "folder/notes.txt";
    QVERIFY(!bs::filterMatchesPath(expression(QStringLiteral("builtin-windows")), normal));
    QVERIFY(!bs::filterMatchesPath(expression(QStringLiteral("builtin-linux")), normal));
    QVERIFY(!bs::filterMatchesPath(expression(QStringLiteral("builtin-mac")), normal));
}

void UiTests::movesArchiveToFavoriteFolder() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QDir directory(temp.path());
    QVERIFY(directory.mkdir("Move destination"));
    QVERIFY(directory.mkdir("Extract destination"));
    const auto moveFolder = temp.filePath("Move destination");
    const auto extractFolder = temp.filePath("Extract destination");

    const auto input = temp.filePath("file.txt");
    QFile file(input);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write("payload") > 0);
    file.close();
    const auto archive = temp.filePath("fixture.zip");
    const auto created = bs::createArchive(archive.toStdString(), {input.toStdString()}, bs::ArchiveFormat::Zip);
    QVERIFY(created);

    QSettings settings;
    settings.setValue("favoriteFolders", QStringList{moveFolder, extractFolder});
    settings.setValue("favoriteFolderVisibility", QVariantMap{{moveFolder, 2}, {extractFolder, 4}});
    settings.setValue("preferences/prefs-places/offer-the-trash-in-the-move-menu", false);

    bs::MainWindow window;
    window.show();
    const auto menus = window.findChildren<QMenu*>();
    const auto move = std::ranges::find_if(menus, [](const QMenu* menu) { return menu->title() == "Move Archive"; });
    QVERIFY(move != menus.end());
    QVERIFY(QMetaObject::invokeMethod(*move, "aboutToShow"));
    const auto actions = (*move)->actions();
    const auto favorites = std::ranges::find_if(actions, [](const QAction* action) {
        return action->text() == "Favorite Folders";
    });
    QVERIFY(favorites != actions.end());
    QVERIFY((*favorites)->menu());
    const auto places = (*favorites)->menu()->actions();
    QCOMPARE(places.size(), 1);
    QCOMPARE(places.constFirst()->text(), "Move destination");
    const auto trash = std::ranges::find_if(actions, [](const QAction* action) {
        return action->text() == "Trash…";
    });
    QVERIFY(trash != actions.end());
    QVERIFY(!(*trash)->isVisible());

    window.openArchive(archive);
    QTRY_VERIFY(window.windowTitle().startsWith("fixture.zip"));
    places.constFirst()->trigger();
    const auto destination = QDir(moveFolder).filePath("fixture.zip");
    QTRY_VERIFY(QFileInfo::exists(destination));
    QVERIFY(!QFileInfo::exists(archive));
    const auto opened = bs::ArchiveAccess::open(destination.toStdString());
    QVERIFY(opened);
    QTRY_COMPARE(QSettings().value("recentArchives").toStringList().value(0), destination);

    settings.setValue("favoriteFolders", QStringList{});
    settings.remove("favoriteFolderVisibility");
    settings.remove("preferences/prefs-places/offer-the-trash-in-the-move-menu");
}

void UiTests::routesEmptyWorkspaceActions() {
    bs::ArchiveScreen screen;
    screen.show();
    QSignalSpy actions(&screen, &bs::ArchiveScreen::archiveAction);
    QTRY_VERIFY(browserValue(&screen, "document.querySelector('#stage h3')?.textContent === 'Open or create an archive'").toBool());
    QVERIFY(browserValue(&screen, "!document.querySelector('#rail, #bitsquash-spec')").toBool());
    QVERIFY(browserValue(&screen, R"JS(document.querySelector('.start [data-act="command:new"]').click(); true)JS").toBool());
    QTRY_COMPARE(actions.size(), 1);
    QCOMPARE(actions.takeFirst().at(0).toString(), QStringLiteral("new"));
}

QWebEngineView* openSettings(QWidget& parent, const QString& page) {
    bs::showPreferences(&parent, page);
    auto* view = parent.findChild<QWebEngineView*>();
    QElapsedTimer timer;
    timer.start();
    while (view && timer.elapsed() < 8000 &&
           !browserValue(view, "Boolean(document.querySelector('[data-preference-key]'))").toBool()) QTest::qWait(50);
    return view;
}

void UiTests::colorsFollowTheSystem() {
#ifdef Q_OS_MACOS
    QSKIP("macOS colors its own menus and windows");
#endif
#if QT_VERSION < QT_VERSION_CHECK(6, 5, 0)
    QSKIP("Qt 6.4 has no color-scheme query");
#else
    const auto palette = QApplication::palette();
    bs::followColorScheme(*qApp);
    // The offscreen platform plugin cannot switch QStyleHints::colorScheme.
    qApp->styleHints()->setColorScheme(Qt::ColorScheme::Light);
    if (qApp->styleHints()->colorScheme() == Qt::ColorScheme::Unknown) {
        disconnect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, qApp, nullptr);
        qApp->setStyleSheet({});
        qApp->setPalette(palette);
        QSKIP("The offscreen platform plugin cannot change the color scheme");
    }
    bs::ArchiveScreen screen;
    screen.show();
    QTRY_VERIFY(browserValue(&screen, "Boolean(document.querySelector('.start'))").toBool());
    const QString background = "getComputedStyle(document.querySelector('#stage')).backgroundColor";
    // An open window changes with the system, and its native and web parts stay the same color.
    for (const auto scheme : {Qt::ColorScheme::Light, Qt::ColorScheme::Dark, Qt::ColorScheme::Light}) {
        qApp->styleHints()->setColorScheme(scheme);
        QTRY_COMPARE(qApp->styleHints()->colorScheme(), scheme);
        const auto window = QApplication::palette().color(QPalette::Window);
        QCOMPARE(window, QColor(scheme == Qt::ColorScheme::Dark ? "#262629" : "#ffffff"));
        QTRY_COMPARE(browserValue(&screen, background).toString(),
                     QStringLiteral("rgb(%1, %2, %3)").arg(window.red()).arg(window.green()).arg(window.blue()));
        QVERIFY(qApp->styleSheet().contains("QMenu { background: " + window.name()));
    }
    qApp->styleHints()->unsetColorScheme();
    disconnect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, qApp, nullptr);
    qApp->setStyleSheet({});
    qApp->setPalette(palette);
#endif
}

void UiTests::recentArchivesCanBeRemoved() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("a.txt"), "a"));
    const auto path = temp.filePath("kept.zip");
    QVERIFY(bs::createArchive(path.toStdString(), {temp.filePath("a.txt").toStdString()}, bs::ArchiveFormat::Zip));
    QSettings().setValue("recentArchives", QStringList{"/tmp/one.zip", "/tmp/two.zip"});
    bs::MainWindow window;
    window.show();
    auto* screen = window.findChild<bs::ArchiveScreen*>();
    QVERIFY(screen);
    QTRY_VERIFY(browserValue(screen, "document.querySelectorAll('[data-recent]').length === 2").toBool());
    emit screen->archiveAction("recent-remove", "/tmp/one.zip");
    QCOMPARE(QSettings().value("recentArchives").toStringList(), QStringList{"/tmp/two.zip"});
    QTRY_COMPARE(browserValue(screen, "[...document.querySelectorAll('[data-recent]')].map(b => b.textContent.trim()).join()").toString(), "two.zip");

    // An open archive that was removed stays off the list, even when it is edited.
    window.openArchive(path);
    QTRY_VERIFY(window.windowTitle().startsWith("kept.zip"));
    QCOMPARE(QSettings().value("recentArchives").toStringList().value(0), path);
    emit screen->archiveAction("recent-remove", path);
    QTimer::singleShot(0, qApp, [] {
        if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            dialog->setTextValue("Folder");
            dialog->accept();
        }
    });
    findMenuAction(window, "New Folder…")->trigger();
    QTRY_VERIFY(window.findChild<QTabBar*>()->tabText(0).endsWith(QStringLiteral("•")));
    QCOMPARE(QSettings().value("recentArchives").toStringList(), QStringList{"/tmp/two.zip"});

    findMenuAction(window, "Clear Recent Archives")->trigger();
    QTRY_VERIFY(QSettings().value("recentArchives").toStringList().isEmpty());
    QTRY_VERIFY(browserValue(screen, "!document.querySelector('[data-recent]')").toBool());
}

void UiTests::newArchiveNeedsAName() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("Summer Photos/a.txt"), "a"));
    QVERIFY(writeText(temp.filePath("Winter/b.txt"), "b"));
    QVERIFY(writeText(temp.filePath("one.txt"), "1"));
    QVERIFY(writeText(temp.filePath("two.txt"), "2"));
    const auto suggested = [&](const QStringList& names, const QString& preset) {
        QStringList inputs;
        for (const auto& name : names) inputs << temp.filePath(name);
        QTimer::singleShot(0, qApp, [] {
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) dialog->accept();
        });
        const auto request = bs::chooseSave(nullptr, inputs, true, false, preset);
        return request ? QFileInfo(request->path).fileName() : QString();
    };
    for (const auto* preset : {"builtin-0", "builtin-2"}) {
        QCOMPARE(suggested({"Summer Photos"}, preset), "Summer Photos.zip");
        QCOMPARE(suggested({"Summer Photos", "Winter"}, preset), "Archive.zip");
        QCOMPARE(suggested({"one.txt", "two.txt"}, preset), "Archive.zip");
        QCOMPARE(suggested({"Summer Photos", "one.txt"}, preset), "Archive.zip");
    }

    // Name patterns never leave a gap where the user belongs, or an empty name.
    QSettings settings;
    const QString key = "preferences/prefs-save-presets/builtin-0/file-name";
    // Package builds in a container have no user name.
    if (qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME")).isEmpty()) qputenv("USER", "builder");
    const auto user = qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME"));
    settings.setValue(key, "[name] by [user]");
    QCOMPARE(suggested({"Summer Photos"}, "builtin-0"), "Summer Photos by " + user + ".zip");
    settings.setValue(key, "  ");
    QCOMPARE(suggested({"Summer Photos"}, "builtin-0"), "Summer Photos.zip");
    settings.remove(key);

    // Clearing the name must not create a file that is called only ".zip".
    for (const auto& name : {".zip", " .zip"}) {
        QString problem;
        bool stayedOpen = false;
        QTimer::singleShot(0, qApp, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            for (auto* field : dialog->findChildren<QLineEdit*>()) {
                if (field->text().endsWith("Summer Photos.zip")) field->setText(temp.filePath(name));
            }
            QTimer::singleShot(0, dialog, [&] {
                if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                    problem = box->text();
                    box->accept();
                }
            });
            findButton(dialog, "Create")->click();
            stayedOpen = dialog->isVisible();
            dialog->reject();
        });
        QVERIFY(!bs::chooseSave(nullptr, {temp.filePath("Summer Photos")}, true, false, "builtin-0"));
        QCOMPARE(problem, "Type a name before .zip.");
        QVERIFY(stayedOpen);
    }
}

void UiTests::folderNamesTheArchive() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("Summer Photos/a.txt"), "a"));
    const auto folder = temp.filePath("Summer Photos");
    QCOMPARE(bs::suggestedArchiveName(folder + '/'), "Summer Photos");

    // Finder sends folders as an address that ends with a slash.
    QUrlQuery query;
    query.addQueryItem("file", QString::fromLatin1(QUrl::fromLocalFile(folder + '/').toEncoded()));
    QUrl address("bitsquash://compress");
    address.setQuery(query);
    const auto link = bs::parseAppLink(address);
    QCOMPARE(link.files, QStringList{folder});

    for (const auto& input : {folder, folder + '/'}) {
        QTimer::singleShot(0, qApp, [] {
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) dialog->accept();
        });
        const auto request = bs::chooseSave(nullptr, {input}, true, false, {});
        QVERIFY(request);
        QCOMPARE(request->path, temp.filePath("Summer Photos.zip"));
        QCOMPARE(request->inputs, QStringList{folder});
    }

    bs::OperationsQueue queue(nullptr, [](const QString&, const QString&) {});
    queue.add(bs::BatchOperation::Compress, {folder + '/'}, temp.path());
    QTRY_VERIFY(!queue.hasWork());
    QVERIFY(QFileInfo::exists(temp.filePath("Summer Photos.zip")));
}

void UiTests::menusShowTheirState() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("a.txt"), "a"));
    const auto path = temp.filePath("state.zip");
    QVERIFY(bs::createArchive(path.toStdString(), {temp.filePath("a.txt").toStdString()}, bs::ArchiveFormat::Zip));
    bs::MainWindow window;
    window.show();
    const auto item = [&window](const char* title) { return findMenuAction(window, QString::fromUtf8(title)); };
    for (const auto* title : {"Extract…", "Test Archive…", "Save", "Delete…", "Close Archive", "Undo"}) QVERIFY2(!item(title)->isEnabled(), title);
    QVERIFY(item("New Archive…")->isEnabled() && item("Add Files…")->isEnabled());
    window.openArchive(path);
    QTRY_VERIFY(item("Extract…")->isEnabled());
    QVERIFY(item("Save")->isEnabled() && !item("Undo")->isEnabled());

    QVERIFY(item("Outline")->isChecked());
    item("Icons")->trigger();
    QTRY_VERIFY(item("Icons")->isChecked() && !item("Outline")->isChecked());
    QVERIFY(item("Info and Preview")->isChecked());
    item("Info and Preview")->trigger();
    QVERIFY(!item("Info and Preview")->isChecked());
    QCOMPARE(QSettings().value("inspector").toBool(), false);
    QSettings().remove("inspector");
    // Declining the question leaves the item off.
    QTimer::singleShot(0, qApp, [] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) box->button(QMessageBox::No)->click();
    });
    item("Save Changes Automatically")->trigger();
    QVERIFY(!item("Save Changes Automatically")->isChecked());
    // The main window and work queue items follow their windows in every menu.
    QVERIFY(item("Show Main Window")->isCheckable() && item("Show Main Window")->isChecked());
    item("Show Main Window")->trigger();
    QVERIFY(!window.isVisible() && !item("Show Main Window")->isChecked());
    item("Show Main Window")->trigger();
    QVERIFY(window.isVisible() && item("Show Main Window")->isChecked());
    QVERIFY(item("Show Work Queue")->isCheckable() && !item("Show Work Queue")->isChecked());
    item("Show Work Queue")->trigger();
    QDialog* queue = nullptr;
    for (auto* dialog : window.findChildren<QDialog*>()) {
        if (dialog->windowTitle() == "Work Queue") queue = dialog;
    }
    QVERIFY(queue && queue->isVisible() && item("Show Work Queue")->isChecked());
    item("Show Work Queue")->trigger();
    QVERIFY(!queue->isVisible() && !item("Show Work Queue")->isChecked());
    QSet<QKeySequence> used;
    for (auto* menu : window.menuBar()->findChildren<QMenu*>()) {
        for (auto* action : menu->actions()) {
            if (action->shortcut().isEmpty()) continue;
            QVERIFY2(!used.contains(action->shortcut()), qPrintable(action->text()));
            used.insert(action->shortcut());
        }
    }
}

void UiTests::newArchiveTakesFilesInOneWindow() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("notes.txt"), "a"));
    QVERIFY(writeText(temp.filePath("other.txt"), "b"));
    QStringList problems;
    const auto check = [&problems](bool passed, const char* text) { if (!passed) problems << text; };
    QTimer::singleShot(0, qApp, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto* create = findButton(dialog, "Create");
        auto* list = dialog->findChild<QListWidget*>();
        QLineEdit* path = nullptr;
        QLineEdit* password = nullptr;
        for (auto* field : dialog->findChildren<QLineEdit*>()) {
            if (field->text().endsWith(".zip")) path = field;
            if (!password && field->echoMode() == QLineEdit::Password) password = field;
        }
        auto* split = dialog->findChild<QSpinBox*>();
        auto* more = dialog->findChild<QAbstractButton*>("moreOptions");
        if (!create || !list || !path || !password || !split || !more) { problems << "controls"; dialog->reject(); return; }
        check(!create->isEnabled(), "nothing to create yet");
        check(password->isHidden(), "password hidden");
        check(!split->isVisible(), "options hidden");
        more->click();
        check(split->isVisible(), "options shown");
        for (auto* box : dialog->findChildren<QCheckBox*>()) if (box->text().startsWith("Encrypt")) { box->click(); check(!password->isHidden(), "password shown"); box->click(); }
        list->addItem(temp.filePath("notes.txt"));
        check(create->isEnabled(), "can create");
        check(path->text() == temp.filePath("notes.zip"), "name follows the file");
        path->selectAll();
        QTest::keyClicks(path, temp.filePath("Chosen.zip"));
        list->addItem(temp.filePath("other.txt"));
        check(path->text() == temp.filePath("Chosen.zip"), "typed name stays");
        for (auto* box : dialog->findChildren<QComboBox*>()) if (box->findText("Encrypted 7z") > 0) box->setCurrentIndex(0), box->setCurrentText("Zip for anyone");
        check(path->text() == temp.filePath("Chosen.zip"), "typed name survives a preset");
        dialog->accept();
    });
    const auto request = bs::chooseSave(nullptr, {}, true, false, {});
    QSettings().remove("more-options");
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join("; ")));
    QVERIFY(request);
    QCOMPARE(request->inputs, (QStringList{temp.filePath("notes.txt"), temp.filePath("other.txt")}));
    QCOMPARE(request->path, temp.filePath("Chosen.zip"));
}

void UiTests::settingsPageShowsStoredValues() {
    QSettings settings;
    settings.beginGroup("preferences");
#ifdef Q_OS_WIN
    // Windows shows the File Explorer options in place of Quick Look.
    settings.setValue("prefs-explorer/right-click-menu", 1);
    QWidget parent;
    auto* view = openSettings(parent, "prefs-finder");
    QVERIFY(view);
    const QString field = "document.querySelector('[data-preference-key=\"prefs-explorer/right-click-menu\"]')";
    QTRY_COMPARE(browserValue(view, field + ".selectedOptions[0].text").toString(), "Basic Menus");
    browserValue(view, "(() => { const f = " + field + "; f.selectedIndex = 0; f.dispatchEvent(new Event('change', {bubbles: true})); return 1; })()");
    QTRY_COMPARE(QSettings().value("preferences/prefs-explorer/right-click-menu").toInt(), 0);
    settings.remove("prefs-explorer");
#elif defined(Q_OS_LINUX)
    // GNOME has no Quick Look settings; it shows the GNOME Files menu level instead.
    settings.setValue("prefs-finder/right-click-menu", 1);
    QWidget parent;
    auto* view = openSettings(parent, "prefs-finder");
    QVERIFY(view);
    const QString field = "document.querySelector('[data-preference-key=\"prefs-finder/right-click-menu\"]')";
    QTRY_COMPARE(browserValue(view, field + ".selectedOptions[0].text").toString(), "Basic Menus");
    browserValue(view, "(() => { const f = " + field + "; f.selectedIndex = 0; f.dispatchEvent(new Event('change', {bubbles: true})); return 1; })()");
    QTRY_COMPARE(QSettings().value("preferences/prefs-finder/right-click-menu").toInt(), 0);
    settings.remove("prefs-finder");
#else
    settings.setValue("prefs-quick-look/kind", true);
    settings.setValue("prefs-quick-look/size", false);
    settings.setValue("prefs-quick-look/size-in-mb", 42);
    QWidget parent;
    auto* view = openSettings(parent, "prefs-finder");
    QVERIFY(view);
    const auto field = [](const QString& key) {
        return QStringLiteral("document.querySelector('[data-preference-key=\"prefs-quick-look/%1\"]')").arg(key);
    };
    QTRY_COMPARE(browserValue(view, field("kind") + ".checked"), QVariant(true));
    QTRY_COMPARE(browserValue(view, field("size") + ".checked"), QVariant(false));
    browserValue(view, "location.hash = 'prefs-advanced'; true");
    QTRY_COMPARE(browserValue(view, field("size-in-mb") + "?.value").toString(), "42");
    // Changing the control must write the key that the Quick Look extension reads.
    browserValue(view, "(() => { const f = " + field("size-in-mb") + "; f.value = 77; f.dispatchEvent(new Event('input')); return 1; })()");
    QTRY_COMPARE(QSettings().value("preferences/prefs-quick-look/size-in-mb").toInt(), 77);
    settings.remove("prefs-quick-look");
#endif
}

// Each control in Settings must be listed here together with the code that reads it.
// Hide a control in installBitSquashPreferences() until it does something.
void UiTests::everySettingHasAnEffect() {
    QMap<QString, QStringList> handled{
        {"prefs-general", {"open-an-empty-archive-window", "quit-when-the-last-window-closes",
            "show-icon-in-the-menu-bar", "always-use-direct-mode", "extract-at-once-when-opened-from-finder",
            "system-clutter-files-when-adding", "file-edited-in-another-app", "if-a-file-exists", "if-a-folder-exists",
            "check-automatically", "include-early-versions"}},
        {"prefs-save-presets", {"use-as-default", "name", "save-to", "format", "encryption", "remove-system-clutter-files", "file-name",
            "compression", "split-into-parts-of", "unit", "extra-parameters", "archive-comment", "completion-action",
            "completion-argument", "filter", "rename-items", "move-originals-to", "date-the-archive-like-its-newest-file",
            "close-the-window-when-done", "make-one-archive-per-item-in-the-queue", "leave-out-the-root-folder-if-there-is-only-one"}},
        {"prefs-extract-presets", {"use-as-default", "name", "extract-to", "make-an-extra-folder", "leave-out", "rename-items",
            "windows-zip-text", "skip-empty-folders", "extract-flat", "files", "folders", "move-archive-to", "completion-action",
            "completion-argument", "show-files-in-finder", "open-files", "close-the-archive-window"}},
        {"prefs-filtering", {}},
        {"prefs-archive-types", {"never-treat-these-as-archives"}},
        {"prefs-files", {"font", "wrap-long-lines", "open-packages-like-folders"}},
        {"prefs-passwords", {"after", "minutes", "when-another-app-is-in-front", "use", "save-every-password-i-type", "style", "words-in-each"}},
        {"prefs-places", {"offer-the-trash-in-the-move-menu"}},
        {"prefs-finder", {"right-click-menu", "date-modified", "size", "packed-size", "ratio", "kind", "attributes", "show-hidden-files"}},
        {"prefs-advanced", {"jobs-at-once", "threads-per-job", "run-at-low-priority", "log-detail", "delete-old-logs", "temporary-folder",
            "old-zip-text", "update-feed", "open-packages-like-folders", "skip-tar-files-over", "size-in-mb", "show-notifications", "open-the-queue-when-a-job-starts",
            "say-today-and-yesterday", "show-sizes-in-kib-mib-and-gib", "drop-numbers-at-the-end-of-names", "drop-the-extension",
            "start-the-save-dialog-with-the-default-preset", "do-not-quarantine-extracted-apps"}},
    };
    QMap<QString, QStringList> buttons{
        {"prefs-save-presets", {"+", "−"}}, {"prefs-extract-presets", {"+", "−"}}, {"prefs-filtering", {"+", "−", "Edit…"}},
        {"prefs-archive-types", {"Choose Default Archive Types…"}}, {"prefs-files", {"Edit Double-click Rules…"}},
        {"prefs-passwords", {"Change master password…"}},
        {"prefs-places", {"Edit Favorite Folders…", "Restore defaults"}}, {"prefs-advanced", {"Choose…", "Show Support Folder", "Show Settings File", "Install…", "Remove…"}},
    };
#ifdef Q_OS_WIN
    handled["prefs-finder"] = {"right-click-menu"};
    for (const auto* key : {"open-packages-like-folders", "skip-tar-files-over", "size-in-mb"}) handled["prefs-advanced"].removeOne(key);
    buttons["prefs-advanced"] = {"Choose…", "Show Support Folder", "Show Settings File"};
#endif
#ifdef Q_OS_LINUX
    handled["prefs-general"].removeOne("show-icon-in-the-menu-bar");
    handled["prefs-general"].removeOne("check-automatically");
    handled["prefs-general"].removeOne("include-early-versions");
    handled["prefs-advanced"].removeOne("update-feed");
    handled["prefs-finder"] = {"right-click-menu"};
    for (const auto* key : {"open-packages-like-folders", "skip-tar-files-over", "size-in-mb", "do-not-quarantine-extracted-apps"}) {
        handled["prefs-advanced"].removeOne(key);
    }
    buttons["prefs-advanced"] = {"Choose…", "Show Support Folder", "Show Settings File"};
#endif
    QWidget parent;
    auto* view = openSettings(parent, "prefs-general");
    QVERIFY(view);
    QStringList problems;
    for (auto page = handled.begin(); page != handled.end(); ++page) {
        browserValue(view, QStringLiteral("location.hash = '%1'; true").arg(page.key()));
        const auto shown = [&] {
            return QJsonDocument::fromJson(browserValue(view, QStringLiteral(R"JS(JSON.stringify(location.hash !== '#%1' ? {} : {
                ready: true,
                keys: [...document.querySelectorAll('#stage [data-preference-key]')].filter(f => !f.disabled).map(f => f.dataset.preferenceKey.split('/').pop()),
                buttons: [...document.querySelectorAll('#stage button.b')].map(b => b.textContent.trim()),
                loose: [...document.querySelectorAll('#stage input, #stage select, #stage textarea')].filter(f => !f.dataset.preferenceKey
                    && !/^(Password|Preset) actions$/.test(f.getAttribute('aria-label') || '')).length}))JS").arg(page.key())).toString().toUtf8()).object();
        };
        QTRY_VERIFY(shown().value("ready").toBool());
        QTest::qWait(50);
        const auto content = shown();
        auto keys = content.value("keys").toVariant().toStringList();
        auto expected = page.value();
        keys.sort();
        expected.sort();
        if (keys != expected) problems << page.key() + "\nshown:    " + keys.join(", ") + "\nexpected: " + expected.join(", ");
        if (content.value("loose").toInt()) problems << page.key() + " has a control without a key";
        auto labels = content.value("buttons").toVariant().toStringList();
        if (labels != buttons.value(page.key())) problems << page.key() + " buttons: " + labels.join(", ");
    }
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join("\n")));
}

void UiTests::namingAndEncodingSettings() {
    QTemporaryDir temp;
    QVERIFY(QDir(temp.path()).mkdir("site v1.2"));
    QSettings settings;
    settings.beginGroup("preferences/prefs-advanced");
    QCOMPARE(bs::suggestedArchiveName("/x/photo 1.jpg"), "photo 1");
    QCOMPARE(bs::suggestedArchiveName(temp.filePath("site v1.2")), "site v1.2");
    settings.setValue("drop-numbers-at-the-end-of-names", true);
    QCOMPARE(bs::suggestedArchiveName("/x/photo 1.jpg"), "photo");
    QCOMPARE(bs::suggestedArchiveName("/x/report (12).pdf"), "report");
    QCOMPARE(bs::suggestedArchiveName("/x/2026.txt"), "2026");
    settings.setValue("drop-the-extension", false);
    QCOMPARE(bs::suggestedArchiveName("/x/photo 1.jpg"), "photo.jpg");
    settings.remove("");

    QVERIFY(bs::opensAsArchive("/x/a.zip"));
    QVERIFY(!bs::opensAsArchive("/x/a.DOCX"));
    QSettings().setValue("preferences/prefs-archive-types/never-treat-these-as-archives", ".jar; epub");
    QVERIFY(!bs::opensAsArchive("/x/a.jar"));
    QVERIFY(!bs::opensAsArchive("/x/a.epub"));
    QVERIFY(bs::opensAsArchive("/x/a.docx"));
    QSettings().remove("preferences/prefs-archive-types");

    // An old ZIP stores é as one byte, whose meaning depends on the encoding.
    const auto path = temp.filePath("old.zip").toStdString();
    auto* zip = zip_open(path.c_str(), ZIP_CREATE, nullptr);
    QVERIFY(zip_file_add(zip, "caf\xe9.txt", zip_source_buffer(zip, "x", 1, 0), ZIP_FL_ENC_CP437) >= 0);
    QCOMPARE(zip_close(zip), 0);
    settings.setValue("old-zip-text", 1);
    auto archive = bs::ArchiveAccess::open(path);
    QVERIFY(archive);
    const auto result = archive.value().extract(temp.filePath("out").toStdString(), {});
    settings.remove("");
    QVERIFY2(result, result.error.message.c_str());
    QVERIFY(QFileInfo::exists(temp.filePath("out") + QString::fromUtf8("/caf\xc3\xa9.txt")));
}

void UiTests::packagesStayClosed() {
    bs::ArchiveScreen screen;
    screen.show();
    QJsonArray rows;
    for (const auto* path : {"Tool.app/Contents/Info.plist", "Tool.app/icon.png", "docs/a.txt"}) {
        rows.append(QJsonObject{{"p", path}, {"k", "File"}, {"m", "Today, 10:00"}, {"s", 20}, {"c", 10}, {"r", 50}});
    }
    screen.setArchive({{"title", "Packages"}, {"entries", rows}});
    const auto has = [&screen](const QString& selector) {
        return browserValue(&screen, QStringLiteral("Boolean(document.querySelector('%1'))").arg(selector)).toBool();
    };
    QTRY_VERIFY(has("#list [data-act=\"sel:Tool.app\"]"));
    QVERIFY(has("[data-act=\"tog:docs\"]"));
    QVERIFY(!has("[data-act=\"tog:Tool.app\"]"));
    // Searching must not reveal the contents either.
    screen.viewCommand("packages=true");
    QTRY_VERIFY(has("[data-act=\"tog:Tool.app\"]"));
    browserValue(&screen, "document.querySelector('[data-act=\"tog:Tool.app\"]').click(); true");
    QTRY_VERIFY(has("[data-act=\"sel:Tool.app/icon.png\"]"));
    screen.viewCommand("packages=false");
    QTRY_VERIFY(!has("[data-act=\"sel:Tool.app/icon.png\"]"));
}

void UiTests::documentsExtractAtOnceWhenChosen() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("file.txt"), "data"));
    const auto path = temp.filePath("photos.zip");
    QVERIFY(bs::createArchive(path.toStdString(), {temp.filePath("file.txt").toStdString()}, bs::ArchiveFormat::Zip));
    bs::MainWindow window;
    const QString key = "preferences/prefs-general/extract-at-once-when-opened-from-finder";
    QSettings().setValue(key, true);
    window.openWithAction("document", {path});
    QSettings().remove(key);
    QTRY_VERIFY(QFileInfo::exists(temp.filePath("photos.zip.contents/file.txt")));
    QCOMPARE(window.windowTitle(), "BitSquash");
    QTest::qWait(50);
    window.openWithAction("document", {path});
    QTRY_VERIFY(window.windowTitle().startsWith("photos.zip"));
}

void UiTests::speedSettingsReachTheJob() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("data.bin"), QByteArray(2 * 1024 * 1024, 'x')));
    QSettings settings;
    settings.beginGroup("preferences/prefs-advanced");
    settings.setValue("threads-per-job", 2);
    settings.setValue("run-at-low-priority", true);
    for (const auto& [format, name] : {std::pair{bs::ArchiveFormat::SevenZip, "a.7z"}, {bs::ArchiveFormat::TarXz, "a.tar.xz"},
                                       {bs::ArchiveFormat::TarZstd, "a.tar.zst"}, {bs::ArchiveFormat::Zip, "a.zip"}}) {
        const auto path = temp.filePath(name).toStdString();
        const auto created = bs::createArchive(path, {temp.filePath("data.bin").toStdString()}, format);
        QVERIFY2(created, created.error.message.c_str());
        auto archive = bs::ArchiveAccess::open(path);
        QVERIFY(archive);
        QVERIFY(archive.value().test(""));
    }
#ifdef Q_OS_MACOS
    const auto priority = [] {
        auto seen = std::make_shared<std::atomic<int>>(-1);
        auto job = bs::runArchiveJob([seen](bs::ProgressCallback) { *seen = qos_class_self(); return bs::Status::ok(); });
        job.waitForFinished();
        return seen->load();
    };
    QCOMPARE(priority(), int(QOS_CLASS_BACKGROUND));
    settings.remove("run-at-low-priority");
    // A pool thread that ran a quiet job must recover.
    for (int index = 0; index < 20; ++index) QVERIFY(priority() != int(QOS_CLASS_BACKGROUND));
#endif
    settings.remove("");
}

void UiTests::convertsMenuSettings() {
    QSettings settings;
    // New installations start with the basic menus. Others keep what they have.
    settings.setValue("welcomeShown", false);
    bs::convertMenuSettings();
    settings.setValue("welcomeShown", true);
    QCOMPARE(settings.value("preferences/prefs-finder/right-click-menu").toInt(), 1);
    QCOMPARE(settings.value("preferences/prefs-explorer/right-click-menu").toInt(), 1);
    settings.beginGroup("preferences");
    settings.remove("prefs-explorer");
    const auto converted = [&](const QString& page, const QVariantMap& old) {
        settings.remove(page);
        for (auto it = old.begin(); it != old.end(); ++it) settings.setValue(page + '/' + it.key(), it.value());
        bs::convertMenuSettings();
        for (const auto& key : old.keys()) if (settings.contains(page + '/' + key)) return -2;
        const auto level = settings.value(page + "/right-click-menu", -1).toInt();
        settings.remove(page);
        return level;
    };
    QCOMPARE(converted("prefs-finder", {}), -1);
    QCOMPARE(converted("prefs-finder", {{"menu-when-i-right-click", false}, {"only-the-default-action", true}}), 0);
    QCOMPARE(converted("prefs-finder", {{"only-the-default-action", true}, {"extra-actions-open-test-collect-checksums", true}}), 1);
    QCOMPARE(converted("prefs-finder", {{"only-work-in-these-folders", true}, {"folders", QStringList{"/one"}}}), 2);
    QCOMPARE(converted("prefs-explorer", {{"show-presets", false}, {"show-extra-actions", false}}), 1);
    QCOMPARE(converted("prefs-explorer", {{"show-presets", false}}), 2);
    // A choice already made in Settings wins.
    settings.setValue("prefs-finder/right-click-menu", 0);
    settings.setValue("prefs-finder/only-the-default-action", true);
    bs::convertMenuSettings();
    QCOMPARE(settings.value("prefs-finder/right-click-menu").toInt(), 0);
    settings.remove("prefs-finder");
}

void UiTests::settingsPageMatchesPresetDefaults_data() {
    QTest::addColumn<QString>("kind");
    QTest::newRow("save") << "save";
    QTest::newRow("extract") << "extract";
}

void UiTests::settingsPageMatchesPresetDefaults() {
    QFETCH(QString, kind);
    QWidget parent;
    auto* view = openSettings(parent, bs::presetTab(kind));
    QVERIFY(view);
    const auto presets = bs::presets(kind);
    int compared = 0;
    for (int index = 0; index < presets.size(); ++index) {
        const auto json = browserValue(view, QStringLiteral(R"JS((() => {
            document.querySelectorAll('#stage .lst button')[%1].click();
            const shown = {};
            for (const f of document.querySelectorAll('[data-preference-key]'))
                shown[f.dataset.preferenceKey.split('/').pop()] = f.type === 'checkbox' ? f.checked
                    : f.tagName === 'SELECT' ? f.selectedIndex : f.value;
            return JSON.stringify(shown);
        })())JS").arg(index)).toString();
        const auto shown = QJsonDocument::fromJson(json.toUtf8()).object().toVariantMap();
        QVERIFY(shown.size() > 10);
        for (auto it = shown.begin(); it != shown.end(); ++it) {
            if (it.key() == "name" || it.key() == "use-as-default") continue;
            const auto expected = bs::presetDefault(kind, presets[index].templateIndex, it.key());
            // Keys without a stated default start out empty, off or at the first choice.
            const auto wanted = expected.isValid() ? expected.toInt() : 0;
            QVERIFY2(it.value().toInt() == wanted, qPrintable(presets[index].name + ": " + it.key() + " shows " + it.value().toString()));
            ++compared;
        }
    }
    QVERIFY(compared > 40);
}

void UiTests::dialogsFollowBuiltInPresets() {
    QTemporaryDir temp;
    std::vector<bs::ArchiveEntry> entries(3);
    entries[0].path = "one.txt";
    entries[1].path = "two.txt";
    entries[2].path = ".DS_Store";
    const auto extract = [&](const QString& preset) {
        QTimer::singleShot(0, qApp, [] {
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) dialog->accept();
        });
        return bs::chooseExtraction(nullptr, temp.filePath("photos.zip"), entries, {}, preset);
    };
    const auto tidy = extract("builtin-0");
    QVERIFY(tidy);
    QCOMPARE(tidy->destination, temp.filePath("photos"));
    QCOMPARE(tidy->archiveDisposition, 0);
    QVERIFY(tidy->options.includeEntry(entries[0]));
    QVERIFY(!tidy->options.includeEntry(entries[2]));
    const auto trash = extract("builtin-1");
    QVERIFY(trash);
    QCOMPARE(trash->archiveDisposition, 1);

    // A stored preset without a filter keeps every file.
    bs::storePreset("extract", "Everything", {{"filter-id", ""}, {"extract-to", 0}});
    const auto stored = bs::presets("extract").constLast();
    QCOMPARE(bs::presetFilterIndex("extract", stored), 0);
    QSettings().remove("preferences/preset-library/prefs-extract-presets");
    QSettings().remove("preferences/prefs-extract-presets");
}

void UiTests::queueRunsFollowUpAfterSuccess() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("file.txt"), "data"));
    QVERIFY(bs::createArchive(temp.filePath("good.zip").toStdString(), {temp.filePath("file.txt").toStdString()}, bs::ArchiveFormat::Zip));
    QVERIFY(writeText(temp.filePath("bad.zip"), "not an archive"));
    QStringList finished;
    bs::OperationsQueue queue(nullptr, [](const QString&, const QString&) {});
    queue.add(bs::BatchOperation::Extract, {temp.filePath("good.zip"), temp.filePath("bad.zip")}, temp.path(), {},
              [&finished](const QString& input, const QString&) { finished << input; return QString(); });
    QTRY_VERIFY(!queue.hasWork());
    QCOMPARE(finished, QStringList{temp.filePath("good.zip")});
}

void UiTests::viewChoicesAreRemembered() {
    bs::MainWindow window;
    const auto toggle = [&window](const QString& title) {
        const auto actions = window.findChildren<QAction*>();
        const auto found = std::ranges::find(actions, title, &QAction::text);
        if (found == actions.end()) return false;
        (*found)->trigger();
        return true;
    };
    QVERIFY(toggle("Hidden Files"));
    QVERIFY(toggle("Path Bar"));
    QCOMPARE(QSettings().value("hidden"), QVariant(true));
    QCOMPARE(QSettings().value("path-bar"), QVariant(false));
    QVERIFY(toggle("Hidden Files"));
    QCOMPARE(QSettings().value("hidden"), QVariant(false));
    QSettings().remove("hidden");
    QSettings().remove("path-bar");
}

void UiTests::extensionsReadAppSettings() {
#ifdef Q_OS_MACOS
    // The domain must follow the app's organization and application names.
    const QSettings app(QSettings::NativeFormat, QSettings::UserScope, "BitSquash", "BitSquash");
    QCOMPARE(QFileInfo(app.fileName()).completeBaseName(), QString::fromCFString(bs::sharedSettingsDomain));

    QSettings probe(QSettings::NativeFormat, QSettings::UserScope, "BitSquashSharedTest", "Probe");
    const auto file = probe.fileName();
    const auto domain = QFileInfo(file).completeBaseName().toCFString();
    probe.setValue("preferences/prefs-quick-look/size-in-mb", 42);
    probe.sync();
    int number = 0;
    const auto value = bs::copySharedSetting(CFSTR("preferences/prefs-quick-look/size-in-mb"), domain);
    if (value && CFGetTypeID(value) == CFNumberGetTypeID()) {
        CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberIntType, &number);
    }
    if (value) CFRelease(value);
    CFRelease(domain);
    probe.clear();
    probe.sync();
    QFile::remove(file);
    QCOMPARE(number, 42);
#endif
}

void UiTests::extractedFilesInheritQuarantine_data() {
    QTest::addColumn<int>("format");
    QTest::addColumn<QString>("name");
    QTest::newRow("zip") << int(bs::ArchiveFormat::Zip) << "a.zip";
    QTest::newRow("split zip") << int(bs::ArchiveFormat::Zip) << "s.zip";
    QTest::newRow("tar") << int(bs::ArchiveFormat::Tar) << "a.tar";
    QTest::newRow("7z") << int(bs::ArchiveFormat::SevenZip) << "a.7z";
}

void UiTests::extractedFilesInheritQuarantine() {
#ifndef Q_OS_MACOS
    QSKIP("Quarantine is a macOS feature");
#endif
    QFETCH(int, format);
    QFETCH(QString, name);
    namespace fs = std::filesystem;
    QTemporaryDir temp;
    const fs::path root = temp.path().toStdString();
    QVERIFY(writeText(temp.filePath("input/Tool.app/Contents/MacOS/tool"), "#!/bin/sh\n"));
    QVERIFY(writeText(temp.filePath("input/read me.txt"), "text"));
    fs::create_symlink("read me.txt", root / "input/link");
    bs::AddOptions create;
    if (name.startsWith('s')) create.splitBytes = 300;
    auto path = root / name.toStdString();
    const auto created = bs::createArchive(path, {root / "input"}, bs::ArchiveFormat(format), create);
    QVERIFY2(created, created.error.message.c_str());
    if (create.splitBytes) path += ".001";
    const auto extract = [&](const char* output) {
        auto archive = bs::ArchiveAccess::open(path.string());
        const auto result = archive.value().extract((root / output).string(), {});
        return result ? std::string() : "failed: " + result.error.message;
    };
    const std::vector<fs::path> items{"input", "input/read me.txt", "input/Tool.app", "input/Tool.app/Contents",
                                      "input/Tool.app/Contents/MacOS/tool"};
    QCOMPARE(extract("plain"), std::string());
    for (const auto& item : items) QCOMPARE(bs::readQuarantine(root / "plain" / item), std::string());

    // 0x40 records that the user approved this archive. That must not approve the app inside.
    QVERIFY(bs::writeQuarantine(path, "00c3;65920000;Browser;ABC-123"));
    fs::create_directories(root / "marked" / "input");
    QCOMPARE(extract("marked"), std::string());
    QCOMPARE(bs::readQuarantine(root / "marked" / "input"), std::string()); // Existed before
    for (std::size_t index = 1; index < items.size(); ++index) {
        QCOMPARE(bs::readQuarantine(root / "marked" / items[index]), std::string("0083;65920000;Browser;ABC-123"));
    }

    const QString key = "preferences/prefs-advanced/do-not-quarantine-extracted-apps";
    QSettings().setValue(key, true);
    const auto outcome = extract("apps");
    QSettings().remove(key);
    QCOMPARE(outcome, std::string());
    QCOMPARE(bs::readQuarantine(root / "apps/input/Tool.app/Contents/MacOS/tool"), std::string());
    QVERIFY(!bs::readQuarantine(root / "apps/input/read me.txt").empty());
}

void UiTests::savedArchiveKeepsQuarantine() {
#ifndef Q_OS_MACOS
    QSKIP("Quarantine is a macOS feature");
#endif
    namespace fs = std::filesystem;
    QTemporaryDir temp;
    const fs::path root = temp.path().toStdString();
    QVERIFY(writeText(temp.filePath("input/file.txt"), "text"));
    QVERIFY(QDir(temp.path()).mkpath("input/empty"));
    const std::string mark = "0083;65920000;Browser;ABC-123";
    for (const auto format : {bs::ArchiveFormat::Zip, bs::ArchiveFormat::SevenZip}) {
        const bool sevenZip = format == bs::ArchiveFormat::SevenZip;
        const auto path = root / (sevenZip ? "direct.7z" : "direct.zip");
        QVERIFY(bs::createArchive(path, {root / "input"}, format));
        QVERIFY(bs::writeQuarantine(path, mark));
        auto editable = bs::EditableArchive::open(QString::fromStdString(path.string()), sevenZip);
        QVERIFY(editable);
        QVERIFY(editable.value().removeEntry("input/empty"));
        QVERIFY(editable.value().save());
        QCOMPARE(bs::readQuarantine(path), mark);
    }

    // The window edits a working copy and writes it back on Save.
    const auto path = temp.filePath("window.zip");
    QVERIFY(bs::createArchive(path.toStdString(), {root / "input"}, bs::ArchiveFormat::Zip));
    QVERIFY(bs::writeQuarantine(path.toStdString(), mark));
    bs::MainWindow window;
    window.openArchive(path);
    QTRY_VERIFY(window.windowTitle().startsWith("window.zip"));
    const auto trigger = [&window](const QString& title) {
        auto* action = findMenuAction(window, title);
        if (action) action->trigger();
        return action != nullptr;
    };
    QTimer::singleShot(0, qApp, [] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) box->button(QMessageBox::Yes)->click();
    });
    QVERIFY(trigger("Delete Empty Folders…"));
    const auto* tabs = window.findChild<QTabBar*>();
    QTRY_VERIFY(tabs->tabText(0).endsWith(QStringLiteral("•")));
    QVERIFY(trigger("Save"));
    QVERIFY(!tabs->tabText(0).endsWith(QStringLiteral("•")));
    auto saved = bs::ArchiveAccess::open(path.toStdString());
    QVERIFY(saved);
    QCOMPARE(saved.value().stats().value().folderCount, std::uint64_t(1));
    QCOMPARE(bs::readQuarantine(path.toStdString()), mark);
}

void UiTests::selectsSeveralEntries() {
    QTemporaryDir temp;
    std::vector<std::filesystem::path> inputs;
    for (const auto* name : {"a.txt", "b.txt", "c.txt", "d.txt"}) {
        QVERIFY(writeText(temp.filePath(name), name));
        inputs.emplace_back(temp.filePath(name).toStdString());
    }
    const auto path = temp.filePath("many.zip");
    QVERIFY(writeText(temp.filePath("folder/inner.txt"), "inner"));
    inputs.emplace_back(temp.filePath("folder").toStdString());
    QVERIFY(bs::createArchive(path.toStdString(), inputs, bs::ArchiveFormat::Zip));
    bs::MainWindow window;
    window.show();
    window.openArchive(path);
    auto* screen = window.findChild<bs::ArchiveScreen*>();
    const auto click = [screen](const QString& name, const QString& keys = {}) {
        return browserValue(screen, QStringLiteral("(() => { const item = document.querySelector('#list button[data-act=\"sel:%1\"]');"
            "item?.dispatchEvent(new MouseEvent('click', {bubbles: true, cancelable: true, %2})); return Boolean(item); })()")
            .arg(name, keys)).toBool();
    };
    const auto selected = [&window] {
        QStringList names;
        for (auto* tree : window.findChildren<QTreeWidget*>()) {
            for (const auto* item : tree->selectedItems()) names << item->data(0, Qt::UserRole).toString();
        }
        names.sort();
        return names;
    };
    const auto highlighted = [screen] {
        return browserValue(screen, "[...document.querySelectorAll('#list .on')].length").toInt();
    };
    QTRY_VERIFY(click("a.txt"));
    QTRY_COMPARE(selected(), QStringList{"a.txt"});
    QVERIFY(click("c.txt", "metaKey: true"));
    QTRY_COMPARE(selected(), (QStringList{"a.txt", "c.txt"}));
    QCOMPARE(highlighted(), 2);
    QVERIFY(click("a.txt", "metaKey: true"));
    QTRY_COMPARE(selected(), QStringList{"c.txt"});
    QVERIFY(click("b.txt"));
    QTRY_COMPARE(selected(), QStringList{"b.txt"});
    QVERIFY(click("d.txt", "shiftKey: true"));
    QTRY_COMPARE(selected(), (QStringList{"b.txt", "c.txt", "d.txt"}));
    QCOMPARE(highlighted(), 3);
    QVERIFY(click("b.txt"));
    QTRY_COMPARE(selected(), QStringList{"b.txt"});

    // In the icon view, adding a folder must not open it.
    browserValue(screen, "location.hash = 'icon-view'; true");
    QTRY_VERIFY(browserValue(screen, "Boolean(document.querySelector('#list .ic, .ic button[data-k]'))").toBool());
    QTRY_VERIFY(click("a.txt"));
    QTRY_COMPARE(selected(), QStringList{"a.txt"});
    QVERIFY(click("folder", "metaKey: true"));
    QTRY_COMPARE(selected(), (QStringList{"a.txt", "folder"}));
    QCOMPARE(highlighted(), 2);
}

void UiTests::cancelsMainWindowExtraction() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("big.bin"), QByteArray(60 * 1024 * 1024, 'x')));
    QVERIFY(QDir(temp.path()).mkdir("Output"));
    const auto path = temp.filePath("big.zip");
    QVERIFY(bs::createArchive(path.toStdString(), {temp.filePath("big.bin").toStdString()}, bs::ArchiveFormat::Zip));
    QSettings settings;
    settings.setValue("favoriteFolders", QStringList{temp.filePath("Output")});
    bs::MainWindow window;
    window.show();
    window.openArchive(path);
    QTRY_VERIFY(window.windowTitle().startsWith("big.zip"));
    auto* cancel = window.findChild<QPushButton*>("cancelJob");
    QVERIFY(cancel && !cancel->isVisible());
    const auto extract = [&window] {
        for (auto* menu : window.findChildren<QMenu*>()) if (menu->title() == "Extract To") emit menu->aboutToShow();
        for (auto* menu : window.findChildren<QMenu*>()) {
            if (menu->title() != "Favorite Folders") continue;
            for (auto* action : menu->actions()) if (action->text() == "Output" && action->toolTip() == "Output") { action->trigger(); return true; }
        }
        return false;
    };
    QVERIFY(extract());
    QVERIFY(cancel->isVisible());
    cancel->click();
    QTRY_VERIFY(!cancel->isVisible());
    QVERIFY(!QApplication::activeModalWidget());
    QVERIFY(QDir(temp.filePath("Output")).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot));
    QStringList states;
    for (const auto* table : window.findChildren<QTableWidget*>()) {
        if (table->columnCount() == 5 && table->rowCount() == 1) states << table->item(0, 2)->text();
    }
    QCOMPARE(states, QStringList{"Cancelled"});
    // The window must be usable again.
    QVERIFY(extract());
    QTRY_VERIFY(QFileInfo::exists(temp.filePath("Output/big.bin")));
    QTRY_VERIFY(!cancel->isVisible());
    settings.setValue("favoriteFolders", QStringList{});
}

void UiTests::parsesLinks() {
    QTemporaryDir temp;
    const auto file = temp.filePath("my photos & 100% a+b #1.zip");
    const auto second = temp.filePath("notes.txt");
    QVERIFY(writeText(file, "x"));
    QVERIFY(writeText(second, "y"));
    // A link writes C:/folder as /C:/folder.
    const auto encoded = QString::fromLatin1(QUrl::toPercentEncoding(file.startsWith('/') ? file : '/' + file, "/"));
    const auto parse = [](const QString& text) { return bs::parseAppLink(QUrl(text)); };

    auto link = parse("bitsquash://open" + encoded);
    QCOMPARE(link.action, "open");
    QCOMPARE(link.files, QStringList{file});
    link = parse("bitsquash://extract/Unpack%20and%20tidy?" + encoded);
    QCOMPARE(link.preset, "Unpack and tidy");
    QCOMPARE(link.files, QStringList{file});
    QVERIFY(!link.trusted);
    link = parse("bitsquash://compress/Encrypted%207z?" + encoded);
    QCOMPARE(link.preset, "Encrypted 7z");
    link = parse("bitsquash://collect");
    QCOMPARE(link.action, "collect");
    QVERIFY(link.files.isEmpty() && !link.missing);
    QVERIFY(parse("bitsquash://extract/x?/no/such/file.zip").missing);
#ifdef Q_OS_WIN
    QVERIFY(parse("bitsquash://open?file=file://localhost/C$/Windows/win.ini").missing);
    QVERIFY(parse("bitsquash://open?//localhost/C$/Windows/win.ini").missing);
#endif

    // The form that the extensions send.
    const auto fileValue = QString::fromLatin1(QUrl::toPercentEncoding(QUrl::fromLocalFile(file).toString(QUrl::FullyEncoded)));
    const auto form = "bitsquash://extract?file=" + fileValue + "&preset=builtin-0&item=docs/&item=a%26b.txt&key=";
    link = parse(form + bs::appLinkKey());
    QCOMPARE(link.files, QStringList{file});
    QCOMPARE(link.items, (QStringList{"docs", "a&b.txt"}));
    QVERIFY(link.trusted);
    QVERIFY(!parse(form + "guess").trusted);
    QVERIFY(!parse(form).trusted);
    // A link must not count as a document that Finder opened.
    QCOMPARE(parse("bitsquash://document?file=" + fileValue).action, "open");
    // A grouped selection sends one file parameter for each selected item.
    const auto secondValue = QString::fromLatin1(QUrl::toPercentEncoding(QUrl::fromLocalFile(second).toString(QUrl::FullyEncoded)));
    const auto grouped = parse("bitsquash://compress?file=" + fileValue + "&file=" + secondValue + "&key=" + bs::appLinkKey());
    QCOMPARE(grouped.action, "compress");
    QCOMPARE(grouped.files, (QStringList{file, second}));

    QCOMPARE(bs::findPreset("extract", "unpack AND tidy")->id, "builtin-0");
    QCOMPARE(bs::findPreset("save", "builtin-1")->name, "Encrypted 7z");
    QVERIFY(!bs::findPreset("save", "none"));
}

void UiTests::linksExtractWithPresets() {
    QTemporaryDir temp;
    QVERIFY(QDir(temp.path()).mkdir("docs"));
    QVERIFY(writeText(temp.filePath("docs/a.txt"), "a"));
    QVERIFY(writeText(temp.filePath("b.txt"), "b"));
    const auto path = temp.filePath("photos.zip");
    QVERIFY(bs::createArchive(path.toStdString(), {temp.filePath("docs").toStdString(), temp.filePath("b.txt").toStdString()}, bs::ArchiveFormat::Zip));
    bs::MainWindow window;
    // Selected items can be taken twice without a clash.
    const bs::AppLink link{.action = "extract", .files = {path}, .items = {"docs"}, .preset = "builtin-0", .trusted = true};
    window.openLink(link);
    window.openLink(link);
    QTRY_VERIFY(QFileInfo::exists(temp.filePath("photos.zip.contents/docs/a.txt")));
    QTRY_VERIFY(QFileInfo::exists(temp.filePath("photos.zip 2.contents/docs/a.txt")));
    QVERIFY(!QFileInfo::exists(temp.filePath("photos.zip.contents/b.txt")));
    // An unknown preset must not fall back to another one.
    QString text;
    QTimer::singleShot(0, &window, [&] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) { text = box->text(); box->reject(); }
    });
    window.openLink({.action = "extract", .files = {path}, .preset = "Nope", .trusted = true});
    QVERIFY(text.contains("Nope"));
}

void UiTests::linksAskBeforeExtracting() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("b.txt"), "b"));
    const auto path = temp.filePath("web.zip");
    QVERIFY(bs::createArchive(path.toStdString(), {temp.filePath("b.txt").toStdString()}, bs::ArchiveFormat::Zip));
    bs::MainWindow window;
    int questions = 0;
    const auto answer = [&](const QString& choice, bool always) {
        QTimer::singleShot(0, &window, [&questions, choice, always] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box) return;
            ++questions;
            box->checkBox()->setChecked(always);
            for (auto* button : box->buttons()) if (button->text().remove('&') == choice) { button->click(); return; }
            box->reject();
        });
    };
    const bs::AppLink link{.action = "extract", .files = {path}, .place = "here"};
    answer("Cancel", true);
    window.openLink(link);
    QCOMPARE(questions, 1);
    QTest::qWait(100);
    QVERIFY(!QFileInfo::exists(path + ".contents"));
    QVERIFY(!QSettings().contains("links/allow"));
    answer("Extract", true);
    window.openLink(link);
    QCOMPARE(questions, 2);
    QTRY_VERIFY(QFileInfo::exists(path + ".contents/b.txt"));
    QVERIFY(QDir(path + ".contents").removeRecursively());
    QVERIFY(QSettings().value("links/allow").toBool());
    QSettings().remove("links/allow");
}

void UiTests::linksCollectFiles() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("b.txt"), "b"));
    bs::MainWindow window;
    int questions = 0;
    QTimer::singleShot(0, &window, [&] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) { ++questions; box->button(QMessageBox::Yes)->click(); }
    });
    window.openLink({.action = "collect", .files = {temp.filePath("b.txt")}});
    QCOMPARE(questions, 1);
    // A second link adds to the collection instead of ending it.
    window.openLink({.action = "collect", .files = {temp.filePath("b.txt"), temp.path()}});
    QStringList listed;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        if (const auto* files = dialog->findChild<QListWidget*>()) {
            for (int row = 0; row < files->count(); ++row) listed << files->item(row)->text();
        }
        dialog->reject();
    });
    for (auto* item : window.findChildren<QAction*>()) {
        if (item->shortcut() == QKeySequence(QKeySequence::New)) { item->trigger(); break; }
    }
    QCOMPARE(listed, (QStringList{temp.filePath("b.txt"), temp.path()}));
}

void UiTests::publishesPresetsForExtensions() {
    const auto stored = [](const QString& kind) { return QSettings().value("extensions/" + kind + "-presets").toStringList(); };
    bs::publishPresets();
    QCOMPARE(stored("save").size(), 5);
    QCOMPARE(stored("extract").constFirst(), "builtin-0|Unpack and tidy");
    // A new name in Settings reaches the extensions at once.
    QWidget parent;
    bs::showPreferences(&parent, "prefs-extract-presets");
    auto* bridge = parent.findChild<bs::PreferencesBridge*>();
    QVERIFY(bridge);
    bridge->setValue("prefs-extract-presets/builtin-0/name", "Mine");
    QCOMPARE(stored("extract").constFirst(), "builtin-0|Mine");
    bridge->setValue("prefs-extract-presets/builtin-0/name", {});
    QCOMPARE(stored("extract").constFirst(), "builtin-0|Unpack and tidy");
}

void UiTests::queuedPresetMovesArchive() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("b.txt"), "b"));
    QVERIFY(QDir(temp.path()).mkdir("done"));
    const auto path = temp.filePath("a.zip");
    QVERIFY(bs::createArchive(path.toStdString(), {temp.filePath("b.txt").toStdString()}, bs::ArchiveFormat::Zip));
    const QString prefix = "preferences/prefs-extract-presets/builtin-0/";
    QSettings().setValue(prefix + "move-archive-to", 2);
    QSettings().setValue(prefix + "move-archive-to-folder", temp.filePath("done"));
    QSettings().setValue(prefix + "completion-action", int(bs::CompletionAction::CopyPath));
    bs::MainWindow window;
    window.openLink({.action = "extract", .files = {path}, .items = {"b.txt"}, .preset = "builtin-0", .trusted = true});
    QTRY_COMPARE(QApplication::clipboard()->text(), path + ".contents");
    QVERIFY(QFileInfo::exists(path)); // Only some items were extracted.
    QVERIFY(QDir(path + ".contents").removeRecursively());
    window.openLink({.action = "extract", .files = {path}, .preset = "builtin-0", .trusted = true});
    QTRY_VERIFY(QFileInfo::exists(temp.filePath("done/a.zip")));
    QSettings().remove("preferences/prefs-extract-presets");
    QVERIFY(!QFileInfo::exists(path));
    QVERIFY(QFileInfo::exists(path + ".contents/b.txt"));
}

void UiTests::vaultPasswordChangesAndResets() {
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    // The vault of the test app lives in its own folder.
    const auto folder = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QVERIFY(folder.contains("BitSquashUiTest"));
    bs::PasswordVault vault;
    QCOMPARE(vault.reset(), QString());
    QVERIFY(!vault.exists());
    QVERIFY(!vault.changePassword("old", "new").isEmpty());
#ifdef Q_OS_MACOS
    // The idle limit must reach the keychain itself.
    const auto limits = [&folder] {
        QProcess tool;
        tool.setProcessChannelMode(QProcess::MergedChannels);
        tool.start("/usr/bin/security", {"show-keychain-info", folder + "/Archive Passwords.keychain-db"});
        tool.waitForFinished();
        return QString::fromUtf8(tool.readAll());
    };
    QCOMPARE(vault.unlock("old", 660), QString());
    QVERIFY2(limits().contains("lock-on-sleep") && limits().contains("timeout=660s"), qPrintable(limits()));
    QCOMPARE(vault.unlock("old", 0), QString());
    QVERIFY2(limits().contains("lock-on-sleep") && limits().contains("no-timeout"), qPrintable(limits()));
#else
    QCOMPARE(vault.unlock("old", 1), QString());
    QTRY_VERIFY_WITH_TIMEOUT(!vault.unlocked(), 1500);
    QCOMPARE(vault.unlock("old", 0), QString());
#endif
    QCOMPARE(vault.save("/tmp/a.zip", "secret"), QString());

    QVERIFY(!vault.changePassword("wrong", "new").isEmpty());
    QVERIFY(!vault.changePassword("old", "").isEmpty());
    QCOMPARE(vault.unlock("old", 0), QString());
    QCOMPARE(vault.changePassword("old", QString::fromUtf8("n\xc3\xa9w")), QString());
    QVERIFY(vault.unlocked());
    QCOMPARE(vault.password("/tmp/a.zip"), "secret");

    bs::PasswordVault later;
    QVERIFY(!later.unlock("old", 0).isEmpty());
    // Changing the password of a locked vault leaves it locked. A wrong try must not block the right one.
    QVERIFY(!later.changePassword("wrong", "third").isEmpty());
    QCOMPARE(later.changePassword(QString::fromUtf8("n\xc3\xa9w"), "third"), QString());
    QVERIFY(!later.unlocked());
    QCOMPARE(later.unlock("third", 0), QString());
    QCOMPARE(later.password("/tmp/a.zip"), "secret");
    QCOMPARE(later.reset(), QString());
    QVERIFY(!later.exists());
    QCOMPARE(later.unlock("fresh", 0), QString());
    QVERIFY(later.archives().isEmpty());
    QCOMPARE(later.reset(), QString());
#endif
}

void UiTests::everyMenuItemHasHelp() {
    QSettings().setValue("recentArchives", QStringList{"/tmp/old.zip"});
    bs::MainWindow window;
    QSettings().remove("recentArchives");
    QStringList missing;
    int items = 0;
    std::function<void(QMenu*)> visit = [&](QMenu* menu) {
        emit menu->aboutToShow(); // Fills the menus that list presets and folders.
        for (auto* action : menu->actions()) {
            if (action->isSeparator()) continue;
            ++items;
            if (action->statusTip().isEmpty()) missing << menu->title() + " > " + action->text();
            action->hover();
            if (window.statusBar()->currentMessage() != action->statusTip()) missing << "not shown: " + action->text();
            if (action->menu()) visit(action->menu());
        }
        emit menu->aboutToHide();
        if (!window.statusBar()->currentMessage().isEmpty()) missing << "stays after closing " + menu->title();
    };
    for (auto* top : window.menuBar()->actions()) if (top->menu()) visit(top->menu());
    QVERIFY(items > 80);
    QVERIFY2(missing.isEmpty(), qPrintable(missing.join('\n')));
}

void UiTests::linuxUsesPackageManagerForUpdates() {
#ifdef Q_OS_LINUX
    bs::MainWindow window;
    window.show();
    QVERIFY(!findMenuAction(window, QStringLiteral("Check for Updates…")));
    QWidget parent;
    auto* view = openSettings(parent, "prefs-general");
    QVERIFY(view);
    QCOMPARE(browserValue(view, "Boolean(document.querySelector('[data-preference-key=\"prefs-general/check-automatically\"]'))").toBool(), false);
    QCOMPARE(browserValue(view, "Boolean(document.querySelector('[data-preference-key=\"prefs-general/include-early-versions\"]'))").toBool(), false);
    browserValue(view, "location.hash = 'prefs-advanced'; true");
    QTRY_VERIFY(browserValue(view, "Boolean(document.querySelector('[data-preference-key=\"prefs-advanced/jobs-at-once\"]'))").toBool());
    QCOMPARE(browserValue(view, "Boolean(document.querySelector('[data-preference-key=\"prefs-advanced/update-feed\"]'))").toBool(), false);
#else
    bs::MainWindow window;
    window.show();
    QVERIFY(findMenuAction(window, QStringLiteral("Check for Updates…")));
#endif
}

void UiTests::kdeShowsDolphinIntegration() {
#ifdef Q_OS_LINUX
    struct SavedEnvironment {
        QByteArray desktop = qgetenv("XDG_CURRENT_DESKTOP");
        QByteArray session = qgetenv("XDG_SESSION_DESKTOP");
        bool hadDesktop = qEnvironmentVariableIsSet("XDG_CURRENT_DESKTOP");
        bool hadSession = qEnvironmentVariableIsSet("XDG_SESSION_DESKTOP");
        ~SavedEnvironment() {
            if (hadDesktop) qputenv("XDG_CURRENT_DESKTOP", desktop);
            else qunsetenv("XDG_CURRENT_DESKTOP");
            if (hadSession) qputenv("XDG_SESSION_DESKTOP", session);
            else qunsetenv("XDG_SESSION_DESKTOP");
        }
    } saved;
    qputenv("XDG_CURRENT_DESKTOP", "KDE");
    qputenv("XDG_SESSION_DESKTOP", "KDE");
    QWidget parent;
    auto* view = openSettings(parent, "prefs-finder");
    QVERIFY(view);
    const bool hasDolphinNote = browserValue(
        view, "document.body.textContent.includes('Dolphin reads the right-click menu and presets from BitSquash')").toBool();
    const bool hasDolphinTab = browserValue(
        view, "Array.from(document.querySelectorAll('.seg a')).some(a => a.textContent.includes('Dolphin'))").toBool();
    QVERIFY(hasDolphinNote);
    QVERIFY(hasDolphinTab);
#else
    QSKIP("KDE integration is Linux-only");
#endif
}

// Labels of the controls that have no description.
QStringList withoutHelp(QWebEngineView* view, const QString& root, int* count = nullptr) {
    const auto found = QJsonDocument::fromJson(browserValue(view, QStringLiteral(R"JS(JSON.stringify(
        [...document.querySelectorAll('%1')].filter(b => b.offsetParent).map(b => [window.bitSquashHelpKey(b),
            (b.getAttribute('aria-label') || b.textContent).trim().slice(0, 40)])))JS").arg(root)).toString().toUtf8()).array();
    QStringList missing;
    for (const auto& item : found) {
        if (bs::helpText(item[0].toString()).isEmpty()) missing << item[1].toString() + " (" + item[0].toString() + ")";
    }
    if (count) *count += static_cast<int>(found.size());
    return missing;
}

void UiTests::everyArchiveButtonHasHelp() {
    bs::MainWindow window;
    window.show();
    auto* screen = window.findChild<bs::ArchiveScreen*>();
    QVERIFY(screen);
    QTRY_VERIFY(browserValue(screen, "Boolean(window.bitSquashHelpKey && document.querySelector('#stage h3'))").toBool());
    int count = 0;
    const QString all = "#stage button, #stage input[type=search]";
    auto missing = withoutHelp(screen, all, &count);
    screen->setFavorites({QJsonObject{{"name", "Shelf"}, {"count", 1}, {"files", QJsonArray{"/tmp/shelf.zip"}}}});
    screen->setArchive({{"title", "Help"}, {"recent", QJsonArray{"/tmp/old.zip"}}, {"entries", QJsonArray{
        QJsonObject{{"p", "docs/a.txt"}, {"k", "File"}, {"m", ""}, {"s", 1}, {"c", 1}, {"r", 100}}}}});
    QTRY_VERIFY(browserValue(screen, "Boolean(document.querySelector('[data-act=\"tog:docs\"]'))").toBool());
    browserValue(screen, "document.querySelector('[data-favorite-folder]').click(); true");
    for (const auto* id : {"flat-list", "main-window", "column-view", "icon-view"}) {
        browserValue(screen, QStringLiteral("location.hash = '%1'; true").arg(id));
        QTest::qWait(50);
        missing << withoutHelp(screen, all, &count);
    }
    browserValue(screen, "location.hash = 'main-window'; true");
    QTest::qWait(50);
    for (const auto* menu : {"extract", "view"}) {
        browserValue(screen, QStringLiteral("document.querySelector('[data-act=\"menu:%1\"]').click(); true").arg(menu));
        QTRY_VERIFY(browserValue(screen, "Boolean(document.querySelector('#stage .menu.pop'))").toBool());
        missing << withoutHelp(screen, "#stage .menu.pop button", &count);
        browserValue(screen, QStringLiteral("document.querySelector('[data-act=\"menu:%1\"]').click(); true").arg(menu));
    }
    browserValue(screen, "document.querySelector('#list th').dispatchEvent(new MouseEvent('contextmenu', {bubbles: true})); true");
    missing << withoutHelp(screen, "#context-menu button", &count);
    missing.removeDuplicates();
    QVERIFY(count > 60);
    QVERIFY2(missing.isEmpty(), qPrintable(missing.join('\n')));

    // The text really reaches the status bar, and leaves it again.
    const auto hover = [&](const QString& selector) {
        browserValue(screen, QStringLiteral("document.querySelector('%1').dispatchEvent(new MouseEvent('mouseover', {bubbles: true})); true").arg(selector));
    };
    hover("[aria-label=\"Extract\"] svg");
    QTRY_COMPARE(window.statusBar()->currentMessage(), bs::helpText("extract"));
    hover("[data-recent]");
    QTRY_COMPARE(window.statusBar()->currentMessage(), "Open /tmp/old.zip");
    hover("#stage .ttl");
    QTRY_VERIFY(window.statusBar()->currentMessage().isEmpty());
}

void UiTests::everySettingsButtonHasHelp() {
    QSettings().setValue("preferences/prefs-extract-presets/builtin-0/extract-to", 4);
    QWidget parent;
    auto* view = openSettings(parent, "prefs-general");
    QVERIFY(view);
    QStringList missing;
    int count = 0;
    for (const auto* page : {"prefs-general", "prefs-save-presets", "prefs-extract-presets", "prefs-filtering", "prefs-archive-types",
                             "prefs-files", "prefs-passwords", "prefs-places", "prefs-finder", "prefs-advanced"}) {
        browserValue(view, QStringLiteral("location.hash = '%1'; true").arg(page));
        QTest::qWait(60);
        QCOMPARE(browserValue(view, "location.hash").toString(), QStringLiteral("#") + page);
        for (const auto& text : withoutHelp(view, "#stage button, #stage a, #stage select[aria-label$=\" actions\"], #stage select[aria-label=\"Right-click menu\"]", &count)) missing << page + (": " + text);
    }
    QSettings().remove("preferences/prefs-extract-presets");
    QVERIFY(count > 100);
    QVERIFY2(missing.isEmpty(), qPrintable(missing.join('\n')));
    auto* line = parent.findChild<QLabel*>("helpLine");
    QVERIFY(line);
    browserValue(view, "document.querySelector('.ptab a').dispatchEvent(new MouseEvent('mouseover', {bubbles: true})); true");
    QTRY_COMPARE(line->text(), bs::helpText("settings/tab"));
}

void UiTests::everyDialogButtonHasHelp() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("a.txt"), "a"));
    const auto path = temp.filePath("a.zip");
    QVERIFY(bs::createArchive(path.toStdString(), {temp.filePath("a.txt").toStdString()}, bs::ArchiveFormat::Zip));
    bs::MainWindow window;
    window.openArchive(path);
    QTRY_VERIFY(window.windowTitle().startsWith("a.zip"));
    QStringList missing;
    QSet<QString> seen;
    const auto inspect = [&](QDialog* dialog) {
        seen.insert(dialog->windowTitle());
        auto* line = dialog->findChild<QLabel*>("helpLine", Qt::FindDirectChildrenOnly);
        if (!line) missing << dialog->windowTitle() + " has no help line";
        for (auto* button : dialog->findChildren<QAbstractButton*>()) {
            if (qobject_cast<QCheckBox*>(button) || button->text().isEmpty()) continue;
            QEnterEvent enter(QPointF(2, 2), QPointF(2, 2), QPointF(2, 2));
            QApplication::sendEvent(button, &enter);
            if (!line || line->text().isEmpty()) missing << dialog->windowTitle() + " > " + button->text();
            QEvent leave(QEvent::Leave);
            QApplication::sendEvent(button, &leave);
            if (line && !line->text().isEmpty()) missing << dialog->windowTitle() + " keeps the help of " + button->text();
        }
    };
    const auto run = [&](const QString& title) {
        QAction* action = nullptr;
        for (auto* item : window.menuBar()->findChildren<QAction*>()) if (item->text().remove('&') == title && !item->menu()) action = item;
        for (auto* menu : window.menuBar()->findChildren<QMenu*>()) {
            for (auto* item : menu->actions()) if (item->text().remove('&') == title && !item->menu()) action = item;
        }
        if (!action) { missing << "no menu item " + title; return; }
        bool modal = false;
        QTimer::singleShot(0, &window, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            modal = true;
            inspect(dialog);
            dialog->reject();
        });
        action->trigger();
        QTest::qWait(20);
        if (modal) return;
        for (auto* dialog : window.findChildren<QDialog*>()) {
            if (!dialog->isVisible()) continue;
            inspect(dialog);
            dialog->close();
        }
        QTest::qWait(1);
    };
    for (const auto* title : {"New Archive…", "Extract…", "Archive Filters…", "Favorite Folders…", "File Checksums…",
                              "Show Work Queue", "Transcript", "Welcome…"}) run(QString::fromUtf8(title));
    QVERIFY2(missing.isEmpty(), qPrintable(missing.join('\n')));
    QVERIFY2(seen.size() >= 8, qPrintable(QStringList(seen.begin(), seen.end()).join(", ")));
}

void UiTests::helpKeepsOtherMessages() {
    QStatusBar bar;
    bool busy = true;
    bs::HelpLine help(&bar, [&busy] { return busy; }, nullptr);
    bar.showMessage("Extracting archive");
    help.show("One");
    help.show("Two");
    QCOMPARE(bar.currentMessage(), "Two");
    help.show({});
    QCOMPARE(bar.currentMessage(), "Extracting archive");
    // A message that arrives meanwhile stays when the pointer leaves.
    help.show("One");
    bar.showMessage("Archive saved");
    help.show({});
    QCOMPARE(bar.currentMessage(), "Archive saved");
    // A finished job must not come back.
    bar.showMessage("Extracting archive");
    help.show("One");
    bar.clearMessage();
    busy = false;
    help.show({});
    QCOMPARE(bar.currentMessage(), QString());
}

void UiTests::saveFieldsShowTheirText() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("a.txt"), "a"));
    bool checked = false;
    QTimer::singleShot(0, this, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        const QString password = "amber-lantern-orchard-river-4f9c21a07b";
        for (const auto* field : dialog->findChildren<QLineEdit*>()) {
            if (field->echoMode() != QLineEdit::Password) continue;
            if (field->width() > field->fontMetrics().horizontalAdvance(password) + 12) checked = true;
        }
        const auto* split = dialog->findChild<QSpinBox*>();
        checked = checked && split->width() >= split->fontMetrics().horizontalAdvance(split->specialValueText()) + 40;
        dialog->reject();
    });
    QSettings().setValue("more-options/create", true);
    bs::chooseSave(nullptr, {temp.filePath("a.txt")}, true, true, {});
    QSettings().remove("more-options/create");
    QVERIFY(checked);
}

void UiTests::helpPageIsComplete() {
    QFile file(":/bitsquash/help/index.html");
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto page = QString::fromUtf8(file.readAll());
    const auto all = [&page](const QString& pattern) {
        QStringList values;
        auto matches = QRegularExpression(pattern).globalMatch(page);
        while (matches.hasNext()) values << matches.next().captured(1);
        return values;
    };
    const auto ids = all("<article id=\"([^\"]+)\"");
    QCOMPARE(QSet<QString>(ids.begin(), ids.end()).size(), ids.size());
    for (const auto topic : bs::helpTopics) QVERIFY2(ids.contains(bs::helpTopicId(topic)), qPrintable(bs::helpTopicId(topic)));
    const auto links = all("href=\"([^\"]+)\"");
    QVERIFY(!links.isEmpty());
    for (const auto& link : links) QVERIFY2(link.startsWith('#') && ids.contains(link.mid(1)), qPrintable(link));
    const auto shots = all("data-shot=\"([^\"]+)\"");
    QVERIFY(!shots.isEmpty());
    for (const auto& shot : shots) {
        for (const auto* mode : {"light", "dark"}) {
            const auto name = QStringLiteral(":/bitsquash/help/images/%1-%2.png").arg(shot, mode);
            QVERIFY2(QFile::exists(name), qPrintable(name));
        }
    }
    QCOMPARE(QDir(":/bitsquash/help/images").entryList(QDir::Files).size(), 2 * shots.size());
}

void UiTests::helpButtonOpensItsTopic() {
    QDialog dialog;
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    bs::addHelpButton(buttons, bs::HelpTopic::ExtractFiles);
    buttons->button(QDialogButtonBox::Help)->click();
    auto* window = dialog.findChild<QDialog*>("bitSquashHelp");
    QVERIFY(window); // A child of the dialog, so that a modal dialog does not block it
    auto* view = window->findChild<QWebEngineView*>();
    const QString title = "document.querySelector('article:not([hidden]) h1')?.textContent";
    QTRY_COMPARE(browserValue(view, title).toString(), "Extract files");
    QTRY_VERIFY_WITH_TIMEOUT(browserValue(view, "document.fonts.check('700 20px Gabarito') && "
        "[...document.querySelectorAll('article:not([hidden]) img')].every(i => i.naturalWidth > 0)").toBool(), 15000);

    // The same window shows the next topic.
    bs::showHelp(&dialog, bs::HelpTopic::Passwords);
    QCOMPARE(dialog.findChildren<QDialog*>("bitSquashHelp").size(), 1);
    QTRY_COMPARE(browserValue(view, title).toString(), "Use passwords");

    const QString topics = "[...document.querySelectorAll('#rail a')].map(a => a.hash).join()";
    const auto search = [&](const QString& words) {
        browserValue(view, QStringLiteral("(() => { const s = document.querySelector('#search'); s.value = '%1'; "
                                          "s.dispatchEvent(new Event('input')); return 1; })()").arg(words));
        return browserValue(view, topics).toString();
    };
    QCOMPARE(search("garbled NAMES"), "#extract-files");
    QCOMPARE(search("xyzzy"), QString());
}

void UiTests::scrollsAndSearchesLargeListings() {
    bs::ArchiveScreen screen(nullptr);
    screen.resize(1000, 620);
    screen.show();
    QJsonArray rows;
    for (int index = 0; index < 950; ++index) {
        rows.append(QJsonObject{{"p", QStringLiteral("collection/item%1.txt").arg(index, 4, 10, QLatin1Char('0'))},
                                {"k", "File"}, {"m", ""}, {"s", 20}, {"c", 10}, {"r", 50}});
    }
    screen.setArchive({{"title", "Large listing"}, {"entries", rows}});
    const auto eval = [&screen](const QString& script) { return browserValue(&screen, script); };
    QTRY_VERIFY(eval("Boolean(document.querySelector('[data-act=\"tog:collection\"]'))").toBool());
    QVERIFY(eval("document.querySelector('[data-act=\"tog:collection\"]').click(); true").toBool());
    QTRY_VERIFY(eval("Boolean(document.querySelector('#list .virtual-archive-table'))").toBool());
    QCOMPARE(eval("document.querySelectorAll('#list tbody tr:not([data-spacer])').length").toInt(), 160);
    QVERIFY(!eval("Boolean(document.querySelector('[data-k=\"collection/item0949.txt\"]'))").toBool());

    QVERIFY(eval("const list = document.querySelector('#list'); list.scrollTop = list.scrollHeight; true").toBool());
    QTRY_VERIFY(eval("Boolean(document.querySelector('[data-k=\"collection/item0949.txt\"]'))").toBool());

    QVERIFY(eval("const field = document.querySelector('#q'); field.value = 'item0949';"
                 "field.dispatchEvent(new Event('input', {bubbles: true})); true").toBool());
    QCOMPARE(eval("document.querySelectorAll('#list tbody tr:not([data-spacer])').length").toInt(), 2);
    QVERIFY(eval("Boolean(document.querySelector('[data-k=\"collection/item0949.txt\"]'))").toBool());
}

void UiTests::finderSelectionPrefillsNewArchive() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto first = temp.filePath("first file.txt");
    const auto second = temp.filePath("folder");

    bs::MainWindow window;
    QStringList listed;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        const auto* files = dialog->findChild<QListWidget*>();
        if (files) {
            for (int row = 0; row < files->count(); ++row) listed << files->item(row)->text();
        }
        dialog->reject();
    });
    window.openWithAction("add-to-new", {first, second});
    QCOMPARE(listed, (QStringList{first, second}));
}

void UiTests::quitOnLastWindowSettingAppliesImmediately() {
    QWidget parent;
    bs::showPreferences(&parent, "prefs-general");
    auto* bridge = parent.findChild<bs::PreferencesBridge*>();
    QVERIFY(bridge);

    const bool previous = QApplication::quitOnLastWindowClosed();
    const QString key = "prefs-general/quit-when-the-last-window-closes";
    bridge->setValue(key, true);
    const bool quits = QApplication::quitOnLastWindowClosed();
    bridge->setValue(key, false);
    const bool staysOpen = !QApplication::quitOnLastWindowClosed();
    bridge->setValue(key, {});
    QApplication::setQuitOnLastWindowClosed(previous);

    QVERIFY(quits);
    QVERIFY(staysOpen);
}

void UiTests::archiveViewCommandsWork() {
    bs::ArchiveScreen screen;
    screen.resize(1100, 680);
    screen.show();
    const QJsonArray rows{
        QJsonObject{{"p", "docs/a.txt"}, {"k", "File"}, {"m", "Today"}, {"s", 2048}, {"c", 1024}, {"r", 50}},
        QJsonObject{{"p", "img.png"}, {"k", "File"}, {"m", "Today"}, {"s", 2048}, {"c", 1024}, {"r", 50}},
        QJsonObject{{"p", ".secret.txt"}, {"k", "File"}, {"m", "Today"}, {"s", 1}, {"c", 1}, {"r", 100}},
        QJsonObject{{"p", "Tool.app/Contents/Info.plist"}, {"k", "File"}, {"m", "Today"}, {"s", 10}, {"c", 5}, {"r", 50}},
        QJsonObject{{"p", "big.bin"}, {"k", "File"}, {"m", "Today"}, {"s", 2048}, {"c", 1024}, {"r", 50}},
    };
    screen.setArchive({
        {"title", "Kitchen.zip"}, {"modified", true}, {"editable", true},
        {"details", QJsonObject{{"Where", "/tmp"}, {"Format", "ZIP"}, {"Items", "5 files, 2 folders"},
            {"Size", "8 KB"}, {"Packed", "4 KB"}, {"Ratio", "50%"}, {"Encrypted", "No"}, {"Created", "Today"}}},
        {"entries", rows},
        {"recent", QJsonArray{"/tmp/one.zip", "/tmp/two.zip"}},
    });
    screen.setFavorites({QJsonObject{{"name", "Shelf"}, {"path", "/tmp/shelf"}, {"count", 1},
                                     {"files", QJsonArray{"/tmp/shelf/one.zip"}}}});
    const auto eval = [&screen](const QString& script) { return browserValue(&screen, script); };
    const auto has = [&eval](const QString& selector) {
        return eval(QStringLiteral("Boolean(document.querySelector('%1'))").arg(selector)).toBool();
    };
    QTRY_VERIFY(has("#list tr[data-act=\"sel:big.bin\"]"));
    QVERIFY(has("#stage .side"));
    QVERIFY(has("#stage .insp"));
    QCOMPARE(eval("document.querySelector('#stage .ttl small')?.textContent").toString(), "Edited");

    // Actual saves clear the modified marker.
    screen.viewCommand("saved");
    QTRY_VERIFY(!has("#stage .ttl small"));

    // Hidden files, the path bar and the four view switches.
    QVERIFY(!has("#list [data-act=\"sel:.secret.txt\"]"));
    screen.viewCommand("hidden=true");
    QTRY_VERIFY(has("#list [data-act=\"sel:.secret.txt\"]"));
    screen.viewCommand("hidden=false");
    QTRY_VERIFY(!has("#list [data-act=\"sel:.secret.txt\"]"));

    QVERIFY(!eval("document.querySelector('#stage .path').hidden").toBool());
    screen.viewCommand("path-bar=false");
    QTRY_VERIFY(eval("document.querySelector('#stage .path').hidden").toBool());
    screen.viewCommand("path-bar=true");
    QTRY_VERIFY(!eval("document.querySelector('#stage .path').hidden").toBool());

    const auto zoom = [&eval] { return eval("parseFloat(document.body.style.zoom) || 1").toDouble(); };
    screen.viewCommand("zoom-in");
    QTRY_VERIFY(zoom() > 1.05);
    screen.viewCommand("zoom-out");
    QTRY_VERIFY(std::abs(zoom() - 1.0) < 0.01);

    // Collecting shows in the title.
    screen.viewCommand("collect=true");
    QTRY_VERIFY(eval("document.querySelector('#stage .ttl small')?.textContent === 'Adding copied files'").toBool());
    screen.viewCommand("collect=false");
    QTRY_VERIFY(!has("#stage .ttl small"));

    // Sidebar and inspector toggles remove and restore their panes.
    screen.viewCommand("sidebar");
    QTRY_VERIFY(!has("#stage .side"));
    screen.viewCommand("sidebar");
    QTRY_VERIFY(has("#stage .side"));
    screen.viewCommand("inspector");
    QTRY_VERIFY(!has("#stage .insp"));
    screen.viewCommand("inspector");
    QTRY_VERIFY(has("#stage .insp"));

    // Search focuses the field and Select All highlights every row.
    screen.viewCommand("search");
    QTRY_VERIFY(eval("document.activeElement?.id === 'q'").toBool());
    screen.viewCommand("select-all");
    QTRY_VERIFY(eval("document.querySelectorAll('#list tr.on').length === document.querySelectorAll('#list tr[data-act^=\"sel:\"]').length && "
                     "document.querySelectorAll('#list tr.on').length > 0").toBool());

    // Keyboard pane navigation visits the neighboring panes.
    eval("document.querySelector('[data-act=\"menu:extract\"]').focus(); true");
    screen.viewCommand("next-pane");
    QTRY_VERIFY(eval("Boolean(document.activeElement?.closest('.side'))").toBool());
    screen.viewCommand("previous-pane");
    QTRY_VERIFY(eval("Boolean(document.activeElement?.closest('.tb'))").toBool());

    // Decimal and binary size labels.
    const auto sizeText = [&eval] {
        return eval("document.querySelector('#list tr[data-act=\"sel:big.bin\"]').children[2].textContent").toString();
    };
    QTRY_COMPARE(sizeText(), QStringLiteral("2 KB"));
    screen.viewCommand("binary-sizes=true");
    QTRY_COMPARE(sizeText(), QStringLiteral("2.0 KiB"));
    screen.viewCommand("binary-sizes=false");
    QTRY_COMPARE(sizeText(), QStringLiteral("2 KB"));

    // Flat view without folders, then with them, and back to the outline.
    eval("location.hash = 'flat-list'; true");
    QTRY_VERIFY(eval("document.querySelector('#list tr[data-act=\"sel:docs/a.txt\"]')?.textContent.includes('docs / a.txt') || false").toBool());
    QVERIFY(!has("#list tr[data-act=\"sel:docs\"]"));
    screen.viewCommand("flat-folders=true");
    QTRY_VERIFY(has("#list tr[data-act=\"sel:docs\"]"));
    screen.viewCommand("flat-folders=false");
    QTRY_VERIFY(!has("#list tr[data-act=\"sel:docs\"]"));
    eval("location.hash = 'main-window'; true");
    QTRY_VERIFY(has("#list tr[data-act=\"sel:docs\"]") && !has("#list tr[data-act=\"sel:docs/a.txt\"]"));

    // Packages stay closed until they may be opened like folders.
    screen.viewCommand("packages=true");
    QTRY_VERIFY(has("[data-act=\"tog:Tool.app\"]"));
    screen.viewCommand("packages=false");
    QTRY_VERIFY(!has("[data-act=\"tog:Tool.app\"]"));
    QVERIFY(!has("#list [data-act=\"sel:Tool.app/Contents/Info.plist\"]"));
    screen.viewCommand("packages=true");
    QTRY_VERIFY(has("[data-act=\"tog:Tool.app\"]"));

    // Initial view choices come from the saved settings.
    QSettings settings;
    settings.setValue("hidden", true);
    settings.setValue("path-bar", false);
    settings.setValue("flat-folders", true);
    settings.setValue("preferences/prefs-files/open-packages-like-folders", false);
    settings.setValue("preferences/prefs-advanced/show-sizes-in-kib-mib-and-gib", true);
    {
        bs::ArchiveScreen presetScreen;
        presetScreen.show();
        presetScreen.setArchive({{"title", "Preset.zip"}, {"entries", rows}});
        const auto presetEval = [&presetScreen](const QString& script) { return browserValue(&presetScreen, script); };
        const auto presetHas = [&presetEval](const QString& selector) {
            return presetEval(QStringLiteral("Boolean(document.querySelector('%1'))").arg(selector)).toBool();
        };
        QTRY_VERIFY(presetHas("#list tr[data-act=\"sel:big.bin\"]"));
        QVERIFY(presetHas("#list [data-act=\"sel:.secret.txt\"]"));
        QVERIFY(presetEval("document.querySelector('#stage .path').hidden").toBool());
        QVERIFY(!presetHas("[data-act=\"tog:Tool.app\"]"));
        QCOMPARE(presetEval("document.querySelector('#list tr[data-act=\"sel:big.bin\"]').children[2].textContent").toString(), QStringLiteral("2.0 KiB"));
        presetEval("location.hash = 'flat-list'; true");
        QTRY_VERIFY(presetEval("Boolean(document.querySelector('#list tr[data-act=\"sel:docs\"]'))").toBool());
    }
    settings.remove("hidden");
    settings.remove("path-bar");
    settings.remove("flat-folders");
    settings.remove("preferences/prefs-files");
    settings.remove("preferences/prefs-advanced/show-sizes-in-kib-mib-and-gib");
}

void UiTests::archivePageActionsRouteCorrectly() {
    bs::ArchiveScreen screen;
    screen.resize(1100, 680);
    screen.show();
    const QJsonArray rows{
        QJsonObject{{"p", "docs/a.txt"}, {"k", "File"}, {"m", "Today"}, {"s", 20}, {"c", 10}, {"r", 50}},
        QJsonObject{{"p", "pics/x.txt"}, {"k", "File"}, {"m", "Today"}, {"s", 20}, {"c", 10}, {"r", 50}},
        QJsonObject{{"p", "b.txt"}, {"k", "File"}, {"m", "Today"}, {"s", 20}, {"c", 10}, {"r", 50}},
        QJsonObject{{"p", "Tool.app/Contents/Info.plist"}, {"k", "File"}, {"m", "Today"}, {"s", 20}, {"c", 10}, {"r", 50}},
    };
    screen.setArchive({
        {"title", "Actions.zip"}, {"editable", true},
        {"details", QJsonObject{{"Where", "/tmp"}, {"Format", "ZIP"}, {"Items", "4 files"}, {"Size", "80 B"},
            {"Packed", "40 B"}, {"Ratio", "50%"}, {"Encrypted", "No"}, {"Created", "Today"}}},
        {"entries", rows},
        {"recent", QJsonArray{"/tmp/recent.zip"}},
    });
    const auto eval = [&screen](const QString& script) { return browserValue(&screen, script); };
    const auto has = [&eval](const QString& selector) {
        return eval(QStringLiteral("Boolean(document.querySelector('%1'))").arg(selector)).toBool();
    };
    QTRY_VERIFY(has("#list [data-act=\"sel:b.txt\"]"));
    screen.setFavorites({QJsonObject{{"name", "Shelf"}, {"path", "/tmp/shelf"}, {"count", 1},
                                     {"files", QJsonArray{"/tmp/shelf/one.zip"}}}});
    QTRY_VERIFY(has("[data-favorite-folder=\"0\"]"));
    QVERIFY(eval("document.querySelector('[data-act=\"tog:docs\"]').click(); true").toBool());
    QTRY_VERIFY(has("#list [data-act=\"sel:docs/a.txt\"]"));
    QSignalSpy actions(&screen, &bs::ArchiveScreen::archiveAction);

    // Row click, modifier click, favorites, recents and search all reach the app.
    eval("document.querySelector('#list tr[data-act=\"sel:b.txt\"] button.nm').click(); true");
    QCOMPARE(takeAction(actions, "select"), QStringLiteral("b.txt"));

    eval("document.querySelector('#list tr[data-act=\"sel:docs/a.txt\"]').dispatchEvent("
         "new MouseEvent('click', {bubbles: true, cancelable: true, metaKey: true})); true");
    QTRY_VERIFY(!actions.isEmpty());
    {
        const auto args = actions.takeFirst();
        QCOMPARE(args.at(0).toString(), QStringLiteral("select-many"));
        const auto paths = QJsonDocument::fromJson(args.at(1).toString().toUtf8()).array();
        QStringList names;
        for (const auto& path : paths) names << path.toString();
        names.sort();
        QCOMPARE(names, (QStringList{"b.txt", "docs/a.txt"}));
    }

    eval("document.querySelector('[data-favorite-folder=\"0\"]').click(); true");
    QTRY_VERIFY(has("[data-favorite-file=\"0:0\"]"));
    eval("document.querySelector('[data-favorite-file=\"0:0\"]').click(); true");
    QCOMPARE(takeAction(actions, "favorite"), QStringLiteral("/tmp/shelf/one.zip"));
    eval("document.querySelector('[data-recent=\"0\"]').click(); true");
    QCOMPARE(takeAction(actions, "recent"), QStringLiteral("/tmp/recent.zip"));

    eval("(() => { const field = document.querySelector('#q'); field.value = 'b.'; field.dispatchEvent(new Event('input', {bubbles: true})); return true; })()");
    QCOMPARE(takeAction(actions, "search-query"), QStringLiteral("b."));
    QTRY_VERIFY(!has("#list [data-act=\"sel:docs/a.txt\"]"));
    eval("(() => { const field = document.querySelector('#q'); field.value = ''; field.dispatchEvent(new Event('input', {bubbles: true})); return true; })()");
    QCOMPARE(takeAction(actions, "search-query"), QString());
    QTRY_VERIFY(has("#list [data-act=\"sel:docs/a.txt\"]"));

    // Toolbar buttons and toolbar menus.
    QVERIFY(!has("[data-act=\"command:save\"]")); // Only shown while there is something to save
    for (const auto& [selector, name] : {std::pair{"[aria-label=\"Open Archive\"]", "open"},
                                         std::pair{"[aria-label=\"New Archive\"]", "new"},
                                         std::pair{"[aria-label=\"Add files\"]", "add-files"},
                                         std::pair{"[aria-label=\"Extract\"]", "extract"},
                                         std::pair{"[aria-label=\"Delete\"]", "delete"},
                                         std::pair{"[aria-label=\"Sidebar\"]", "sidebar"},
                                         std::pair{"[aria-label=\"Info and preview\"]", "inspector"}}) {
        QVERIFY2(eval(QStringLiteral("(() => { const b = document.querySelector('%1'); b.click(); return true; })()").arg(selector)).toBool(), selector);
        QCOMPARE(takeAction(actions, name), QString());
    }
    eval("document.querySelector('[data-act=\"menu:extract\"]').click(); true");
    QTRY_VERIFY(has("#stage .menu.pop [data-act=\"command:extract-desktop\"]"));
    eval("document.querySelector('#stage .menu.pop [data-act=\"command:extract-desktop\"]').click(); true");
    QCOMPARE(takeAction(actions, "extract-desktop"), QString());
    eval("document.querySelector('[data-act=\"menu:view\"]').click(); true");
    QTRY_VERIFY(has("#stage .menu.pop [data-act=\"view:flat\"]"));
    eval("document.querySelector('#stage .menu.pop [data-act=\"view:flat\"]').click(); true");
    QTRY_VERIFY(eval("location.hash === '#flat-list'").toBool());
    QTRY_VERIFY(!has("#stage .menu.pop"));
    eval("location.hash = 'main-window'; true");
    QTRY_VERIFY(has("#list tr[data-act=\"sel:docs\"]"));

    // A right-click selects the row, unless it is part of the selection, and offers the usual commands.
    const auto rightClick = [&eval](const QString& selector) {
        eval(QStringLiteral("document.querySelector('%1').dispatchEvent(new MouseEvent('contextmenu', {bubbles: true, cancelable: true, clientX: 40, clientY: 40})); true").arg(selector));
    };
    rightClick("#list tr[data-act=\"sel:pics\"]");
    QCOMPARE(takeAction(actions, "select-many"), QStringLiteral("[\"pics\"]"));
    QVERIFY(has("#list tr.on[data-act=\"sel:pics\"]"));
    QVERIFY(has("#context-menu [data-act=\"command:rename-entry\"]"));
    eval("document.querySelector('#context-menu [data-act=\"command:extract\"]').click(); true");
    QCOMPARE(takeAction(actions, "extract"), QString());
    QVERIFY(!has("#context-menu"));
    rightClick("#list tr[data-act=\"sel:pics\"]");
    QVERIFY(has("#context-menu"));
    QVERIFY(actions.isEmpty());

    // Recent archives can leave the list one by one or all at once.
    rightClick("[data-recent=\"0\"]");
    QVERIFY(has("#context-menu [data-act=\"command:recent-clear\"]"));
    eval("document.querySelector('#context-menu [data-act=\"recent-remove:0\"]').click(); true");
    QCOMPARE(takeAction(actions, "recent-remove"), QStringLiteral("/tmp/recent.zip"));
    QVERIFY(!has("#context-menu"));
    screen.setRecent({});
    QTRY_VERIFY(!has("[data-recent]"));

    // Double-click opens folders, activates files and reports packages.
    eval("document.querySelector('#list tr[data-act=\"sel:pics\"]').dispatchEvent(new MouseEvent('dblclick', {bubbles: true, cancelable: true})); true");
    QTRY_VERIFY(has("#list [data-act=\"sel:pics/x.txt\"]"));
    QVERIFY(actions.isEmpty());
    eval("document.querySelector('#list tr[data-act=\"sel:b.txt\"]').dispatchEvent(new MouseEvent('dblclick', {bubbles: true, cancelable: true})); true");
    QCOMPARE(takeAction(actions, "activate-entry"), QStringLiteral("b.txt"));
    screen.viewCommand("packages=false");
    QTRY_VERIFY(!has("[data-act=\"tog:Tool.app\"]"));
    eval("document.querySelector('#list tr[data-act=\"sel:Tool.app\"]').dispatchEvent(new MouseEvent('dblclick', {bubbles: true, cancelable: true})); true");
    QCOMPARE(takeAction(actions, "package"), QStringLiteral("Tool.app"));
    screen.viewCommand("packages=true");

    // Dragging starts an extract; Return requests a rename while editable.
    eval("document.querySelector('#list tr[data-act=\"sel:b.txt\"]').dispatchEvent(new Event('dragstart', {bubbles: true, cancelable: true})); true");
    QCOMPARE(takeAction(actions, "drag-entry"), QStringLiteral("b.txt"));
    eval("document.querySelector('#list tr[data-act=\"sel:b.txt\"] button.nm').click(); true");
    QCOMPARE(takeAction(actions, "select"), QStringLiteral("b.txt"));
    eval("document.querySelector('#list tr[data-act=\"sel:b.txt\"] button.nm').dispatchEvent("
         "new KeyboardEvent('keydown', {key: 'Enter', bubbles: true, cancelable: true})); true");
    QCOMPARE(takeAction(actions, "rename-entry"), QStringLiteral("b.txt"));

    // Column headers toggle one column at a time from their context menu.
    eval("document.querySelector('#list thead th').dispatchEvent(new MouseEvent('contextmenu', {bubbles: true, cancelable: true})); true");
    QTRY_VERIFY(has("#context-menu [data-act=\"column:1\"]"));
    eval("document.querySelector('#context-menu [data-act=\"column:1\"]').click(); true");
    QTRY_VERIFY(!has("#context-menu"));
    QTRY_VERIFY(eval("document.querySelector('#list tbody tr:not([data-spacer]) td:nth-child(2)').hidden").toBool());
    QCOMPARE(takeAction(actions, "columns"), QStringLiteral("3,4,1"));
}

void UiTests::preferencesBridgeValidatesAndRoutes() {
    QWidget parent;
    bs::showPreferences(&parent, "prefs-general");
    auto* view = parent.findChild<QWebEngineView*>();
    QVERIFY(view);
    QTRY_VERIFY(browserValue(view, "Boolean(document.querySelector('[data-preference-key]'))").toBool());
    auto* bridge = parent.findChild<bs::PreferencesBridge*>();
    QVERIFY(bridge);
    QSignalSpy changed(bridge, &bs::PreferencesBridge::changed);
    QSignalSpy requested(bridge, &bs::PreferencesBridge::requested);

    // Only preference keys are written, and an empty value removes the key.
    bridge->setValue("../outside", 1);
    bridge->setValue("prefs-general", 1);
    bridge->setValue("prefs-general/bad key", 1);
    bridge->setValue("other/key", 1);
    QVERIFY(changed.isEmpty());
    bridge->setValue("prefs-general/bridge-test", 7);
    QCOMPARE(QSettings().value("preferences/prefs-general/bridge-test").toInt(), 7);
    QCOMPARE(changed.size(), 1);
    QCOMPARE(changed.takeFirst().at(0).toString(), QStringLiteral("prefs-general/bridge-test"));
    bridge->setValue("prefs-general/bridge-test", QVariant());
    QVERIFY(!QSettings().contains("preferences/prefs-general/bridge-test"));
    QCOMPARE(changed.size(), 1);
    QCOMPARE(changed.takeFirst().at(0).toString(), QStringLiteral("prefs-general/bridge-test"));

    // Actions only run when they are on the whitelist.
    const QStringList allowed{"archive-types", "vault", "lock-vault", "change-vault-password", "reset-vault",
                              "filters", "extensions", "favorites", "file-rules", "places-reset",
                              "install-cli", "remove-cli", "support-folder", "settings-file"};
    for (const auto& action : allowed) {
        bridge->runAction(action);
        QCOMPARE(requested.size(), 1);
        QCOMPARE(requested.takeFirst().at(0).toString(), action);
    }
    for (const auto* action : {"", "settings", "quit", "help", "../favorites"}) {
        bridge->runAction(QString::fromLatin1(action));
        QVERIFY(requested.isEmpty());
    }

    // Opening Settings again reuses its window and navigates to the page.
    auto* dialog = parent.findChild<QDialog*>("bitSquashPreferences");
    QVERIFY(dialog);
    bs::showPreferences(&parent, "prefs-places");
    QCOMPARE(parent.findChildren<QDialog*>("bitSquashPreferences").size(), 1);
    QTRY_COMPARE(view->url().fragment(), QStringLiteral("prefs-places"));
}

void UiTests::settingsButtonsOpenTheirWindow() {
    QWidget parent;
    auto* view = openSettings(parent, "prefs-general");
    QVERIFY(view);
    auto* bridge = parent.findChild<bs::PreferencesBridge*>();
    QVERIFY(bridge);
    QSignalSpy requested(bridge, &bs::PreferencesBridge::requested);
    const std::vector<std::array<QString, 3>> buttons{
        {"prefs-archive-types", "Choose Default Archive Types…", "archive-types"},
        {"prefs-files", "Edit Double-click Rules…", "file-rules"},
        {"prefs-places", "Edit Favorite Folders…", "favorites"},
        {"prefs-filtering", "+", "filters"},
        {"prefs-filtering", "−", "filters"},
        {"prefs-filtering", "Edit…", "filters"},
        {"prefs-passwords", "Lock vault", "lock-vault"},
        {"prefs-passwords", "Change master password…", "change-vault-password"},
    };
    for (const auto& [page, text, action] : buttons) {
        browserValue(view, QStringLiteral("location.hash = '%1'; true").arg(page));
        // The macros can run their expression more than once, so the click stays outside them.
        const auto button = QStringLiteral("(location.hash === '#%1' ? [...document.querySelectorAll('#stage button')] : [])"
            ".find(b => (b.getAttribute('aria-label') || b.textContent.trim()) === '%2')").arg(page, text);
        QTRY_VERIFY2(browserValue(view, "Boolean(" + button + ")").toBool(), qPrintable(page + ": " + text));
        browserValue(view, button + ".click(); true");
        QTRY_COMPARE(requested.size(), 1);
        QCOMPARE(requested.takeFirst().at(0).toString(), action);
    }
}

void UiTests::preferencesControlsWork() {
    QSettings settings;
    settings.remove("preferences/prefs-save-presets");
    settings.remove("preferences/prefs-passwords");
    settings.remove("preferences/prefs-places");
    settings.remove("preferences/preset-library");
    QWidget parent;
    auto* view = openSettings(parent, "prefs-save-presets");
    QVERIFY(view);
    auto* bridge = parent.findChild<bs::PreferencesBridge*>();
    QVERIFY(bridge);
    QSignalSpy requested(bridge, &bs::PreferencesBridge::requested);
    QTRY_VERIFY(browserValue(view, "window.confirm = () => true; Boolean(document.querySelector('[data-preference-key$=\"/name\"]'))").toBool());
    const auto eval = [view](const QString& script) { return browserValue(view, script); };
    const auto presetRecords = [] { return QSettings().value("preferences/preset-library/prefs-save-presets").toList(); };

    // Adding a preset creates a named, selected row.
    QTRY_COMPARE(eval("document.querySelectorAll('#stage .lst button').length").toInt(), 5);
    QVERIFY(eval("[...document.querySelectorAll('#stage button.b')].find(b => b.textContent.trim() === '+').click(); true").toBool());
    QTRY_COMPARE(eval("document.querySelectorAll('#stage .lst button').length").toInt(), 6);
    auto records = presetRecords();
    QCOMPARE(records.size(), 6);
    const auto id = records.constLast().toMap().value("id").toString();
    QVERIFY(id.startsWith("custom-"));
    QCOMPARE(QSettings().value("preferences/prefs-save-presets/" + id + "/name").toString(), QStringLiteral("New preset"));

    // Renaming updates the selected row and publishes the new preset list.
    const auto nameField = QStringLiteral("[data-preference-key=\"prefs-save-presets/%1/name\"]").arg(id);
    QTRY_VERIFY(eval(QStringLiteral("Boolean(document.querySelector('%1'))").arg(nameField)).toBool());
    eval(QStringLiteral("(() => { const f = document.querySelector('%1'); f.value = 'My preset'; f.dispatchEvent(new Event('change', {bubbles: true})); return true; })()").arg(nameField));
    QTRY_COMPARE(QSettings().value("preferences/prefs-save-presets/" + id + "/name").toString(), QStringLiteral("My preset"));
    QTRY_COMPARE(eval("document.querySelector('#stage .lst button.on')?.firstChild?.textContent").toString(), QStringLiteral("My preset"));
    QTRY_VERIFY(QSettings().value("extensions/save-presets").toStringList().contains(id + "|My preset"));

    // Blank names are refused and the previous name returns.
    eval(QStringLiteral("(() => { const f = document.querySelector('%1'); f.value = '   '; f.dispatchEvent(new Event('change', {bubbles: true})); return true; })()").arg(nameField));
    QTRY_COMPARE(eval(QStringLiteral("document.querySelector('%1').value").arg(nameField)).toString(), QStringLiteral("My preset"));
    QCOMPARE(QSettings().value("preferences/prefs-save-presets/" + id + "/name").toString(), QStringLiteral("My preset"));

    // Making it the default updates the saved choice and the row badge.
    const auto defaultField = QStringLiteral("[data-preference-key=\"prefs-save-presets/%1/use-as-default\"]").arg(id);
    QTRY_VERIFY(eval(QStringLiteral("Boolean(document.querySelector('%1'))").arg(defaultField)).toBool());
    eval(QStringLiteral("(() => { const f = document.querySelector('%1'); f.checked = true; f.dispatchEvent(new Event('change', {bubbles: true})); return true; })()").arg(defaultField));
    QTRY_COMPARE(QSettings().value("preferences/preset-library/prefs-save-presets-default").toString(), id);
    QTRY_VERIFY(eval("document.querySelector('#stage .lst button.on')?.textContent.includes('default') || false").toBool());

    // Duplicating copies the name and notes, then the copy can be removed.
    const auto choosePresetAction = [&eval](const QString& text) {
        eval(QStringLiteral("(() => { const s = document.querySelector('select[aria-label=\"Preset actions\"]'); s.value = '%1'; "
                            "s.dispatchEvent(new Event('change', {bubbles: true})); return true; })()").arg(text));
    };
    choosePresetAction("Duplicate");
    QTRY_COMPARE(presetRecords().size(), 7);
    records = presetRecords();
    const auto copyId = records.constLast().toMap().value("id").toString();
    QVERIFY(copyId.startsWith("custom-") && copyId != id);
    QCOMPARE(QSettings().value("preferences/prefs-save-presets/" + copyId + "/name").toString(), QStringLiteral("My preset copy"));
    QTRY_COMPARE(eval("document.querySelectorAll('#stage .lst button').length").toInt(), 7);
    QVERIFY(eval("[...document.querySelectorAll('#stage button.b')].find(b => b.textContent.trim() === '−').click(); true").toBool());
    QTRY_COMPARE(presetRecords().size(), 6);
    QTRY_COMPARE(eval("document.querySelectorAll('#stage .lst button').length").toInt(), 6);
    QCOMPARE(QSettings().value("preferences/preset-library/prefs-save-presets-default").toString(), id);

    // Restoring brings back the five built-in presets and forgets the custom ones.
    choosePresetAction("Restore built-in presets");
    QTRY_COMPARE(presetRecords().size(), 5);
    QTRY_COMPARE(eval("document.querySelectorAll('#stage .lst button').length").toInt(), 5);
    QCOMPARE(QSettings().value("preferences/preset-library/prefs-save-presets-default").toString(), QStringLiteral("builtin-0"));
    QTRY_VERIFY2(!QSettings().contains("preferences/prefs-save-presets/" + id + "/name"),
                 qPrintable(QSettings().allKeys().filter("prefs-save-presets").join(", ")));
    QTRY_COMPARE(QSettings().value("extensions/save-presets").toStringList().size(), 5);

    // Password actions reset their menu and route the chosen entry.
    eval("location.hash = 'prefs-passwords'; true");
    QTRY_VERIFY(eval("Boolean(document.querySelector('select[aria-label=\"Password actions\"]'))").toBool());
    QCOMPARE(eval("[...document.querySelectorAll('select[aria-label=\"Password actions\"] option')].map(o => o.textContent).join('|')").toString(),
             QStringLiteral("Actions|Manage saved passwords…|Reset vault…"));
    const auto pickPasswordAction = [&eval](int index) {
        return eval(QStringLiteral("(() => { const s = document.querySelector('select[aria-label=\"Password actions\"]'); s.selectedIndex = %1; "
                                   "s.dispatchEvent(new Event('change', {bubbles: true})); return s.selectedIndex; })()").arg(index)).toInt();
    };
    QCOMPARE(pickPasswordAction(1), 0);
    QTRY_COMPARE(requested.size(), 1);
    QCOMPARE(requested.takeFirst().at(0).toString(), QStringLiteral("vault"));
    QCOMPARE(pickPasswordAction(2), 0);
    QTRY_COMPARE(requested.size(), 1);
    QCOMPARE(requested.takeFirst().at(0).toString(), QStringLiteral("reset-vault"));
    QVERIFY(eval("document.querySelector('[aria-label=\"Lock vault\"]').click(); true").toBool());
    QTRY_COMPARE(requested.size(), 1);
    QCOMPARE(requested.takeFirst().at(0).toString(), QStringLiteral("lock-vault"));
    QVERIFY(eval("[...document.querySelectorAll('#stage button.b')].find(b => b.textContent.trim() === 'Change master password…').click(); true").toBool());
    QTRY_COMPARE(requested.size(), 1);
    QCOMPARE(requested.takeFirst().at(0).toString(), QStringLiteral("change-vault-password"));
    QVERIFY2(eval("document.querySelector('[data-preference-key$=\"/when-bitsquash-quits\"]')?.disabled === true && "
                 "document.querySelector('[data-preference-key$=\"/when-bitsquash-quits\"]')?.checked === true && "
                 "document.querySelector('[data-preference-key$=\"/when-the-mac-sleeps-or-restarts\"]')?.disabled === true").toBool(),
             qPrintable(eval("[...document.querySelectorAll('[data-preference-key]')].map(f => f.dataset.preferenceKey).join(', ')").toString()));

    // Restoring Places clears its own settings and asks the window to reset the rest.
    bridge->setValue("prefs-places/offer-the-trash-in-the-move-menu", false);
    bridge->setValue("prefs-places/dummy", 1);
    eval("location.hash = 'prefs-places'; true");
    const auto trashKey = "preferences/prefs-places/offer-the-trash-in-the-move-menu";
    QTRY_VERIFY(eval("document.querySelector('[data-preference-key=\"prefs-places/offer-the-trash-in-the-move-menu\"]')?.checked === false").toBool());
    requested.clear();
    QVERIFY(eval("[...document.querySelectorAll('#stage button.b')].find(b => b.textContent.trim() === 'Restore defaults').click(); true").toBool());
    QTRY_COMPARE(requested.size(), 1);
    QCOMPARE(requested.takeFirst().at(0).toString(), QStringLiteral("places-reset"));
    QTRY_VERIFY(!QSettings().contains(trashKey));
    QTRY_VERIFY(!QSettings().contains("preferences/prefs-places/dummy"));
    QTRY_VERIFY(eval("document.querySelector('[data-preference-key=\"prefs-places/offer-the-trash-in-the-move-menu\"]')?.checked === true").toBool());

    settings.remove("preferences/prefs-save-presets");
    settings.remove("preferences/prefs-passwords");
    settings.remove("preferences/prefs-places");
    settings.remove("preferences/prefs-archive-types");
    settings.remove("preferences/preset-library");
    bs::publishPresets();
}

void UiTests::settingsChangesReachMainWindow() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("big.bin"), QByteArray(2048, 'x')));
    QVERIFY(writeText(temp.filePath("Tool.app/Contents/Info.plist"), "plist"));
    const auto path = temp.filePath("settings.zip");
    QVERIFY(bs::createArchive(path.toStdString(), {temp.filePath("big.bin").toStdString(),
        temp.filePath("Tool.app").toStdString()}, bs::ArchiveFormat::Zip));
    bs::MainWindow window;
    window.show();
    window.openArchive(path);
    auto* screen = window.findChild<bs::ArchiveScreen*>();
    QVERIFY(screen);
    const auto eval = [screen](const QString& script) { return browserValue(screen, script); };
    const auto has = [&eval](const QString& selector) {
        return eval(QStringLiteral("Boolean(document.querySelector('%1'))").arg(selector)).toBool();
    };
    QTRY_VERIFY_WITH_TIMEOUT(has("#list tr[data-act=\"sel:big.bin\"]"), 5000);
    auto* settingsAction = findMenuAction(window, "Settings…");
    QVERIFY(settingsAction);
    settingsAction->trigger();
    auto* bridge = window.findChild<bs::PreferencesBridge*>();
    QVERIFY(bridge);

    // Packages and binary sizes change the open archive at once.
    bridge->setValue("prefs-files/open-packages-like-folders", false);
    QTRY_VERIFY(!has("[data-act=\"tog:Tool.app\"]"));
    bridge->setValue("prefs-files/open-packages-like-folders", true);
    QTRY_VERIFY(has("[data-act=\"tog:Tool.app\"]"));

    const auto sizeText = [&eval] {
        return eval("document.querySelector('#list tr[data-act=\"sel:big.bin\"]').children[2].textContent").toString();
    };
    bridge->setValue("prefs-advanced/show-sizes-in-kib-mib-and-gib", true);
    QTRY_COMPARE(sizeText(), QStringLiteral("2.0 KiB"));
    bridge->setValue("prefs-advanced/show-sizes-in-kib-mib-and-gib", false);
    QTRY_COMPARE(sizeText(), QStringLiteral("2 KB"));

    // Restore defaults on Places resets favorites and the Places preferences.
    QSettings settings;
    settings.setValue("favoriteFolders", QStringList{"/tmp/favorite"});
    settings.setValue("favoriteFolderVisibility", QVariantMap{{"/tmp/favorite", 7}});
    settings.setValue("preferences/prefs-places/offer-the-trash-in-the-move-menu", false);
    bridge->runAction("places-reset");
    QTRY_VERIFY(!settings.contains("favoriteFolders"));
    QTRY_VERIFY(!settings.contains("favoriteFolderVisibility"));
    QTRY_VERIFY(!settings.contains("preferences/prefs-places"));

    settings.remove("preferences/prefs-files/open-packages-like-folders");
    settings.remove("preferences/prefs-advanced/show-sizes-in-kib-mib-and-gib");
}

void UiTests::mainWindowViewMenuReachesPage() {
    QTemporaryDir temp;
    QVERIFY(writeText(temp.filePath("docs/a.txt"), "a"));
    QVERIFY(writeText(temp.filePath(".hidden.txt"), "hidden"));
    const auto path = temp.filePath("views.zip");
    QVERIFY(bs::createArchive(path.toStdString(), {temp.filePath("docs").toStdString(), temp.filePath(".hidden.txt").toStdString()},
                              bs::ArchiveFormat::Zip));
    QSettings settings;
    const QStringList keys{"hidden", "path-bar", "flat-folders"};
    for (const auto& key : keys) settings.remove(key);
    bs::MainWindow window;
    window.show();
    window.openArchive(path);
    auto* screen = window.findChild<bs::ArchiveScreen*>();
    QVERIFY(screen);
    const auto eval = [screen](const QString& script) { return browserValue(screen, script); };
    const auto has = [&eval](const QString& selector) {
        return eval(QStringLiteral("Boolean(document.querySelector('%1'))").arg(selector)).toBool();
    };
    QTRY_VERIFY_WITH_TIMEOUT(has("#list tr[data-act=\"sel:docs\"]"), 5000);
    const auto trigger = [&window](const QString& title) {
        auto* action = findMenuAction(window, title);
        if (!action) return false;
        action->trigger();
        return true;
    };

    QVERIFY(trigger("Sidebar"));
    QTRY_VERIFY(!has("#stage .side"));
    QVERIFY(trigger("Sidebar"));
    QTRY_VERIFY(has("#stage .side"));
    QVERIFY(trigger("Info and Preview"));
    QTRY_VERIFY(!has("#stage .insp"));
    QVERIFY(trigger("Info and Preview"));
    QTRY_VERIFY(has("#stage .insp"));

    QVERIFY(!has("#list [data-act=\"sel:.hidden.txt\"]"));
    QVERIFY(trigger("Hidden Files"));
    QTRY_VERIFY(has("#list [data-act=\"sel:.hidden.txt\"]"));
    QCOMPARE(settings.value("hidden").toBool(), true);
    QVERIFY(trigger("Hidden Files"));
    QTRY_VERIFY(!has("#list [data-act=\"sel:.hidden.txt\"]"));
    QCOMPARE(settings.value("hidden").toBool(), false);

    QVERIFY(trigger("Path Bar"));
    QTRY_VERIFY(eval("document.querySelector('#stage .path').hidden").toBool());
    QVERIFY(trigger("Path Bar"));
    QTRY_VERIFY(!eval("document.querySelector('#stage .path').hidden").toBool());

    QVERIFY(trigger("Flat List"));
    QTRY_VERIFY(eval("document.querySelector('#list tr[data-act=\"sel:docs/a.txt\"]')?.textContent.includes('docs / a.txt') || false").toBool());
    QVERIFY(!has("#list tr[data-act=\"sel:docs\"]"));
    QVERIFY(trigger("Folders in Flat List"));
    QTRY_VERIFY(has("#list tr[data-act=\"sel:docs\"]"));
    QCOMPARE(settings.value("flat-folders").toBool(), true);
    QVERIFY(trigger("Folders in Flat List"));
    QTRY_VERIFY(!has("#list tr[data-act=\"sel:docs\"]"));
    QVERIFY(trigger("Outline"));
    QTRY_VERIFY(has("#list tr[data-act=\"sel:docs\"]") && !has("#list tr[data-act=\"sel:docs/a.txt\"]"));

    QVERIFY(trigger("Zoom In"));
    QTRY_VERIFY(eval("parseFloat(document.body.style.zoom) > 1.05").toBool());
    QVERIFY(trigger("Zoom Out"));
    QTRY_VERIFY(eval("Math.abs((parseFloat(document.body.style.zoom) || 1) - 1) < 0.01").toBool());

    QVERIFY(trigger("Select All"));
    QTRY_VERIFY(eval("document.querySelectorAll('#list tr.on').length > 0").toBool());
    QVERIFY(trigger("Find…"));
    QTRY_VERIFY(eval("document.activeElement?.id === 'q'").toBool());

    eval("document.querySelector('[data-act=\"menu:extract\"]').focus(); true");
    QVERIFY(trigger("Next Pane"));
    QTRY_VERIFY(eval("Boolean(document.activeElement?.closest('.side'))").toBool());
    QVERIFY(trigger("Previous Pane"));
    QTRY_VERIFY(eval("Boolean(document.activeElement?.closest('.tb'))").toBool());

    for (const auto& key : keys) settings.remove(key);
}

void UiTests::checksumsDialogActions() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(writeText(temp.filePath("a.txt"), "123456789"));
    QVERIFY(writeText(temp.filePath("folder/b.txt"), "abc"));

    QDialog parent;
    bs::showChecksums(&parent, {temp.filePath("a.txt"), temp.filePath("folder")});
    QPointer<QDialog> guard = parent.findChild<QDialog*>();
    QVERIFY(guard);
    auto* dialog = guard.data();
    auto* table = dialog->findChild<QTableWidget*>();
    auto* algorithm = dialog->findChild<QComboBox*>();
    auto* expected = dialog->findChild<QLineEdit*>();
    QVERIFY(table && algorithm && expected);
    const auto rowFor = [table](const QString& name) {
        for (int row = 0; row < table->rowCount(); ++row) {
            if (table->item(row, 0) && table->item(row, 0)->text() == name) return row;
        }
        return -1;
    };
    QTRY_COMPARE(table->rowCount(), 2);
    const int first = rowFor("a.txt");
    const int second = rowFor("b.txt");
    QVERIFY(first >= 0 && second >= 0);
    const auto cell = [table](int row, int column) {
        const auto* item = table->item(row, column);
        return item ? item->text() : QString();
    };
    QCOMPARE(algorithm->currentText(), QStringLiteral("SHA-256"));
    QCOMPARE(cell(first, 1).size(), 64);

    algorithm->setCurrentText("MD5");
    QTRY_COMPARE(cell(first, 1).size(), 32);
    QCOMPARE(cell(first, 1), QStringLiteral("25f9e794323b453885f5181f1b624d0b"));

    // Pasting a hash chooses its algorithm and marks matching files.
    QApplication::clipboard()->setText("CBF43926");
    findButton(dialog, "Paste Expected Hash")->click();
    QCOMPARE(expected->text(), QStringLiteral("CBF43926"));
    QTRY_COMPARE(algorithm->currentText(), QStringLiteral("CRC32"));
    QTRY_COMPARE(cell(first, 1), QStringLiteral("cbf43926"));
    QTRY_COMPARE(cell(first, 2), QStringLiteral("✓ Match"));
    QTRY_COMPARE(cell(second, 2), QStringLiteral("✗ Mismatch"));

    // Copy Selected uses only the selected row; Copy All uses every row.
    table->clearSelection();
    table->selectRow(first);
    QApplication::clipboard()->clear();
    findButton(dialog, "Copy Selected")->click();
    QCOMPARE(QApplication::clipboard()->text(), "cbf43926  " + temp.filePath("a.txt"));
    findButton(dialog, "Copy All")->click();
    const auto copied = QApplication::clipboard()->text().split('\n');
    QCOMPARE(copied.size(), 2);
    QVERIFY(copied.join('\n').contains(temp.filePath("a.txt")));
    QVERIFY(copied.join('\n').contains(temp.filePath("folder/b.txt")));
    table->clearSelection();
    QApplication::clipboard()->setText("unchanged");
    findButton(dialog, "Copy Selected")->click();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("unchanged"));

    // Dropping a file adds it to the list.
    QVERIFY(writeText(temp.filePath("dropped.txt"), "drop"));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(temp.filePath("dropped.txt"))});
    QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    static_cast<QObject*>(dialog)->event(&drop);
    QTRY_COMPARE(table->rowCount(), 3);
    QVERIFY(rowFor("dropped.txt") >= 0);

    findButton(dialog, "Close")->click();
    QTRY_VERIFY(guard.isNull());
}

void UiTests::favoritesAndFileRulesDialogs() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(QDir(temp.path()).mkdir("one"));
    QVERIFY(QDir(temp.path()).mkdir("two"));
    QVERIFY(QDir(temp.path()).mkdir("three"));
    QVERIFY(QDir(temp.path()).mkdir("extract"));
    const auto one = temp.filePath("one");
    const auto two = temp.filePath("two");
    const auto extractFolder = temp.filePath("extract");
    QSettings settings;
    settings.setValue("favoriteFolders", QStringList{one, two});
    settings.setValue("favoriteFolderVisibility", QVariantMap{{one, 7}, {two, 7}});
    settings.setValue("preferences/prefs-places/offer-the-trash-in-the-move-menu", true);
    settings.remove("archiveFileRules");

    QStringList defaults;
    for (const auto location : {QStandardPaths::DesktopLocation, QStandardPaths::DownloadLocation}) {
        const auto path = QStandardPaths::writableLocation(location);
        if (QDir(path).exists()) defaults << QFileInfo(path).absoluteFilePath();
    }

    bs::MainWindow window;
    window.show();
    auto* favoriteAction = findMenuAction(window, "Favorite Folders…");
    QVERIFY(favoriteAction);
    QStringList problems;
    int afterRemove = 0;
    int afterReset = 0;
    bool trashRestored = false;
    QStringList savedFolders;
    for (int pass = 0; pass < 2; ++pass) {
        QTimer::singleShot(0, &window, [&, pass] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) { problems << "favorites dialog did not open"; return; }
            auto* tree = dialog->findChild<QTreeWidget*>();
            auto* trash = dialog->findChild<QCheckBox*>();
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            if (!tree || !trash || !buttons) { problems << "favorites controls missing"; dialog->reject(); return; }
            if (pass == 0) {
                if (tree->topLevelItemCount() != 2) problems << "initial folders";
                if (tree->topLevelItem(0)->text(0) != one || tree->topLevelItem(1)->text(0) != two) problems << "initial paths";
                tree->setCurrentItem(tree->topLevelItem(1));
                if (auto* remove = findButton(dialog, "Remove")) remove->click();
                afterRemove = tree->topLevelItemCount();
                if (auto* restore = findButton(dialog, "Restore Defaults")) restore->click();
                afterReset = tree->topLevelItemCount();
                trashRestored = trash->isChecked();
                trash->setChecked(false);
                for (int row = 0; row < tree->topLevelItemCount(); ++row) savedFolders << tree->topLevelItem(row)->text(0);
                if (tree->topLevelItemCount() > 0) {
                    auto* item = tree->topLevelItem(0);
                    item->setCheckState(1, Qt::Checked);
                    item->setCheckState(2, Qt::Unchecked);
                    item->setCheckState(3, Qt::Checked);
                }
                if (auto* save = buttons->button(QDialogButtonBox::Save)) save->click();
                else dialog->accept();
            } else {
                trash->setChecked(true);
                dialog->reject();
            }
        });
        favoriteAction->trigger();
    }
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join("; ")));
    QCOMPARE(afterRemove, 1);
    QCOMPARE(afterReset, int(defaults.size()));
    QVERIFY(trashRestored);
    QCOMPARE(QSettings().value("favoriteFolders").toStringList(), savedFolders);
    QCOMPARE(QSettings().value("favoriteFolders").toStringList().size(), int(defaults.size()));
    if (!savedFolders.isEmpty()) {
        const auto visibility = QSettings().value("favoriteFolderVisibility").toMap();
        QCOMPARE(visibility.value(savedFolders.constFirst()).toInt(), 5);
    }
    QCOMPARE(QSettings().value("preferences/prefs-places/offer-the-trash-in-the-move-menu").toBool(), false);

    // File rules: add, remove a blank rule, save, then double-click matching files.
    QVERIFY(writeText(temp.filePath("rules/notes.log"), "log"));
    QVERIFY(writeText(temp.filePath("rules/skip.tmp"), "tmp"));
    const auto archive = temp.filePath("rules.zip");
    QVERIFY(bs::createArchive(archive.toStdString(), {temp.filePath("rules/notes.log").toStdString(), temp.filePath("rules/skip.tmp").toStdString()}, bs::ArchiveFormat::Zip));
    auto* settingsAction = findMenuAction(window, "Settings…");
    QVERIFY(settingsAction);
    settingsAction->trigger();
    auto* bridge = window.findChild<bs::PreferencesBridge*>();
    QVERIFY(bridge);
    QStringList ruleProblems;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) { ruleProblems << "rules dialog did not open"; return; }
        auto* table = dialog->findChild<QTableWidget*>();
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        auto* add = findButton(dialog, "Add Rule");
        auto* remove = findButton(dialog, "Remove Rule");
        if (!table || !buttons || !add || !remove) { ruleProblems << "rules controls missing"; dialog->reject(); return; }
        add->click();
        table->item(0, 0)->setText("*.log");
        if (auto* combo = qobject_cast<QComboBox*>(table->cellWidget(0, 1))) combo->setCurrentIndex(2);
        table->item(0, 2)->setText(extractFolder);
        add->click();
        table->item(1, 0)->setText("*.tmp");
        if (auto* combo = qobject_cast<QComboBox*>(table->cellWidget(1, 1))) combo->setCurrentIndex(3);
        add->click();
        table->setCurrentCell(2, 0);
        remove->click();
        if (table->rowCount() != 2) ruleProblems << "remove rule failed";
        if (auto* save = buttons->button(QDialogButtonBox::Save)) save->click();
        else dialog->accept();
    });
    bridge->runAction("file-rules");
    QVERIFY2(ruleProblems.isEmpty(), qPrintable(ruleProblems.join("; ")));
    const auto savedRules = QSettings().value("archiveFileRules").toList();
    QCOMPARE(savedRules.size(), 2);
    QCOMPARE(savedRules.at(0).toMap().value("pattern").toString(), QStringLiteral("*.log"));
    QCOMPARE(savedRules.at(0).toMap().value("action").toInt(), 2);
    QCOMPARE(savedRules.at(0).toMap().value("destination").toString(), extractFolder);
    QCOMPARE(savedRules.at(1).toMap().value("pattern").toString(), QStringLiteral("*.tmp"));
    QCOMPARE(savedRules.at(1).toMap().value("action").toInt(), 3);

    window.openArchive(archive);
    auto* screen = window.findChild<bs::ArchiveScreen*>();
    QVERIFY(screen);
    const auto eval = [screen](const QString& script) { return browserValue(screen, script); };
    QTRY_VERIFY_WITH_TIMEOUT(eval("Boolean(document.querySelector('#list [data-act=\"sel:notes.log\"]'))").toBool(), 5000);
    eval("document.querySelector('#list tr[data-act=\"sel:notes.log\"]').dispatchEvent(new MouseEvent('dblclick', {bubbles: true, cancelable: true})); true");
    QTRY_VERIFY(QFileInfo::exists(extractFolder + "/notes.log"));
    QCOMPARE(readText(extractFolder + "/notes.log"), QByteArray("log"));
    eval("document.querySelector('#list tr[data-act=\"sel:skip.tmp\"]').dispatchEvent(new MouseEvent('dblclick', {bubbles: true, cancelable: true})); true");
    QTest::qWait(150);
    QVERIFY(!QFileInfo::exists(extractFolder + "/skip.tmp"));
    QVERIFY(!QFileInfo::exists(temp.filePath("rules/skip.tmp.contents")));

    settings.remove("favoriteFolders");
    settings.remove("favoriteFolderVisibility");
    settings.remove("preferences/prefs-places");
    settings.remove("archiveFileRules");
}

void UiTests::archiveFilterDialogActions() {
    QSettings settings;
    settings.remove("archiveFilters");
    QWidget parent;
    QStringList problems;
    QTimer::singleShot(0, &parent, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) { problems << "filter dialog did not open"; return; }
        QComboBox* presets = nullptr;
        for (auto* combo : dialog->findChildren<QComboBox*>()) if (combo->parent() == dialog) presets = combo;
        QLineEdit* name = nullptr;
        for (auto* edit : dialog->findChildren<QLineEdit*>()) if (edit->parent() == dialog) name = edit;
        auto* tree = dialog->findChild<QTreeWidget*>();
        auto* summary = dialog->findChild<QLabel*>();
        const auto boxes = dialog->findChildren<QCheckBox*>();
        if (!presets || !name || !tree || !summary) { problems << "filter controls missing"; dialog->reject(); return; }
        if (presets->count() != 8) problems << "expected eight presets, got " + QString::number(presets->count());
        presets->setCurrentIndex(1);
        if (name->text() != "Mac clutter") problems << "preset name was " + name->text();
        presets->setCurrentIndex(2);
        if (name->text() != "Windows clutter") problems << "preset name was " + name->text();
        presets->setCurrentIndex(3);
        if (name->text() != "Linux clutter") problems << "preset name was " + name->text();
        if (!tree->topLevelItem(0) || tree->topLevelItem(0)->childCount() < 2) problems << "preset rules were not loaded";
        if (!summary->text().contains("Leaves out")) problems << "summary was " + summary->text();

        presets->setCurrentIndex(0);
        name->setText("Logs");
        auto* group = tree->topLevelItem(0);
        auto* rule = group ? group->child(0) : nullptr;
        if (!rule) { problems << "new filter has no rule"; dialog->reject(); return; }
        auto* value = qobject_cast<QLineEdit*>(tree->itemWidget(rule, 2));
        if (!value) { problems << "rule value editor missing"; dialog->reject(); return; }
        value->setText("*.log");
        if (!summary->text().contains("Leaves out")) problems << "value summary was " + summary->text();
        for (auto* box : boxes) if (box->text().contains("Remove folders")) box->setChecked(true);
        if (!summary->text().contains("Removes folders left empty")) problems << "folder summary was " + summary->text();

        auto* save = findButton(dialog, "Save Filter");
        auto* duplicate = findButton(dialog, "Duplicate");
        auto* remove = findButton(dialog, "Delete Saved Filter…");
        if (!save || !duplicate || !remove) { problems << "filter buttons missing"; dialog->reject(); return; }
        save->click();
        if (presets->currentText() != "Logs") problems << "saved filter not selected";
        if (QSettings().value("archiveFilters").toList().size() != 1) problems << "save did not store one filter";
        duplicate->click();
        if (presets->currentText() != "Logs Copy") problems << "duplicate was " + presets->currentText();
        if (QSettings().value("archiveFilters").toList().size() != 2) problems << "duplicate did not store two filters";
        QTimer::singleShot(0, [] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) box->button(QMessageBox::Yes)->click();
        });
        remove->click();
        if (QSettings().value("archiveFilters").toList().size() != 1) problems << "delete saved filter";
        if (presets->currentText() != "New Filter") problems << "after delete selected " + presets->currentText();

        // Saving without a name or rule value explains the problem and stores nothing.
        presets->setCurrentIndex(0);
        name->clear();
        QTimer::singleShot(0, [] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) box->accept();
        });
        save->click();
        if (QSettings().value("archiveFilters").toList().size() != 1) problems << "nameless filter was saved";
        name->setText("Broken");
        auto* freshGroup = tree->topLevelItem(0);
        auto* freshRule = freshGroup ? freshGroup->child(0) : nullptr;
        if (auto* editor = freshRule ? qobject_cast<QLineEdit*>(tree->itemWidget(freshRule, 2)) : nullptr) editor->clear();
        QTimer::singleShot(0, [] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) box->accept();
        });
        save->click();
        if (QSettings().value("archiveFilters").toList().size() != 1) problems << "incomplete filter was saved";

        tree->setCurrentItem(tree->topLevelItem(0));
        if (auto* add = findButton(dialog, "Add Rule")) add->click();
        const int children = tree->topLevelItem(0)->childCount();
        if (children != 2) problems << "add rule did not add a child";
        tree->setCurrentItem(tree->topLevelItem(0)->child(1));
        if (auto* removeRule = findButton(dialog, "Remove Rule")) removeRule->click();
        if (tree->topLevelItem(0)->childCount() != 1) problems << "remove rule did not remove a child";

        if (auto* done = findButton(dialog, "Done")) done->click();
        else dialog->accept();
    });
    bs::manageArchiveFilters(&parent);
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join("; ")));
    const auto filters = QSettings().value("archiveFilters").toList();
    QCOMPARE(filters.size(), 1);
    QCOMPARE(filters.constFirst().toMap().value("name").toString(), QStringLiteral("Logs"));
    QVERIFY(filters.constFirst().toMap().value("removeEmpty").toBool());
    settings.remove("archiveFilters");
}

void UiTests::operationsQueueButtonsAndDrop() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(writeText(temp.filePath("a.txt"), "a"));
    QVERIFY(writeText(temp.filePath("b.txt"), "b"));
    QVERIFY(writeText(temp.filePath("dropped.txt"), "drop"));
    const auto dropArchive = temp.filePath("drop.zip");
    QVERIFY(bs::createArchive(dropArchive.toStdString(), {temp.filePath("dropped.txt").toStdString()}, bs::ArchiveFormat::Zip));
    QVERIFY(writeText(temp.filePath("secret.txt"), "classified"));
    QVERIFY(writeText(temp.filePath("bad.zip"), "not an archive"));
    bs::AddOptions lockedOptions;
    lockedOptions.password = "secret";
    const auto locked = temp.filePath("locked.zip");
    QVERIFY(bs::createArchive(locked.toStdString(), {temp.filePath("secret.txt").toStdString()}, bs::ArchiveFormat::Zip, lockedOptions));

    QSettings().setValue("preferences/prefs-advanced/jobs-at-once", 1);
    QStringList messages;
    bs::OperationsQueue queue(nullptr, [&messages](const QString& message, const QString&) { messages << message; });
    queue.show();
    auto* table = queue.findChild<QTableWidget*>();
    QVERIFY(table);
    queue.add(bs::BatchOperation::Compress, {temp.filePath("a.txt")}, temp.path());
    queue.add(bs::BatchOperation::Compress, {temp.filePath("b.txt")}, temp.path());
    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Running"));
    QCOMPARE(table->item(1, 2)->text(), QStringLiteral("Waiting"));

    // Pausing a waiting job, resuming it, then cancelling it needs no confirmation.
    table->selectRow(1);
    auto* pause = findButton(&queue, "Pause");
    auto* cancel = findButton(&queue, "Cancel Job");
    QVERIFY(pause && cancel);
    QVERIFY(pause->isEnabled());
    QVERIFY(cancel->isEnabled());
    pause->click();
    QCOMPARE(table->item(1, 2)->text(), QStringLiteral("Paused"));
    QCOMPARE(pause->text(), QStringLiteral("Resume"));
    pause->click();
    QCOMPARE(table->item(1, 2)->text(), QStringLiteral("Waiting"));
    QCOMPARE(pause->text(), QStringLiteral("Pause"));
    cancel->click();
    QCOMPARE(table->item(1, 2)->text(), QStringLiteral("Cancelled"));
    QVERIFY(!cancel->isEnabled());
    QTRY_VERIFY(!queue.hasWork());
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Complete"));
    QVERIFY(QFileInfo::exists(temp.filePath("a.txt.zip")));
    table->selectRow(0);
    QVERIFY(findButton(&queue, "Show Result")->isEnabled());
    QVERIFY(!findButton(&queue, "View Error")->isEnabled());

    // A failed job offers its error message.
    queue.add(bs::BatchOperation::Test, {temp.filePath("bad.zip")}, {});
    QTRY_COMPARE(table->rowCount(), 3);
    QTRY_VERIFY(!queue.hasWork());
    QCOMPARE(table->item(2, 2)->text(), QStringLiteral("Failed"));
    table->selectRow(2);
    auto* details = findButton(&queue, "View Error");
    QVERIFY(details && details->isEnabled());
    QVERIFY(!findButton(&queue, "Show Result")->isEnabled());
    QString errorText;
    QTimer::singleShot(0, [&errorText] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            errorText = box->text();
            box->accept();
        }
    });
    details->click();
    QVERIFY(!errorText.isEmpty());

    // A password-protected archive waits for the password and then completes.
    queue.add(bs::BatchOperation::Extract, {locked}, temp.path());
    QTRY_COMPARE(table->rowCount(), 4);
    QTRY_COMPARE(table->item(3, 2)->text(), QStringLiteral("Waiting for password"));
    table->selectRow(3);
    auto* password = findButton(&queue, "Enter Password…");
    QVERIFY(password && password->isEnabled());
    QVERIFY(!findButton(&queue, "Show Result")->isEnabled());
    QTimer::singleShot(0, [] {
        if (auto* input = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            if (auto* edit = input->findChild<QLineEdit*>()) edit->setText("secret");
            input->accept();
        }
    });
    password->click();
    QTRY_VERIFY(!queue.hasWork());
    QCOMPARE(table->item(3, 2)->text(), QStringLiteral("Complete"));
    QVERIFY(QFileInfo::exists(temp.filePath("locked.zip.contents/secret.txt")));
    QCOMPARE(readText(temp.filePath("locked.zip.contents/secret.txt")), QByteArray("classified"));

    // Dropping files asks which operation to queue.
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(dropArchive)});
    QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QString chosen;
    QTimer::singleShot(0, [&chosen] {
        if (auto* input = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            if (auto* combo = input->findChild<QComboBox*>()) {
                combo->setCurrentIndex(combo->findText("Test"));
                chosen = combo->currentText();
            }
            input->accept();
        }
    });
    static_cast<QObject*>(&queue)->event(&drop);
    QCOMPARE(chosen, QStringLiteral("Test"));
    QTRY_COMPARE(table->rowCount(), 5);
    QTRY_VERIFY(!queue.hasWork());
    QCOMPARE(table->item(4, 0)->text(), QStringLiteral("drop.zip"));
    QCOMPARE(table->item(4, 1)->text(), QStringLiteral("Test"));
    QCOMPARE(table->item(4, 2)->text(), QStringLiteral("Complete"));
    QVERIFY(messages.size() >= 5);
    QSettings().remove("preferences/prefs-advanced/jobs-at-once");
}

void UiTests::operationsQueuePauseResumeAndCancelRunning() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    // Random bytes deflate slowly enough to pause and cancel while the job is active.
    QByteArray payload(36 * 1024 * 1024, Qt::Uninitialized);
    std::uint32_t state = 0x9e3779b9u;
    for (char& byte : payload) {
        state = state * 1664525u + 1013904223u;
        byte = static_cast<char>(state >> 24);
    }
    const auto source = temp.filePath("slow.txt");
    QVERIFY(writeText(source, payload));

    QSettings settings;
    settings.setValue("preferences/prefs-advanced/jobs-at-once", 0);
    QStringList messages;
    bs::OperationsQueue queue(nullptr, [&messages](const QString& message, const QString&) { messages << message; });
    queue.show();
    auto* table = queue.findChild<QTableWidget*>();
    QVERIFY(table);
    auto* pause = findButton(&queue, "Pause");
    auto* cancel = findButton(&queue, "Cancel Job");
    QVERIFY(pause && cancel);

    const auto target = temp.filePath("slow.txt.zip");
    queue.add(bs::BatchOperation::Compress, {source}, temp.path());
    QCOMPARE(table->rowCount(), 1);
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Running"));
    table->selectRow(0);
    QVERIFY(pause->isEnabled());
    QVERIFY(cancel->isEnabled());
    pause->click();
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Paused"));
    QCOMPARE(pause->text(), QStringLiteral("Resume"));
    QTest::qWait(150);
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Paused"));
    QVERIFY(!QFileInfo::exists(target));
    QVERIFY(queue.hasWork());

    pause->click();
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Running"));
    QTRY_VERIFY(!queue.hasWork());
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Complete"));
    QVERIFY(QFileInfo::exists(target));
    {
        // Close the reader before removing the file: Windows will not delete an open file.
        auto archive = bs::ArchiveReader::open(target.toStdString());
        QVERIFY(archive);
        QVERIFY(archive.value().test(""));
    }
    QVERIFY(QDir(temp.path()).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
    QVERIFY(QFile::remove(target));

    // Declining the confirmation leaves the running job alone; accepting cancels it.
    queue.add(bs::BatchOperation::Compress, {source}, temp.path());
    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(table->item(1, 2)->text(), QStringLiteral("Running"));
    table->selectRow(1);
    bool asked = false;
    QTimer::singleShot(0, [&asked] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            asked = true;
            if (auto* no = box->button(QMessageBox::No)) no->click();
            else box->reject();
        }
    });
    cancel->click();
    QVERIFY(asked);
    QCOMPARE(table->item(1, 2)->text(), QStringLiteral("Running"));

    asked = false;
    bool accepted = false;
    QTimer::singleShot(0, [&asked, &accepted] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            asked = true;
            if (auto* yes = box->button(QMessageBox::Yes)) {
                accepted = true;
                yes->click();
            } else box->accept();
        }
    });
    cancel->click();
    QVERIFY(asked);
    QVERIFY(accepted);
    QTRY_VERIFY(!queue.hasWork());
    QCOMPARE(table->item(1, 2)->text(), QStringLiteral("Cancelled"));
    QVERIFY(!QFileInfo::exists(target));
    QVERIFY(QDir(temp.path()).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
    QVERIFY(!messages.isEmpty());
    settings.remove("preferences/prefs-advanced/jobs-at-once");
}

void UiTests::operationsQueueSchedulesAndNamesOutputs() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QSettings settings;
    const auto key = QStringLiteral("preferences/prefs-advanced/jobs-at-once");
    settings.setValue(key, 3); // Three jobs at once.
    QStringList messages;
    bs::OperationsQueue queue(nullptr, [&messages](const QString& message, const QString&) { messages << message; });
    queue.show();
    auto* table = queue.findChild<QTableWidget*>();
    QVERIFY(table);
    QStringList inputs;
    for (int index = 0; index < 4; ++index) {
        const auto path = temp.filePath(QStringLiteral("job%1.txt").arg(index));
        QVERIFY(writeText(path, "data"));
        inputs << path;
    }
    queue.add(bs::BatchOperation::Compress, inputs, temp.path());
    QCOMPARE(table->rowCount(), 4);
    for (int row = 0; row < 3; ++row) QCOMPARE(table->item(row, 2)->text(), QStringLiteral("Running"));
    QCOMPARE(table->item(3, 2)->text(), QStringLiteral("Waiting"));
    QTRY_VERIFY(!queue.hasWork());
    for (int row = 0; row < 4; ++row) {
        QCOMPARE(table->item(row, 2)->text(), QStringLiteral("Complete"));
        QVERIFY(QFileInfo::exists(inputs.at(row) + ".zip"));
    }

    // With one job at a time, a queued job waits and then runs when a slot frees up.
    settings.setValue(key, 1);
    const auto firstSeq = temp.filePath("seq0.txt");
    const auto secondSeq = temp.filePath("seq1.txt");
    QVERIFY(writeText(firstSeq, "0"));
    QVERIFY(writeText(secondSeq, "1"));
    queue.add(bs::BatchOperation::Compress, {firstSeq, secondSeq}, temp.path());
    QCOMPARE(table->rowCount(), 6);
    QCOMPARE(table->item(4, 2)->text(), QStringLiteral("Running"));
    QCOMPARE(table->item(5, 2)->text(), QStringLiteral("Waiting"));
    QTRY_VERIFY(!queue.hasWork());
    QCOMPARE(table->item(4, 2)->text(), QStringLiteral("Complete"));
    QCOMPARE(table->item(5, 2)->text(), QStringLiteral("Complete"));
    QVERIFY(QFileInfo::exists(firstSeq + ".zip"));
    QVERIFY(QFileInfo::exists(secondSeq + ".zip"));

    // An existing output is refused, not replaced, and the job fails without running.
    const auto duplicate = temp.filePath("dup.txt");
    const auto duplicateTarget = temp.filePath("dup.txt.zip");
    QVERIFY(writeText(duplicate, "new"));
    QVERIFY(writeText(duplicateTarget, "keep"));
    int row = table->rowCount();
    queue.add(bs::BatchOperation::Compress, {duplicate}, temp.path());
    QCOMPARE(table->rowCount(), row + 1);
    QCOMPARE(table->item(row, 2)->text(), QStringLiteral("Failed"));
    QVERIFY(table->item(row, 2)->toolTip().contains("already exists"));
    QCOMPARE(readText(duplicateTarget), QByteArray("keep"));
    QVERIFY(!queue.hasWork());

    // The same output queued twice refuses the second copy while the first owns it.
    const auto queued = temp.filePath("queued.txt");
    QVERIFY(writeText(queued, "queued"));
    row = table->rowCount();
    queue.add(bs::BatchOperation::Compress, {queued}, temp.path());
    queue.add(bs::BatchOperation::Compress, {queued}, temp.path());
    QCOMPARE(table->rowCount(), row + 2);
    QCOMPARE(table->item(row, 2)->text(), QStringLiteral("Running"));
    QCOMPARE(table->item(row + 1, 2)->text(), QStringLiteral("Failed"));
    QVERIFY(table->item(row + 1, 2)->toolTip().contains("already exists or is queued"));
    QTRY_VERIFY(!queue.hasWork());
    QCOMPARE(table->item(row, 2)->text(), QStringLiteral("Complete"));
    QVERIFY(QFileInfo::exists(queued + ".zip"));

    // Extracting selected items numbers a second output instead of refusing it.
    settings.setValue(key, 0);
    const auto one = temp.filePath("one.txt");
    const auto two = temp.filePath("two.txt");
    QVERIFY(writeText(one, "one"));
    QVERIFY(writeText(two, "two"));
    const auto archivePath = temp.filePath("photos.zip");
    QVERIFY(bs::createArchive(archivePath.toStdString(), {one.toStdString(), two.toStdString()}, bs::ArchiveFormat::Zip));
    const auto output = temp.filePath("numbered");
    QVERIFY(QDir().mkpath(output));
    bs::ExtractOptions only;
    only.onlyPaths = {"one.txt"};
    row = table->rowCount();
    queue.add(bs::BatchOperation::Extract, {archivePath}, output, only);
    queue.add(bs::BatchOperation::Extract, {archivePath}, output, only);
    QCOMPARE(table->rowCount(), row + 2);
    QTRY_VERIFY(!queue.hasWork());
    QCOMPARE(table->item(row, 2)->text(), QStringLiteral("Complete"));
    QCOMPARE(table->item(row + 1, 2)->text(), QStringLiteral("Complete"));
    const auto firstTarget = QDir(output).filePath("photos.zip.contents");
    const auto secondTarget = QDir(output).filePath("photos.zip 2.contents");
    QCOMPARE(readText(firstTarget + "/one.txt"), QByteArray("one"));
    QCOMPARE(readText(secondTarget + "/one.txt"), QByteArray("one"));
    QVERIFY(!QFileInfo::exists(firstTarget + "/two.txt"));
    QVERIFY(!QFileInfo::exists(secondTarget + "/two.txt"));
    settings.remove(key);
}

void UiTests::operationsQueueObservesExtraction() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    struct Gate {
        std::mutex mutex;
        std::condition_variable changed;
        bool release = false;
        bool wokeForCancel = false;
    };
    auto gate = std::make_shared<Gate>();
    auto cancel = std::make_shared<std::atomic_bool>(false);
    auto future = bs::runArchiveJob([gate, cancel](bs::ProgressCallback) {
        // The queue's Cancel button only stores the shared flag; real jobs poll it too.
        std::unique_lock lock(gate->mutex);
        while (!gate->release && !cancel->load()) gate->changed.wait_for(lock, std::chrono::milliseconds(5));
        if (cancel->load()) {
            gate->wokeForCancel = true;
            return bs::Status::failure(1, "cancelled");
        }
        return bs::Status::ok();
    });
    bs::OperationsQueue queue(nullptr, [](const QString&, const QString&) {});
    queue.show();
    auto* table = queue.findChild<QTableWidget*>();
    QVERIFY(table);
    queue.observeExtraction(temp.filePath("tracked.zip"), temp.filePath("tracked.zip.contents"), future, cancel);
    QCOMPARE(table->rowCount(), 1);
    QCOMPARE(table->item(0, 0)->text(), QStringLiteral("tracked.zip"));
    QCOMPARE(table->item(0, 1)->text(), QStringLiteral("Extract"));
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Running"));
    QVERIFY(queue.hasWork());
    table->selectRow(0);
    auto* pause = findButton(&queue, "Pause");
    auto* cancelButton = findButton(&queue, "Cancel Job");
    QVERIFY(pause && cancelButton);
    QVERIFY(!pause->isEnabled());
    QVERIFY(cancelButton->isEnabled());
    QVERIFY(!findButton(&queue, "Enter Password…")->isEnabled());
    QVERIFY(!findButton(&queue, "Show Result")->isEnabled());

    bool asked = false;
    QTimer::singleShot(0, [&asked] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            asked = true;
            if (auto* yes = box->button(QMessageBox::Yes)) yes->click();
            else box->accept();
        }
    });
    cancelButton->click();
    QVERIFY(asked);
    QTRY_VERIFY(!queue.hasWork());
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Cancelled"));
    QVERIFY(cancel->load());
    {
        std::lock_guard lock(gate->mutex);
        QVERIFY(gate->wokeForCancel);
    }
    table->selectRow(0);
    QVERIFY(!findButton(&queue, "Cancel Job")->isEnabled());
    QVERIFY(!findButton(&queue, "View Error")->isEnabled());

    auto done = bs::runArchiveJob([](bs::ProgressCallback progress) {
        progress(1, 1);
        return bs::Status::ok();
    });
    queue.observeExtraction(temp.filePath("done.zip"), temp.filePath("done.zip.contents"), done);
    QCOMPARE(table->rowCount(), 2);
    QTRY_VERIFY(!queue.hasWork());
    QCOMPARE(table->item(1, 2)->text(), QStringLiteral("Complete"));
    QCOMPARE(table->item(1, 3)->text(), QStringLiteral("100%"));
    table->selectRow(1);
    QVERIFY(findButton(&queue, "Show Result")->isEnabled());
    QVERIFY(!findButton(&queue, "Pause")->isEnabled());
    QVERIFY(!findButton(&queue, "Cancel Job")->isEnabled());
}

void UiTests::transcriptDialogActions() {
    QSettings().remove("preferences/prefs-advanced/delete-old-logs");
    const auto folder = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("Transcripts");
    QVERIFY(QDir().mkpath(folder));
    const auto makeLog = [&folder](const QString& name, const QByteArray& text, int ageSeconds) {
        const auto path = QDir(folder).filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return path;
        file.write(text);
        file.close();
        std::error_code error;
        std::filesystem::last_write_time(std::filesystem::path(path.toStdString()),
            std::filesystem::file_time_type::clock::now() - std::chrono::seconds(ageSeconds), error);
        return path;
    };
    const auto alphaPath = makeLog("alpha.log", "alpha content\n", 0);
    const auto zetaPath = makeLog("zeta.log", "zeta content\n", 120);
    const auto oldPath = makeLog("old.log", "old content\n", 3 * 86400);
    QString old2Path;

    bs::MainWindow window;
    window.show();
    auto* action = findMenuAction(window, "Transcript");
    QVERIFY(action);
    action->trigger();
    QDialog* dialog = nullptr;
    QTRY_VERIFY((dialog = window.findChild<QDialog*>(QString(), Qt::FindDirectChildrenOnly)) &&
                dialog->windowTitle() == "Transcript" && dialog->isVisible());
    auto* sort = dialog->findChild<QComboBox*>();
    auto* files = dialog->findChild<QListWidget*>();
    auto* document = dialog->findChild<QPlainTextEdit*>();
#ifdef Q_OS_LINUX
    auto* reveal = findButton(dialog, "Show in Files");
#else
    auto* reveal = findButton(dialog, "Show in Finder");
#endif
    auto* remove = findButton(dialog, "Move Log to Trash");
    auto* cleanup = findButton(dialog, "Clear Old Logs…");
    QVERIFY(sort && files && document && reveal && remove && cleanup);
    QCOMPARE(sort->count(), 2);
    QTRY_VERIFY(files->count() >= 4);

    const auto indexOf = [files](const QString& name) {
        const auto found = files->findItems(name, Qt::MatchExactly);
        return found.isEmpty() ? -1 : files->row(found.constFirst());
    };
    // Date order puts today's log above the older ones.
    QVERIFY(indexOf("alpha") >= 0 && indexOf("zeta") >= 0 && indexOf("old") >= 0);
    QVERIFY(indexOf("alpha") < indexOf("zeta"));
    QVERIFY(indexOf("zeta") < indexOf("old"));
    sort->setCurrentIndex(1);
    QVERIFY(indexOf("alpha") < indexOf("old"));
    QVERIFY(indexOf("old") < indexOf("zeta"));
    sort->setCurrentIndex(0);

    // This Session disables the file buttons; a log shows its text and enables them.
    const auto session = files->findItems("This Session", Qt::MatchExactly);
    QVERIFY(!session.isEmpty());
    files->setCurrentItem(session.constFirst());
    QVERIFY(!reveal->isEnabled());
    QVERIFY(!remove->isEnabled());
    const auto alpha = files->findItems("alpha", Qt::MatchExactly);
    QVERIFY(!alpha.isEmpty());
    files->setCurrentItem(alpha.constFirst());
    QVERIFY(reveal->isEnabled());
    QVERIFY(remove->isEnabled());
    QCOMPARE(document->toPlainText(), QStringLiteral("alpha content\n"));

    // Removing a log asks first; No keeps it, Yes moves it to the Trash.
    QTimer::singleShot(0, [] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) box->button(QMessageBox::No)->click();
    });
    remove->click();
    QVERIFY(QFileInfo::exists(alphaPath));
    QTimer::singleShot(0, [] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) box->button(QMessageBox::Yes)->click();
    });
    remove->click();
    QTRY_VERIFY(!QFileInfo::exists(alphaPath));
    QTRY_VERIFY(files->findItems("alpha", Qt::MatchExactly).isEmpty());

    // Clearing old logs keeps the recent one and respects the Never setting.
    QSettings().setValue("preferences/prefs-advanced/delete-old-logs", 1);
    QTimer::singleShot(0, [] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) box->button(QMessageBox::Yes)->click();
    });
    cleanup->click();
    QTRY_VERIFY(!QFileInfo::exists(oldPath));
    QVERIFY(QFileInfo::exists(zetaPath));
    old2Path = makeLog("old2.log", "old2 content\n", 3 * 86400);
    QSettings().setValue("preferences/prefs-advanced/delete-old-logs", 0);
    QString notice;
    QTimer::singleShot(0, [&notice] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            notice = box->text();
            box->accept();
        }
    });
    cleanup->click();
    QCOMPARE(notice, QStringLiteral("Log retention is set to Never in Settings."));
    QVERIFY(QFileInfo::exists(old2Path));

    dialog->close();
    QSettings().remove("preferences/prefs-advanced/delete-old-logs");
    for (const auto& path : {alphaPath, zetaPath, oldPath, old2Path}) QFile::remove(path);
}

void UiTests::slideshowControls() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QImage first(640, 320, QImage::Format_RGB32);
    first.fill(Qt::red);
    QVERIFY(first.save(temp.filePath("a.png")));
    QImage second(640, 320, QImage::Format_RGB32);
    second.fill(Qt::blue);
    QVERIFY(second.save(temp.filePath("b.png")));

    QWidget parent;
    bs::showSlideshow(&parent, temp.path(), {"a.png", "b.png"});
    QPointer<QDialog> guard = parent.findChild<QDialog*>();
    QVERIFY(guard);
    auto* dialog = guard.data();
    QTRY_VERIFY(dialog->isVisible());
    QCOMPARE(dialog->windowTitle(), QStringLiteral("a.png"));
    dialog->showNormal();
    dialog->resize(500, 380);
    QTest::qWait(30);

    auto* previous = findButton(dialog, "Previous");
    auto* next = findButton(dialog, "Next");
    auto* zoomOut = findButton(dialog, "Zoom Out");
    auto* zoomIn = findButton(dialog, "Zoom In");
    auto* actual = findButton(dialog, "Actual Size");
    auto* fit = findButton(dialog, "Fit");
    auto* close = findButton(dialog, "Close");
    QVERIFY(previous && next && zoomOut && zoomIn && actual && fit && close);
    auto* frame = dialog->findChild<QLabel*>();
    QVERIFY(frame);

    next->click();
    QCOMPARE(dialog->windowTitle(), QStringLiteral("b.png"));
    previous->click();
    QCOMPARE(dialog->windowTitle(), QStringLiteral("a.png"));
    previous->click();
    QCOMPARE(dialog->windowTitle(), QStringLiteral("b.png"));
    next->click();
    QCOMPARE(dialog->windowTitle(), QStringLiteral("a.png"));

    fit->click();
    const auto fitted = frame->pixmap().size();
    QVERIFY(fitted.width() <= 640 && fitted.height() <= 320);
    QVERIFY(fitted.width() < 640 || fitted.height() < 320);
    actual->click();
    QCOMPARE(frame->pixmap().size(), QSize(640, 320));
    zoomIn->click();
    QCOMPARE(frame->pixmap().size(), QSize(800, 400));
    zoomOut->click();
    QCOMPARE(frame->pixmap().size(), QSize(640, 320));
    fit->click();
    QCOMPARE(frame->pixmap().size(), fitted);

    // Keyboard shortcuts navigate and change the zoom.
    dialog->activateWindow();
    QTest::keyClick(dialog, Qt::Key_Right);
    QTRY_COMPARE(dialog->windowTitle(), QStringLiteral("b.png"));
    QTest::keyClick(dialog, Qt::Key_Left);
    QTRY_COMPARE(dialog->windowTitle(), QStringLiteral("a.png"));
    QTest::keyClick(dialog, Qt::Key_1);
    QTRY_COMPARE(frame->pixmap().size(), QSize(640, 320));
    QTest::keyClick(dialog, Qt::Key_0);
    QTRY_COMPARE(frame->pixmap().size(), fitted);

    close->click();
    QTRY_VERIFY(guard.isNull());
    bs::showSlideshow(&parent, temp.path(), {});
    QTest::qWait(50);
    QVERIFY(parent.findChildren<QDialog*>().isEmpty());
}

void UiTests::benchmarkArchive() {
    const auto path = qEnvironmentVariable("BITSQUASH_BENCHMARK_ARCHIVE");
    if (path.isEmpty()) QSKIP("No benchmark archive supplied");
    QElapsedTimer timer;
    timer.start();
    auto native = bs::ArchiveReader::open(path.toStdString());
    qInfo() << "Native probe ms:" << timer.restart() << bool(native);
    auto opened = bs::ArchiveAccess::open(path.toStdString());
    QVERIFY2(opened, opened ? "" : opened.error().message.c_str());
    qInfo() << "Archive access ms:" << timer.restart();
    auto entries = opened.value().entries();
    QVERIFY(entries);
    qInfo() << "Entries:" << entries.value().size();
    bs::MainWindow window;
    window.show();
    auto* screen = window.findChild<bs::ArchiveScreen*>();
    QVERIFY(screen);
    timer.restart();
    window.openArchive(path);
    QTRY_VERIFY_WITH_TIMEOUT(window.windowTitle().startsWith(QFileInfo(path).fileName()), 60000);
    qInfo() << "Window title ms:" << timer.elapsed();
    const auto fileName = QFileInfo(path).fileName();
    const auto encodedName = QString::fromUtf8(QJsonDocument(QJsonArray{fileName}).toJson(QJsonDocument::Compact));
    const auto visible = QStringLiteral("Boolean(document.querySelector('#list tbody tr')) && "
        "document.querySelector('#stage .ttl').textContent.startsWith(%1[0])").arg(encodedName);
    QTRY_VERIFY_WITH_TIMEOUT(browserValue(screen, visible).toBool(), 60000);
    qInfo() << "First rows ms:" << timer.elapsed();
}

} // namespace

int main(int argc, char** argv) {
#ifdef Q_OS_WIN
    // The offscreen platform has no fonts of its own, which gives every control a wrong size.
    if (qEnvironmentVariableIsEmpty("QT_QPA_FONTDIR")) {
        qputenv("QT_QPA_FONTDIR", qgetenv("SystemRoot") + "/Fonts");
    }
#ifdef QT_DEBUG
    // The Chromium sandbox stops the page process of debug Qt builds. Release builds keep it on.
    qputenv("QTWEBENGINE_DISABLE_SANDBOX", "1");
#endif
#endif
    QApplication app(argc, argv);
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    app.setOrganizationName("BitSquashUiTest");
    app.setApplicationName("BitSquashUiTest");
    QSettings().setValue("welcomeShown", true);
    QSettings().setValue("favoriteFolders", QStringList());
    QSettings().setValue("sidebar", true);
    QSettings().setValue("preferences/prefs-general/show-icon-in-the-menu-bar", false);
    QSettings().setValue("preferences/prefs-advanced/log-detail", 1);
    QSettings().setValue("preferences/prefs-advanced/index-archives-in-spotlight", false);
    UiTests suite;
    const int result = QTest::qExec(&suite, argc, argv);
#if defined(Q_OS_WIN) && defined(QT_DEBUG)
    // Debug Qt builds can stop in a Chromium check while the page engine shuts down, after the last test.
    settings.remove();
    std::fflush(nullptr);
    // Unlike _Exit, this does not run the exit code of the DLLs, where Chromium can stop too.
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(result));
    return result;
#else
    return result;
#endif
}

#include "ui_tests.moc"
