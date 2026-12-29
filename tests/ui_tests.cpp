#include "engine/ArchiveReader.h"
#include "core/ArchiveAccess.h"
#include "core/ArchiveNames.h"
#include <zip.h>
#include "core/EditableArchive.h"
#include "ui/ArchiveFilters.h"
#include "ui/ChecksumsDialog.h"
#include "ui/ArchiveScreen.h"
#include "ui/MainWindow.h"
#include "ui/OperationsQueue.h"
#include "ui/PreferencesDialog.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QEventLoop>
#include <QTimer>
#include <QPointer>
#include <QWebEnginePage>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>
#include <QTabBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QVariant browserValue(bs::ArchiveScreen* screen, const QString& script) {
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
    void runsCustomArchiveHelper();
    void savesFilteredLayout();
    void refusesRenamedPathCollision();
    void appliesLegacyZipEncoding();
    void stagesExtractFolderReplacement();
    void validatesExtraSaveParameters();
    void matchesExtendedFilterRules();
    void movesArchiveToFavoriteFolder();
    void finderSelectionPrefillsNewArchive();
    void quitOnLastWindowSettingAppliesImmediately();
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

void UiTests::runsCustomArchiveHelper() {
    QTemporaryDir temp;
    const auto helperPath = temp.filePath("fixture-helper");
    QFile helper(helperPath);
    QVERIFY(helper.open(QIODevice::WriteOnly));
    QVERIFY(helper.write(R"script(#!/bin/sh
case "$1" in
list) printf '%s' '{"entries":[{"path":"folder/test.txt","size":4,"directory":false}]}' ;;
read) test "$3" = 'folder/test.txt' && printf 'test' ;;
test) test -f "$2" ;;
*) exit 1 ;;
esac
)script") > 0);
    helper.close();
    QVERIFY(helper.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    const QJsonObject definition{{"name", "Fixture Helper"}, {"extension", "bsfixture"}, {"executable", helperPath},
        {"listArguments", QJsonArray{"list", "{archive}"}}, {"readArguments", QJsonArray{"read", "{archive}", "{entry}"}},
        {"testArguments", QJsonArray{"test", "{archive}"}}};
    QVERIFY(bs::parseArchiveHelper(definition));
    QSettings settings;
    settings.setValue("archiveHelperDefinitions", QVariantList{QJsonDocument(definition).toJson()});
    const auto path = temp.filePath("fixture.bsfixture");
    QFile fixture(path);
    QVERIFY(fixture.open(QIODevice::WriteOnly));
    fixture.close();
    auto archive = bs::ArchiveAccess::open(path.toStdString());
    QVERIFY2(archive, archive ? "" : archive.error().message.c_str());
    QCOMPARE(archive.value().formatName(), "Fixture Helper");
    QVERIFY(archive.value().test({}));
    auto extracted = archive.value().extract(temp.filePath("out").toStdString(), {});
    QVERIFY2(extracted, extracted.error.message.c_str());
    QFile output(temp.filePath("out/folder/test.txt"));
    QVERIFY(output.open(QIODevice::ReadOnly));
    QCOMPARE(output.readAll(), QByteArray("test"));
    settings.remove("archiveHelperDefinitions");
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
