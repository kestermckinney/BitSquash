#include "core/ArchiveAccess.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

// Runs the real command-line tool. BITSQUASH_SETTINGS_DIR keeps it away from the user's presets.
class CliTests : public QObject {
    Q_OBJECT

    struct Outcome {
        int code;
        QString output;
        QString errors;
    };

    QTemporaryDir temp_;
    QString path(const QString& name) const { return temp_.filePath(name); }

    Outcome run(const QStringList& arguments, const QByteArray& input = {}) const {
        QProcess process;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("BITSQUASH_SETTINGS_DIR", path("settings"));
        process.setProcessEnvironment(environment);
#ifdef Q_OS_WIN
        const auto executable = QStringLiteral("bitsquash-cli.exe");
#else
        const auto executable = QStringLiteral("bitsquash");
#endif
        process.start(QDir(QCoreApplication::applicationDirPath()).filePath(executable), arguments);
        process.write(input);
        process.closeWriteChannel();
        if (!process.waitForFinished(30000)) return {-1, {}, process.errorString()};
        return {process.exitCode(), QString::fromUtf8(process.readAllStandardOutput()),
                QString::fromUtf8(process.readAllStandardError())};
    }

    static bool write(const QString& name, const QByteArray& content) {
        QDir().mkpath(QFileInfo(name).absolutePath());
        QFile file(name);
        return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
    }

    static QStringList entries(const QString& archive, const std::string& password = {}) {
        auto opened = bs::ArchiveAccess::open(archive.toStdString(), password);
        if (!opened) return {QString::fromStdString(opened.error().message)};
        const auto listing = opened.value().entries();
        QStringList names;
        for (const auto& entry : listing.value()) if (!entry.isDirectory) names << QString::fromStdString(entry.path);
        names.sort();
        return names;
    }

private slots:
    void initTestCase() {
        QVERIFY(write(path("input/a.txt"), "alpha"));
        QVERIFY(write(path("input/sub/b.txt"), "beta"));
        QVERIFY(write(path("input/__MACOSX/junk"), "junk"));
        QVERIFY(write(path("other.txt"), "other"));
        const auto created = run({"compress", path("input"), path("other.txt"), "--out", path("sample.zip")});
        QVERIFY2(created.code == 0, qPrintable(created.errors));
    }

    void rejectsInvalidArguments_data() {
        QTest::addColumn<QStringList>("arguments");
        QTest::newRow("text level") << QStringList{"compress", "x", "--out", "y.zip", "--level", "abc"};
        QTest::newRow("trailing text") << QStringList{"compress", "x", "--out", "y.zip", "--level", "5x"};
        QTest::newRow("range") << QStringList{"compress", "x", "--out", "y.zip", "--level", "10"};
        QTest::newRow("negative") << QStringList{"compress", "x", "--out", "y.zip", "--level", "-1"};
        QTest::newRow("split") << QStringList{"compress", "x", "--out", "y.zip", "--split-size", "0"};
        QTest::newRow("no value") << QStringList{"extract", "x.zip", "--to"};
        QTest::newRow("option") << QStringList{"list", "x.zip", "--unknown"};
        QTest::newRow("command") << QStringList{"frobnicate"};
        QTest::newRow("preset") << QStringList{"compress", "x", "--out", "y.zip", "--preset", "No such preset"};
        QTest::newRow("rar") << QStringList{"compress", "x", "--out", "y.rar"};
    }
    void rejectsInvalidArguments() {
        QFETCH(QStringList, arguments);
        const auto result = run(arguments);
        QCOMPARE(result.code, 2);
        QVERIFY(!result.errors.isEmpty());
    }

    void reportsMissingSelection() {
        const auto missing = run({"extract", path("sample.zip"), "--to", path("missing"), "--files", "input/a.txt", "input/nope"});
        QCOMPARE(missing.code, 1);
        QVERIFY(missing.errors.contains("input/nope"));
        QVERIFY(!QFile::exists(path("missing")));
        const auto found = run({"extract", path("sample.zip"), "--destination", path("found"), "--files", "./input/sub/"});
        QVERIFY2(found.code == 0, qPrintable(found.errors));
        QVERIFY(QFile::exists(path("found/input/sub/b.txt")));
        QVERIFY(!QFile::exists(path("found/input/a.txt")));
    }

    void listsAndTests() {
        const auto list = run({"list", path("sample.zip"), "--json"});
        QCOMPARE(list.code, 0);
        QVERIFY(QJsonDocument::fromJson(list.output.toUtf8()).object().value("entries").toArray().size() >= 4);
        const auto info = run({"info", path("sample.zip"), "--json"});
        QCOMPARE(QJsonDocument::fromJson(info.output.toUtf8()).object().value("files").toInt(), 4);
        QCOMPARE(run({"test", path("sample.zip")}).code, 0);
        QVERIFY(write(path("broken.zip"), "not an archive"));
        QCOMPARE(run({"test", path("broken.zip")}).code, 1);
    }

    void quickLookGroupsPackages() {
#ifndef Q_OS_MACOS
        QSKIP("The preview helper needs macOS");
#endif
        QVERIFY(write(path("bundle/Tool.app/Contents/tool"), "12345"));
        QVERIFY(write(path("bundle/Tool.app/icon"), "123"));
        QVERIFY(write(path("bundle/notes.txt"), "1"));
        QCOMPARE(run({"compress", path("bundle"), "--out", path("bundle.zip")}).code, 0);
        const auto preview = [this](const QString& open) {
            QProcess process;
            process.setStandardInputFile(path("bundle.zip"));
            process.start(QDir(QCoreApplication::applicationDirPath()).filePath("bitsquash-preview"), {"zip", "0", "0", open});
            process.waitForFinished();
            QMap<QString, int> sizes;
            const auto listing = QJsonDocument::fromJson(process.readAllStandardOutput()).object();
            for (const auto& entry : listing.value("entries").toArray()) {
                sizes.insert(entry.toObject().value("path").toString(), entry.toObject().value("size").toInt());
            }
            return sizes;
        };
        const auto grouped = preview("0");
        QCOMPARE(grouped.keys(), (QStringList{"bundle", "bundle/Tool.app", "bundle/notes.txt"}));
        QCOMPARE(grouped.value("bundle/Tool.app"), 8);
        QVERIFY(preview("1").contains("bundle/Tool.app/Contents/tool"));
    }

    void unicodePathsRoundTrip() {
        const auto input = path(QStringLiteral("\u65e5\u672c\u8a9e/\u00e9.txt"));
        const auto archive = path(QStringLiteral("\u3042\u308a\u304c\u3068\u3046.zip"));
        const auto destination = path(QStringLiteral("\u03b4\u03bf\u03ba\u03b9\u03bc\u03ae"));
        QVERIFY(write(input, "unicode content"));
        const auto saved = run({"compress", input, "--out", archive});
        QVERIFY2(saved.code == 0, qPrintable(saved.errors));
        const auto extracted = run({"extract", archive, "--to", destination});
        QVERIFY2(extracted.code == 0, qPrintable(extracted.errors));
        QVERIFY(QFile::exists(destination + QStringLiteral("/\u00e9.txt")));
    }

    void readsPasswordFromInput() {
        QCOMPARE(run({"compress", path("other.txt"), "--out", path("locked.zip"), "--password-stdin"}, "secret\n").code, 0);
        QCOMPARE(run({"test", path("locked.zip"), "--password-stdin"}, "wrong\n").code, 1);
        QCOMPARE(run({"test", path("locked.zip"), "--password-stdin"}, "secret\n").code, 0);
    }

    void savePresets() {
        const auto normal = run({"compress", path("input"), "--out", path("normal.zip"), "--preset", "zip for anyone"});
        QVERIFY2(normal.code == 0, qPrintable(normal.errors));
        // The preset leaves out system clutter files.
        QCOMPARE(entries(path("normal.zip")), (QStringList{"input/a.txt", "input/sub/b.txt"}));
        const auto split = run({"compress", path("input"), "--out", path("split.zip"), "--preset", "Split for upload"});
        QVERIFY2(split.code == 0, qPrintable(split.errors));
        QVERIFY(QFile::exists(path("split.zip.001")));
        const auto locked = run({"compress", path("input"), "--out", path("locked.7z"), "--preset", "Encrypted 7z"});
        QCOMPARE(locked.code, 2);
        QVERIFY(locked.errors.contains("password"));
        const auto each = run({"compress", path("input"), path("other.txt"), "--out", path("each"), "--preset", "One zip per item"});
        QVERIFY2(each.code == 0, qPrintable(each.errors));
        QVERIFY(QFile::exists(path("each/input.zip")) && QFile::exists(path("each/other.txt.zip")));
        const auto backup = run({"compress", path("input"), "--out", path("backup.tar.zst"), "--preset", "Small backup"});
        QVERIFY2(backup.code == 0, qPrintable(backup.errors));
        QCOMPARE(entries(path("backup.tar.zst")), (QStringList{"input/a.txt", "input/sub/b.txt"}));
    }

    void leavesOutSystemClutter() {
        const auto base = path("clutter");
        QVERIFY(write(base + "/keep.txt", "keep"));
        QVERIFY(write(base + "/Thumbs.db", "thumb"));
        QVERIFY(write(base + "/desktop.ini", "ini"));
        QVERIFY(write(base + "/lost+found/old", "old"));
        QVERIFY(write(base + "/aquota.user", "quota"));
        QVERIFY(write(base + "/__MACOSX/junk", "junk"));
        QVERIFY(write(base + "/.DS_Store", "store"));
        QVERIFY(write(base + "/.directory", "kde"));
        const auto preset = run({"compress", base, "--out", path("clutter-preset.zip"), "--preset", "Zip for anyone"});
        QVERIFY2(preset.code == 0, qPrintable(preset.errors));
        QCOMPARE(entries(path("clutter-preset.zip")), QStringList{"clutter/keep.txt"});
        for (const auto& flag : {"--remove-system-clutter-files", "--remove-mac-only-files"}) {
            const auto archive = path(QString("clutter-%1.zip").arg(QString(flag).mid(2)));
            const auto result = run({"compress", base, "--out", archive, flag, "--include-hidden"});
            QVERIFY2(result.code == 0, qPrintable(result.errors));
            QCOMPARE(entries(archive), QStringList{"clutter/keep.txt"});
        }
    }

    void extractPresets() {
        // Two top-level items get their own folder.
        const auto tidy = run({"extract", path("sample.zip"), "--to", path("tidy"), "--preset", "Unpack and tidy"});
        QVERIFY2(tidy.code == 0, qPrintable(tidy.errors));
        QVERIFY(QFile::exists(path("tidy/sample/input/a.txt")));
        QVERIFY(!QFile::exists(path("tidy/sample/input/__MACOSX")));
        QVERIFY(QFile::exists(path("sample.zip")));
        // One top-level item does not.
        const auto single = run({"extract", path("normal.zip"), "--to", path("single"), "--preset", "Unpack and tidy"});
        QCOMPARE(single.code, 0);
        QVERIFY(QFile::exists(path("single/input/a.txt")));
        // A partial extraction must never discard the archive.
        const auto partial = run({"extract", path("sample.zip"), "--to", path("partial"), "--preset",
                                  "Unpack and trash archive", "--files", "other.txt"});
        QCOMPARE(partial.code, 0);
        QVERIFY(partial.errors.contains("left in place"));
        QVERIFY(QFile::exists(path("sample.zip")));
        const auto flat = run({"extract", path("normal.zip"), "--to", path("flat"), "--preset", "Flat to Desktop"});
        QCOMPARE(flat.code, 0);
        QVERIFY(QFile::exists(path("flat/b.txt")));
    }

    void usesCustomPresetFilter() {
        QDir().mkpath(path("settings"));
        {
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, path("settings"));
            QSettings settings(QSettings::IniFormat, QSettings::UserScope, "BitSquash", "BitSquash");
            settings.setValue("archiveFilters", QVariantList{QVariantMap{{"id", "notes"}, {"name", "Notes"},
                {"expression", QVariantMap{{"field", 0}, {"op", 4}, {"value", "b.txt"}}}}});
            settings.setValue("preferences/prefs-save-presets/builtin-0/filter-id", "notes");
        }
        const auto result = run({"compress", path("input"), "--out", path("custom.zip"), "--preset", "Zip for anyone"});
        QVERIFY2(result.code == 0, qPrintable(result.errors));
        QCOMPARE(entries(path("custom.zip")), QStringList{"input/a.txt"});
        QVERIFY(QDir(path("settings")).removeRecursively());
    }
};

QTEST_GUILESS_MAIN(CliTests)
#include "cli_tests.moc"
