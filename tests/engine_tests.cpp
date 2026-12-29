#include "engine/ArchiveReader.h"

#include <zip.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace bs;

namespace {

void writeFile(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool containsEntry(const std::vector<ArchiveEntry>& entries, const std::string& path) {
    return std::any_of(entries.begin(), entries.end(),
                       [&](const ArchiveEntry& e) { return e.path == path; });
}

const ArchiveEntry* findEntry(const std::vector<ArchiveEntry>& entries, const std::string& path) {
    for (const auto& e : entries) {
        if (e.path == path) return &e;
    }
    return nullptr;
}

} // namespace

class EngineTests : public QObject {
    Q_OBJECT
private slots:
    void createAddExtractRoundTrip();
    void compressionLevels();
    void passwordProtected();
    void zipSlipRejected();
    void mutateExistingArchive();
    void renameEncryptedEntryAndSaveEmptyZip();
    void archiveComment();
    void invalidArchive();
    void archiveDestinationInsideSource();
    void splitArchiveRoundTrip();
    void extractionConflictRules();
    void changeArchivePassword();
};

void EngineTests::createAddExtractRoundTrip() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const fs::path root = tmp.path().toStdString();

    writeFile(root / "source" / "a.txt", "hello world\n");
    writeFile(root / "source" / "sub" / "b.bin", std::string("\0\1\2\3binary\0", 13));
    writeFile(root / "source" / ".hidden", "secret");
    fs::create_directories(root / "source" / "empty");

    const fs::path archivePath = root / "out" / "test.zip";
    fs::create_directories(archivePath.parent_path());

    {
        auto archive = ZipArchive::create(archivePath.string());
        QVERIFY2(archive.ok(), archive.ok() ? "" : archive.error().message.c_str());
        AddOptions options;
        options.compressionLevel = 6;
        Status st = archive.value().addPath((root / "source").string(), "Folder", options);
        QVERIFY2(st, st.error.message.c_str());
        st = archive.value().save();
        QVERIFY2(st, st.error.message.c_str());
    }

    auto opened = ZipArchive::open(archivePath.string());
    QVERIFY2(opened.ok(), opened.ok() ? "" : opened.error().message.c_str());

    auto list = opened.value().entries();
    QVERIFY2(list.ok(), list.ok() ? "" : list.error().message.c_str());
    QVERIFY(containsEntry(list.value(), "Folder/a.txt"));
    QVERIFY(containsEntry(list.value(), "Folder/sub/b.bin"));
    QVERIFY(containsEntry(list.value(), "Folder/empty"));
    QVERIFY(!containsEntry(list.value(), "Folder/.hidden"));

    auto stats = opened.value().stats();
    QVERIFY(stats.ok());
    QCOMPARE(stats.value().fileCount, std::uint64_t(2));
    QVERIFY(stats.value().folderCount >= 2);

    auto data = opened.value().readEntry("Folder/a.txt");
    QVERIFY2(data.ok(), data.ok() ? "" : data.error().message.c_str());
    QCOMPARE(std::string(data.value().begin(), data.value().end()), std::string("hello world\n"));

    auto missing = opened.value().readEntry("Folder/nope.txt");
    QVERIFY(!missing.ok());

    Status test = opened.value().test();
    QVERIFY2(test, test.error.message.c_str());

    const fs::path extractDir = root / "extracted";
    ExtractOptions extract;
    Status ex = opened.value().extract(extractDir.string(), extract);
    QVERIFY2(ex, ex.error.message.c_str());
    QCOMPARE(readFile(extractDir / "Folder" / "a.txt"), std::string("hello world\n"));
    QCOMPARE(readFile(extractDir / "Folder" / "sub" / "b.bin"),
             std::string("\0\1\2\3binary\0", 13));
    QVERIFY(fs::is_directory(extractDir / "Folder" / "empty"));

    // Extract only selected entries.
    const fs::path selectedDir = root / "selected";
    ExtractOptions sel;
    sel.onlyPaths = {"Folder/sub/b.bin"};
    Status ex2 = opened.value().extract(selectedDir.string(), sel);
    QVERIFY2(ex2, ex2.error.message.c_str());
    QVERIFY(fs::exists(selectedDir / "Folder" / "sub" / "b.bin"));
    QVERIFY(!fs::exists(selectedDir / "Folder" / "a.txt"));

    // Flat extraction drops directories.
    const fs::path flatDir = root / "flat";
    ExtractOptions flat;
    flat.keepDirectoryStructure = false;
    Status ex3 = opened.value().extract(flatDir.string(), flat);
    QVERIFY2(ex3, ex3.error.message.c_str());
    QVERIFY(fs::exists(flatDir / "a.txt"));
    QVERIFY(fs::exists(flatDir / "b.bin"));
}

void EngineTests::compressionLevels() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const fs::path root = tmp.path().toStdString();
    // Repetitive data compresses well at high levels.
    const std::string payload(100000, 'A');
    writeFile(root / "data.txt", payload);

    for (int level : {0, 1, 9}) {
        const fs::path archivePath = root / ("l" + std::to_string(level) + ".zip");
        auto archive = ZipArchive::create(archivePath.string());
        QVERIFY(archive.ok());
        AddOptions options;
        options.compressionLevel = level;
        Status st = archive.value().addFile("data.txt", (root / "data.txt").string(), options);
        QVERIFY2(st, st.error.message.c_str());
        st = archive.value().save();
        QVERIFY2(st, st.error.message.c_str());

        auto opened = ZipArchive::open(archivePath.string());
        QVERIFY(opened.ok());
        auto list = opened.value().entries();
        QVERIFY(list.ok());
        const ArchiveEntry* entry = findEntry(list.value(), "data.txt");
        QVERIFY(entry != nullptr);
        QCOMPARE(entry->size, std::uint64_t(payload.size()));
        if (level == 0) {
            QCOMPARE(entry->compressedSize, std::uint64_t(payload.size()));
        } else {
            QVERIFY(entry->compressedSize < entry->size / 10);
        }
        auto data = opened.value().readEntry("data.txt");
        QVERIFY(data.ok());
        QCOMPARE(data.value().size(), payload.size());
    }
}

void EngineTests::passwordProtected() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const fs::path root = tmp.path().toStdString();
    writeFile(root / "secret.txt", "classified");
    const fs::path archivePath = root / "encrypted.zip";

    {
        auto archive = ZipArchive::create(archivePath.string());
        QVERIFY(archive.ok());
        AddOptions options;
        options.password = "hunter2";
        Status st = archive.value().addFile("secret.txt", (root / "secret.txt").string(), options);
        QVERIFY2(st, st.error.message.c_str());
        st = archive.value().save();
        QVERIFY2(st, st.error.message.c_str());
    }

    auto opened = ZipArchive::open(archivePath.string());
    QVERIFY(opened.ok());
    auto list = opened.value().entries();
    QVERIFY(list.ok());
    const ArchiveEntry* entry = findEntry(list.value(), "secret.txt");
    QVERIFY(entry != nullptr);
    QVERIFY(entry->isEncrypted);

    auto noPassword = opened.value().readEntry("secret.txt");
    QVERIFY(!noPassword.ok());
    QCOMPARE(noPassword.error().code, ZIP_ER_NOPASSWD);

    auto wrong = opened.value().readEntry("secret.txt", "wrong");
    QVERIFY(!wrong.ok());

    auto right = opened.value().readEntry("secret.txt", "hunter2");
    QVERIFY2(right.ok(), right.ok() ? "" : right.error().message.c_str());
    QCOMPARE(std::string(right.value().begin(), right.value().end()), std::string("classified"));

    const fs::path outDir = root / "out";
    ExtractOptions extract;
    extract.password = "hunter2";
    Status ex = opened.value().extract(outDir.string(), extract);
    QVERIFY2(ex, ex.error.message.c_str());
    QCOMPARE(readFile(outDir / "secret.txt"), std::string("classified"));

    Status test = opened.value().test("hunter2");
    QVERIFY2(test, test.error.message.c_str());
    QVERIFY(!opened.value().test("wrong").success);
}

void EngineTests::zipSlipRejected() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const fs::path root = tmp.path().toStdString();
    const fs::path archivePath = root / "evil.zip";

    int err = 0;
    zip_t* zip = zip_open(archivePath.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
    QVERIFY(zip != nullptr);
    const char* payload = "pwned";
    zip_source_t* src = zip_source_buffer(zip, payload, std::strlen(payload), 0);
    QVERIFY(zip_file_add(zip, "../evil.txt", src, 0) >= 0);
    zip_source_t* src2 = zip_source_buffer(zip, "ok", 2, 0);
    QVERIFY(zip_file_add(zip, "safe/ok.txt", src2, 0) >= 0);
    QCOMPARE(zip_close(zip), 0);

    auto opened = ZipArchive::open(archivePath.string());
    QVERIFY(opened.ok());
    const fs::path outDir = root / "dest";
    ExtractOptions options;
    Status ex = opened.value().extract(outDir.string(), options);
    QVERIFY(!ex);
    QVERIFY(!fs::exists(root / "evil.txt"));
    QVERIFY(!fs::exists(outDir.parent_path() / "evil.txt"));
}

void EngineTests::mutateExistingArchive() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const fs::path root = tmp.path().toStdString();
    writeFile(root / "a.txt", "alpha");
    writeFile(root / "b.txt", "beta");
    writeFile(root / "c.txt", "gamma");
    const fs::path archivePath = root / "edit.zip";

    {
        auto archive = ZipArchive::create(archivePath.string());
        QVERIFY(archive.ok());
        QVERIFY(archive.value().addFile("a.txt", (root / "a.txt").string()));
        QVERIFY(archive.value().addFile("b.txt", (root / "b.txt").string()));
        Status st = archive.value().save();
        QVERIFY2(st, st.error.message.c_str());
    }

    {
        auto archive = ZipArchive::openWritable(archivePath.string());
        QVERIFY2(archive.ok(), archive.ok() ? "" : archive.error().message.c_str());
        QVERIFY(archive.value().isOpen());
        QVERIFY(!archive.value().isReadOnly());
        Status st = archive.value().addFile("c.txt", (root / "c.txt").string());
        QVERIFY2(st, st.error.message.c_str());
        st = archive.value().removeEntry("a.txt");
        QVERIFY2(st, st.error.message.c_str());
        st = archive.value().renameEntry("b.txt", "renamed/b.txt");
        QVERIFY2(st, st.error.message.c_str());
        st = archive.value().save();
        QVERIFY2(st, st.error.message.c_str());
    }

    auto opened = ZipArchive::open(archivePath.string());
    QVERIFY(opened.ok());
    auto list = opened.value().entries();
    QVERIFY(list.ok());
    QVERIFY(!containsEntry(list.value(), "a.txt"));
    QVERIFY(containsEntry(list.value(), "c.txt"));
    QVERIFY(containsEntry(list.value(), "renamed/b.txt"));
    auto renamed = opened.value().readEntry("renamed/b.txt");
    QVERIFY(renamed.ok());
    QCOMPARE(std::string(renamed.value().begin(), renamed.value().end()), std::string("beta"));
}

void EngineTests::archiveComment() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const fs::path root = tmp.path().toStdString();
    writeFile(root / "a.txt", "alpha");
    const fs::path archivePath = root / "comment.zip";

    {
        auto archive = ZipArchive::create(archivePath.string());
        QVERIFY(archive.ok());
        QVERIFY(archive.value().addFile("a.txt", (root / "a.txt").string()));
        Status st = archive.value().setComment("Spring plan");
        QVERIFY2(st, st.error.message.c_str());
        st = archive.value().save();
        QVERIFY2(st, st.error.message.c_str());
    }
    {
        auto opened = ZipArchive::open(archivePath.string());
        QVERIFY(opened.ok());
        auto comment = opened.value().comment();
        QVERIFY(comment.ok());
        QCOMPARE(comment.value(), std::string("Spring plan"));
    }
    {
        auto opened = ZipArchive::openWritable(archivePath.string());
        QVERIFY(opened.ok());
        QVERIFY(opened.value().setComment("Updated"));
        QVERIFY(opened.value().save());
    }
    auto reopened = ZipArchive::open(archivePath.string());
    QVERIFY(reopened.ok());
    auto comment = reopened.value().comment();
    QVERIFY(comment.ok());
    QCOMPARE(comment.value(), std::string("Updated"));
}

void EngineTests::invalidArchive() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const fs::path root = tmp.path().toStdString();
    writeFile(root / "notzip.zip", "this is not a zip file");
    auto opened = ZipArchive::open((root / "notzip.zip").string());
    QVERIFY(!opened.ok());
    QVERIFY(!opened.error().message.empty());

    auto missing = ZipArchive::open((root / "missing.zip").string());
    QVERIFY(!missing.ok());
}

void EngineTests::archiveDestinationInsideSource() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const fs::path root = tmp.path().toStdString();
    const auto input = root / "input";
    writeFile(input / "file.txt", "payload");
    const auto output = input / "output.zip";
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto created = createArchiveFile(output, {input}, ArchiveFormat::Zip);
        QVERIFY2(created, created.error.message.c_str());
        auto archive = ArchiveReader::open(output.string());
        QVERIFY(archive.ok());
        auto entries = archive.value().entries();
        QVERIFY(entries.ok());
        QVERIFY(containsEntry(entries.value(), "input/file.txt"));
        QVERIFY(!containsEntry(entries.value(), "input/output.zip"));
    }
}

void EngineTests::renameEncryptedEntryAndSaveEmptyZip() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const fs::path root = tmp.path().toStdString();
    writeFile(root / "source", "encrypted payload");
    const auto path = (root / "edit.zip").string();
    auto created = ZipArchive::create(path);
    QVERIFY(created.ok());
    AddOptions options;
    options.password = "test password";
    QVERIFY(created.value().addFile("old.txt", (root / "source").string(), options));
    QVERIFY(created.value().save());
    auto editable = ZipArchive::openWritable(path);
    QVERIFY(editable.ok());
    QVERIFY(editable.value().renameEntry("old.txt", "new.txt"));
    QVERIFY(editable.value().save());

    auto renamed = ZipArchive::openWritable(path);
    QVERIFY(renamed.ok());
    QVERIFY(!renamed.value().readEntry("new.txt"));
    const auto content = renamed.value().readEntry("new.txt", options.password);
    QVERIFY(content.ok());
    QCOMPARE(std::string(content.value().begin(), content.value().end()), std::string("encrypted payload"));
    QVERIFY(renamed.value().removeEntry("new.txt"));
    QVERIFY(renamed.value().save());
    auto empty = ZipArchive::open(path);
    QVERIFY(empty.ok());
    const auto entries = empty.value().entries();
    QVERIFY(entries.ok());
    QVERIFY(entries.value().empty());
}

void EngineTests::splitArchiveRoundTrip() {
    QTemporaryDir tmp;
    const fs::path root = tmp.path().toStdString();
    writeFile(root / "input.txt", std::string(4096, 'b'));
    const auto base = root / "split.zip";
    AddOptions options;
    options.compressionLevel = 0;
    options.splitBytes = 1024;
    const auto created = createArchiveFile(base, {root / "input.txt"}, ArchiveFormat::Zip, options);
    QVERIFY2(created, created.error.message.c_str());
    const auto first = fs::path(base.string() + ".001");
    const auto second = fs::path(base.string() + ".002");
    QVERIFY(!fs::exists(base));
    QCOMPARE(fs::file_size(first), 1024u);
    auto assembled = ArchiveReader::open(second.string());
    QVERIFY(assembled);
    QVERIFY(assembled.value().isZip());
    QVERIFY(!assembled.value().isEditableZip());
    QVERIFY(assembled.value().test(""));
    QVERIFY(assembled.value().extract((root / "out").string(), {}));
    QCOMPARE(readFile(root / "out" / "input.txt"), std::string(4096, 'b'));
    QVERIFY(!createArchiveFile(base, {root / "input.txt"}, ArchiveFormat::Zip, options));
    fs::remove(second);
    auto broken = ArchiveReader::open(first.string());
    QVERIFY(!broken);
    QVERIFY(broken.error().message.find(".002") != std::string::npos);
}

void EngineTests::extractionConflictRules() {
    for (const auto format : {ArchiveFormat::Zip, ArchiveFormat::Tar}) {
        QTemporaryDir tmp;
        const fs::path root = tmp.path().toStdString();
        writeFile(root / "source" / "a.txt", "new");
        writeFile(root / "source" / "b.txt", "ignored");
        const auto path = root / (format == ArchiveFormat::Zip ? "sample.zip" : "sample.tar");
        QVERIFY(createArchiveFile(path, {root / "source"}, format));
        auto archive = ArchiveReader::open(path.string());
        QVERIFY(archive);
        const auto destination = root / "output";
        writeFile(destination / "renamed.txt", "existing");
        ExtractOptions options;
        options.keepDirectoryStructure = false;
        options.fileConflict = FileConflictRule::KeepBoth;
        options.includeEntry = [](const auto& entry) { return !entry.path.ends_with("b.txt"); };
        options.renameEntry = [](const auto&) { return std::string("renamed.txt"); };
        const auto result = archive.value().extract(destination.string(), options);
        QVERIFY2(result, result.error.message.c_str());
        QCOMPARE(readFile(destination / "renamed.txt"), std::string("existing"));
        QCOMPARE(readFile(destination / "renamed (2).txt"), std::string("new"));
        QVERIFY(!fs::exists(destination / "renamed (3).txt"));

        options.fileConflictOverrides["source/a.txt"] = FileConflictRule::Skip;
        QVERIFY(archive.value().extract(destination.string(), options));
        QVERIFY(!fs::exists(destination / "renamed (3).txt"));
        fs::remove(destination / "renamed.txt");
        fs::create_symlink(root / "source" / "a.txt", destination / "renamed.txt");
        QVERIFY(!archive.value().extract(destination.string(), options));
        QCOMPARE(readFile(root / "source" / "a.txt"), std::string("new"));
    }
}

void EngineTests::changeArchivePassword() {
    QTemporaryDir tmp;
    const fs::path root = tmp.path().toStdString();
    writeFile(root / "input.txt", "protected");
    const auto path = root / "protected.zip";
    AddOptions options;
    options.password = "old test password";
    QVERIFY(createArchiveFile(path, {root / "input.txt"}, ArchiveFormat::Zip, options));
    {
        auto archive = ZipArchive::openWritable(path.string());
        QVERIFY(archive);
        QVERIFY(archive.value().changePassword("wrong test password", "new test password"));
        QVERIFY(!archive.value().save());
    }
    {
        auto archive = ZipArchive::openWritable(path.string());
        QVERIFY(archive);
        QVERIFY(archive.value().changePassword("old test password", "new test password"));
        const auto saved = archive.value().save();
        QVERIFY2(saved, saved.error.message.c_str());
    }
    auto archive = ZipArchive::open(path.string());
    QVERIFY(archive);
    QVERIFY(archive.value().test("new test password"));
    QVERIFY(!archive.value().test("old test password"));
}

QTEST_MAIN(EngineTests)
#include "engine_tests.moc"
