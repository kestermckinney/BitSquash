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

#include <filesystem>
#include <fstream>
#include <set>

namespace {

QVariant browserValue(QWebEngineView* screen, const QString& script) {
    QEventLoop loop;
    auto result = std::make_shared<QVariant>();
    const QPointer<QEventLoop> lifetime(&loop);
    QTimer::singleShot(1000, &loop, &QEventLoop::quit);
    screen->page()->runJavaScript(script, [lifetime, result](const QVariant& value) {
        *result = value;
        if (lifetime) lifetime->quit();
    });
    loop.exec();
    return *result;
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
    void settingsPageShowsStoredValues();
    void everySettingHasAnEffect();
    void namingAndEncodingSettings();
    void packagesStayClosed();
    void clickRunsActionWhenChosen();
    void documentsExtractAtOnceWhenChosen();
    void speedSettingsReachTheJob();
    void choosesFinderFolders();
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
    void everyArchiveButtonHasHelp();
    void everySettingsButtonHasHelp();
    void everyDialogButtonHasHelp();
    void helpKeepsOtherMessages();
    void saveFieldsShowTheirText();
    void helpPageIsComplete();
    void helpButtonOpensItsTopic();
    void scrollsAndSearchesLargeListings();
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
        "@at.txt", "-dash.txt", "st*r.txt", "\"quoted\"", " spaces "};
    const fs::path source = temp.filePath("names").toStdString();
    fs::create_directories(source);
    for (const auto& name : names) std::ofstream(source / name) << "data " << name;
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
        std::ifstream file(fs::path(temp.filePath("out").toStdString()) / "names" / name);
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

void UiTests::sevenZipLinksAndPermissions() {
    if (bs::sevenZipExecutable().isEmpty()) QSKIP("7-Zip console tool not bundled");
    namespace fs = std::filesystem;
    QTemporaryDir temp;
    const fs::path root = temp.path().toStdString();
    QVERIFY(writeText(temp.filePath("input/bin/run.sh"), "#!/bin/sh\n"));
    QVERIFY(writeText(temp.filePath("input/plain.txt"), "plain"));
    fs::permissions(root / "input/bin/run.sh", fs::perms(0755));
    fs::create_symlink("bin/run.sh", root / "input/link");
    fs::create_symlink("bin", root / "input/folder");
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
        QVERIFY(QFileInfo(QString::fromStdString((output / "input/bin/run.sh").string())).isExecutable());
        QVERIFY(!QFileInfo(QString::fromStdString((output / "input/plain.txt").string())).isExecutable());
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
    QSignalSpy previews(&screen, &bs::ArchiveScreen::previewRequested);
    QTRY_VERIFY(browserValue(&screen, "document.querySelector('#stage h3')?.textContent === 'Drop files here'").toBool());
    QVERIFY(browserValue(&screen, "getComputedStyle(document.querySelector('#rail')).display === 'none'").toBool());
    QVERIFY(browserValue(&screen, R"JS(document.querySelector('[data-act="command:add-files"]').click(); true)JS").toBool());
    QTRY_COMPARE(actions.size(), 1);
    QCOMPARE(actions.takeFirst().at(0).toString(), QStringLiteral("add-files"));
    QCOMPARE(previews.size(), 0);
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

void UiTests::settingsPageShowsStoredValues() {
    QSettings settings;
    settings.beginGroup("preferences");
    settings.setValue("prefs-quick-look/kind", true);
    settings.setValue("prefs-quick-look/size", false);
    settings.setValue("prefs-quick-look/size-in-mb", 42);
    QWidget parent;
    auto* view = openSettings(parent, "prefs-quick-look");
    QVERIFY(view);
    const auto field = [](const QString& key) {
        return QStringLiteral("document.querySelector('[data-preference-key=\"prefs-quick-look/%1\"]')").arg(key);
    };
    QTRY_COMPARE(browserValue(view, field("kind") + ".checked"), QVariant(true));
    QTRY_COMPARE(browserValue(view, field("size") + ".checked"), QVariant(false));
    QTRY_COMPARE(browserValue(view, field("size-in-mb") + ".value").toString(), "42");
    // Changing the control must write the key that the Quick Look extension reads.
    browserValue(view, "(() => { const f = " + field("size-in-mb") + "; f.value = 77; f.dispatchEvent(new Event('input')); return 1; })()");
    QTRY_COMPARE(QSettings().value("preferences/prefs-quick-look/size-in-mb").toInt(), 77);
    settings.remove("prefs-quick-look");
}

// Each control in Settings must be listed here together with the code that reads it.
// Hide a control in installBitSquashPreferences() until it does something.
void UiTests::everySettingHasAnEffect() {
    const QMap<QString, QStringList> handled{
        {"prefs-general", {"open-an-empty-archive-window", "open-the-drop-bar", "quit-when-the-last-window-closes",
            "show-icon-in-the-menu-bar", "always-use-direct-mode", "extract-at-once-when-opened-from-finder",
            "mac-only-files-when-adding", "file-edited-in-another-app", "if-a-file-exists", "if-a-folder-exists",
            "check-automatically", "include-early-versions", "update-feed"}},
        {"prefs-save-presets", {"use-as-default", "name", "save-to", "format", "encryption", "remove-mac-only-files", "file-name",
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
        {"prefs-quick-look", {"date-modified", "size", "packed-size", "ratio", "kind", "attributes", "open-packages-like-folders",
            "show-hidden-files", "skip-tar-files-over", "size-in-mb"}},
        {"prefs-finder", {"menu-when-i-right-click", "icon-beside-the-menu", "show-progress-on-files", "only-the-default-action",
            "extra-actions-open-test-collect-checksums", "always-list-both-kinds-of-preset", "only-work-in-these-folders"}},
        {"prefs-advanced", {"jobs-at-once", "threads-per-job", "run-at-low-priority", "log-detail", "delete-old-logs", "temporary-folder",
            "old-zip-text", "one-click-runs-save-extract-and-view-hold-for-menu", "show-notifications", "open-the-queue-when-a-job-starts",
            "say-today-and-yesterday", "show-sizes-in-kib-mib-and-gib", "drop-numbers-at-the-end-of-names", "drop-the-extension",
            "start-the-save-dialog-with-the-default-preset", "do-not-quarantine-extracted-apps"}},
    };
    const QMap<QString, QStringList> buttons{
        {"prefs-save-presets", {"+", "−"}}, {"prefs-extract-presets", {"+", "−"}}, {"prefs-filtering", {"+", "−", "Edit…"}},
        {"prefs-archive-types", {"Choose Default Archive Types…"}}, {"prefs-files", {"Edit Double-click Rules…"}},
        {"prefs-passwords", {"Change master password…"}},
        {"prefs-places", {"Edit Favorite Folders…", "Restore defaults"}}, {"prefs-finder", {"+", "−"}}, {"prefs-advanced", {"Choose…"}},
    };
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

void UiTests::clickRunsActionWhenChosen() {
    bs::ArchiveScreen screen;
    screen.show();
    QSignalSpy actions(&screen, &bs::ArchiveScreen::archiveAction);
    screen.setArchive({{"title", "Quick"}, {"entries", QJsonArray{QJsonObject{{"p", "a.txt"}, {"k", "File"}, {"m", ""}, {"s", 1}, {"c", 1}, {"r", 100}}}}});
    const QString button = "document.querySelector('[data-act=\"menu:extract\"]')";
    const QString menuOpen = "Boolean(document.querySelector('[data-act=\"command:extract-desktop\"]'))";
    QTRY_VERIFY(browserValue(&screen, "Boolean(" + button + ")").toBool());
    browserValue(&screen, button + ".click(); true");
    QTRY_VERIFY(browserValue(&screen, menuOpen).toBool());
    browserValue(&screen, button + ".click(); true");
    QTRY_VERIFY(!browserValue(&screen, menuOpen).toBool());
    QCOMPARE(actions.size(), 0);
    screen.viewCommand("quick-clicks=true");
    browserValue(&screen, button + ".click(); true");
    QTRY_COMPARE(actions.size(), 1);
    QCOMPARE(actions.takeFirst().at(0).toString(), "extract");
    // Holding the button still opens the menu.
    browserValue(&screen, button + ".dispatchEvent(new PointerEvent('pointerdown', {bubbles: true})); true");
    QTRY_VERIFY(browserValue(&screen, menuOpen).toBool());
    QCOMPARE(actions.size(), 0);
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

void UiTests::choosesFinderFolders() {
    const QString key = "preferences/prefs-finder/folders";
    QSettings().setValue(key, QStringList{"/one", "/two"});
    QWidget parent;
    auto* view = openSettings(parent, "prefs-finder");
    QVERIFY(view);
    const QString names = "[...document.querySelectorAll('[data-finder-folder]')].map(row => row.textContent).join()";
    QTRY_COMPARE(browserValue(view, names).toString(), "/one,/two");
    browserValue(view, "document.querySelectorAll('[data-finder-folder]')[1].click(); true");
    browserValue(view, "[...document.querySelectorAll('#stage button.b')].find(b => b.textContent === '−').click(); true");
    QTRY_COMPARE(browserValue(view, names).toString(), "/one");
    QTRY_COMPARE(QSettings().value(key).toStringList(), QStringList{"/one"});
    QSettings().remove("preferences/prefs-finder");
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
        for (auto* action : window.findChildren<QAction*>()) if (action->text() == title) { action->trigger(); return true; }
        return false;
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
        for (auto* menu : window.findChildren<QMenu*>()) {
            if (menu->title() != "Favorite Folders") continue;
            QMetaObject::invokeMethod(menu, "aboutToShow");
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
    QVERIFY(writeText(file, "x"));
    const auto encoded = QString::fromLatin1(QUrl::toPercentEncoding(file, "/"));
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
#ifdef Q_OS_MACOS
    // The vault of the test app lives in its own folder.
    const auto folder = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QVERIFY(folder.contains("BitSquashUiTest"));
    bs::PasswordVault vault;
    QCOMPARE(vault.reset(), QString());
    QVERIFY(!vault.exists());
    QVERIFY(!vault.changePassword("old", "new").isEmpty());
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
    for (const auto* menu : {"save", "extract", "move", "view", "del"}) {
        browserValue(screen, QStringLiteral("document.querySelector('[data-act=\"menu:%1\"]').click(); true").arg(menu));
        QTRY_VERIFY(browserValue(screen, "Boolean(document.querySelector('#stage .menu.pop'))").toBool());
        missing << withoutHelp(screen, "#stage .menu.pop button", &count);
        browserValue(screen, QStringLiteral("document.querySelector('[data-act=\"menu:%1\"]').click(); true").arg(menu));
    }
    browserValue(screen, "document.querySelector('#list th').dispatchEvent(new MouseEvent('contextmenu', {bubbles: true})); true");
    missing << withoutHelp(screen, "#columns-menu button", &count);
    missing.removeDuplicates();
    QVERIFY(count > 100);
    QVERIFY2(missing.isEmpty(), qPrintable(missing.join('\n')));

    // The text really reaches the status bar, and leaves it again.
    const auto hover = [&](const QString& selector) {
        browserValue(screen, QStringLiteral("document.querySelector('%1').dispatchEvent(new MouseEvent('mouseover', {bubbles: true})); true").arg(selector));
    };
    hover("[aria-label=\"Test\"] svg");
    QTRY_COMPARE(window.statusBar()->currentMessage(), bs::helpText("test"));
    hover("[data-recent]");
    QTRY_COMPARE(window.statusBar()->currentMessage(), "Open /tmp/old.zip");
    hover("#stage .ttl");
    QTRY_VERIFY(window.statusBar()->currentMessage().isEmpty());
}

void UiTests::everySettingsButtonHasHelp() {
    QSettings().setValue("preferences/prefs-finder/folders", QStringList{"/tmp"});
    QSettings().setValue("preferences/prefs-extract-presets/builtin-0/extract-to", 4);
    QWidget parent;
    auto* view = openSettings(parent, "prefs-general");
    QVERIFY(view);
    QStringList missing;
    int count = 0;
    for (const auto* page : {"prefs-general", "prefs-save-presets", "prefs-extract-presets", "prefs-filtering", "prefs-archive-types",
                             "prefs-files", "prefs-passwords", "prefs-places", "prefs-quick-look", "prefs-finder", "prefs-advanced"}) {
        browserValue(view, QStringLiteral("location.hash = '%1'; true").arg(page));
        QTest::qWait(60);
        QCOMPARE(browserValue(view, "location.hash").toString(), QStringLiteral("#") + page);
        for (const auto& text : withoutHelp(view, "#stage button, #stage a, #stage select[aria-label$=\" actions\"]", &count)) missing << page + (": " + text);
    }
    QSettings().remove("preferences/prefs-finder/folders");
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
        for (auto* button : dialog->findChildren<QPushButton*>()) {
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
    for (const auto* title : {"New Archive…", "Extract…", "ZIP for Anyone…", "Manage Archive Filters…", "Favorite Folders…", "Checksums…",
                              "Drop Bar", "Operations Queue", "Transcript", "Welcome…"}) run(QString::fromUtf8(title));
    QVERIFY2(missing.isEmpty(), qPrintable(missing.join('\n')));
    QVERIFY2(seen.size() >= 9, qPrintable(QStringList(seen.begin(), seen.end()).join(", ")));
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
    bs::chooseSave(nullptr, {temp.filePath("a.txt")}, true, true, {});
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
    QTRY_VERIFY(browserValue(view, "document.fonts.check('700 20px Gabarito') && "
        "[...document.querySelectorAll('article:not([hidden]) img')].every(i => i.naturalWidth > 0)").toBool());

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
    QApplication app(argc, argv);
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    app.setOrganizationName("BitSquashUiTest");
    app.setApplicationName("BitSquashUiTest");
    QSettings().setValue("welcomeShown", true);
    QSettings().setValue("favoriteFolders", QStringList());
    QSettings().setValue("preferences/prefs-general/show-icon-in-the-menu-bar", false);
    QSettings().setValue("preferences/prefs-advanced/log-detail", 1);
    QSettings().setValue("preferences/prefs-advanced/index-archives-in-spotlight", false);
    UiTests suite;
    return QTest::qExec(&suite, argc, argv);
}

#include "ui_tests.moc"
