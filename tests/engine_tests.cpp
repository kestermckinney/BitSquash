#include "engine/ArchiveReader.h"

#include <zip.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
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

struct TarItem {
    std::string name;
    char type; // '0' file, '1' hard link, '2' symbolic link
    std::string content; // Link target for links
    int mode = 0644;
};

// Builds archives that BitSquash itself refuses to create.
void writeTar(const fs::path& path, const std::vector<TarItem>& items) {
    std::string data;
    for (const auto& item : items) {
        std::string header(512, '\0');
        const bool file = item.type == '0';
        header.replace(0, item.name.size(), item.name);
        std::snprintf(&header[100], 8, "%07o", unsigned(item.mode));
        std::snprintf(&header[124], 12, "%011o", unsigned(file ? item.content.size() : 0));
        std::snprintf(&header[136], 12, "%011o", 1600000000u);
        header[156] = item.type;
        if (!file) header.replace(157, item.content.size(), item.content);
        header.replace(257, 8, std::string("ustar\00000", 8));
        header.replace(148, 8, 8, ' ');
        unsigned sum = 0;
        for (const unsigned char byte : header) sum += byte;
        std::snprintf(&header[148], 8, "%06o", sum);
        data += header;
        if (file) data += item.content + std::string((512 - item.content.size() % 512) % 512, '\0');
    }
    writeFile(path, data + std::string(1024, '\0'));
}

void writeZipLinks(const fs::path& path, const std::vector<TarItem>& items) {
    zip_t* zip = zip_open(path.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, nullptr);
    for (const auto& item : items) {
        const auto index = zip_file_add(zip, item.name.c_str(),
            zip_source_buffer(zip, item.content.data(), item.content.size(), 0), ZIP_FL_ENC_UTF_8);
        const zip_uint32_t mode = item.type == '2' ? 0120755 : 0100000 | item.mode;
        zip_file_set_external_attributes(zip, index, 0, ZIP_OPSYS_UNIX, mode << 16);
    }
    zip_close(zip);
}

std::vector<std::string> filesIn(const fs::path& folder) {
    std::vector<std::string> names;
    for (const auto& item : fs::recursive_directory_iterator(folder)) {
        names.push_back(item.path().lexically_relative(folder).generic_string());
    }
    std::sort(names.begin(), names.end());
    return names;
}

// Mounting is slow, so CTest runs these cases in parallel processes. Running the binary directly includes them.
bool diskImagesIncluded() { return !qEnvironmentVariableIsSet("BITSQUASH_SKIP_DISK_IMAGES"); }

unsigned permissions(const fs::path& path) {
    return static_cast<unsigned>(fs::status(path).permissions()) & 0777;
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
    void failedExtractionKeepsExistingFile_data();
    void failedExtractionKeepsExistingFile();
    void linksAndPermissionsRoundTrip_data();
    void linksAndPermissionsRoundTrip();
    void escapingLinksAreSkipped_data();
    void escapingLinksAreSkipped();
    void entriesAreNotWrittenThroughLinks();
    void linkConflictRules();
    void tarHardLinks();
    void cancelAndProgress_data();
    void cancelAndProgress();
    void testsDiskImages();
    void extractsIsoTwice();
    void unusualZipNames();
    void rejectsWindowsDevicePaths();
    void skipsSystemClutter();
    void omitsZoneIdentifierStreams();
    void entryParents();
};

void EngineTests::createAddExtractRoundTrip() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const fs::path root = tmp.path().toStdString();

    writeFile(root / "source" / "a.txt", "hello world\n");
    writeFile(root / "source" / "sub" / "b.bin", std::string("\0\1\2\3binary\0", 11));
    writeFile(root / "source" / ".hidden", "secret");
    fs::create_directories(root / "source" / "empty");
    const auto lastMonth = fs::file_time_type::clock::now() - std::chrono::hours(24 * 30);
    for (const auto* folder : {"source/sub", "source/empty", "source"}) fs::last_write_time(root / folder, lastMonth);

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
    int folders = 0;
    for (const auto& entry : list.value()) {
        if (!entry.isDirectory) continue;
        ++folders;
        QVERIFY2(std::time(nullptr) - entry.modified > 24 * 3600 * 29, entry.path.c_str());
    }
    QCOMPARE(folders, 3);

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
             std::string("\0\1\2\3binary\0", 11));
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

void EngineTests::failedExtractionKeepsExistingFile_data() {
    QTest::addColumn<int>("format");
    QTest::addColumn<QString>("name");
    QTest::newRow("zip") << int(ArchiveFormat::Zip) << "a.zip";
    QTest::newRow("tar") << int(ArchiveFormat::Tar) << "a.tar";
    QTest::newRow("tar.gz") << int(ArchiveFormat::TarGzip) << "a.tar.gz";
    QTest::newRow("xar") << int(ArchiveFormat::Xar) << "a.xar";
}

void EngineTests::failedExtractionKeepsExistingFile() {
    QFETCH(int, format);
    QFETCH(QString, name);
    QTemporaryDir tmp;
    const fs::path root = tmp.path().toStdString();
    // Poorly compressible data spans many read blocks in every format.
    std::string payload(600000, '\0');
    unsigned state = 1;
    for (auto& byte : payload) byte = static_cast<char>((state = state * 1103515245u + 12345u) >> 16);
    writeFile(root / "input" / "doc.bin", payload);
    const auto archive = root / name.toStdString();
    const auto created = createArchiveFile(archive, {root / "input" / "doc.bin"}, ArchiveFormat(format));
    QVERIFY2(created, created.error.message.c_str());

    const auto output = root / "output";
    writeFile(output / "doc.bin", "my original");
    const auto unchanged = [&] {
        return readFile(output / "doc.bin") == "my original" && filesIn(output) == std::vector<std::string>{"doc.bin"};
    };
    {
        auto opened = ArchiveReader::open(archive.string());
        QVERIFY(opened);
        int checks = 0;
        ExtractOptions options;
        options.shouldCancel = [&checks] { return ++checks > 4; };
        QVERIFY(!opened.value().extract(output.string(), options));
        QVERIFY(checks > 4);
        QVERIFY(unchanged());
    }

    auto bytes = readFile(archive);
    if (ArchiveFormat(format) == ArchiveFormat::Zip) bytes[bytes.size() / 2] ^= 0x55;
    else bytes.resize(bytes.size() / 2);
    writeFile(archive, bytes);
    auto damaged = ArchiveReader::open(archive.string());
    if (damaged) {
        const auto result = damaged.value().extract(output.string(), {});
        QVERIFY(!result);
        QVERIFY2(result.error.message.find("doc.bin") != std::string::npos, result.error.message.c_str());
        QVERIFY(result.error.message.find("No error") == std::string::npos);
    }
    QVERIFY(unchanged());
}

void EngineTests::linksAndPermissionsRoundTrip_data() {
    QTest::addColumn<int>("format");
    QTest::addColumn<QString>("name");
    QTest::newRow("zip") << int(ArchiveFormat::Zip) << "a.zip";
    QTest::newRow("tar") << int(ArchiveFormat::Tar) << "a.tar";
    QTest::newRow("tar.gz") << int(ArchiveFormat::TarGzip) << "a.tar.gz";
    QTest::newRow("tar.br") << int(ArchiveFormat::TarBrotli) << "a.tar.br";
    QTest::newRow("xar") << int(ArchiveFormat::Xar) << "a.xar";
    QTest::newRow("iso") << int(ArchiveFormat::Iso) << "a.iso";
#ifdef Q_OS_MACOS
    if (diskImagesIncluded()) QTest::newRow("dmg") << int(ArchiveFormat::Dmg) << "a.dmg";
#endif
}

void EngineTests::linksAndPermissionsRoundTrip() {
    QFETCH(int, format);
    QFETCH(QString, name);
    QTemporaryDir tmp;
    const fs::path root = tmp.path().toStdString();
    const auto input = root / "input";
    writeFile(input / "real.txt", "real");
    writeFile(input / "bin" / "run.sh", "#!/bin/sh\n");
    fs::permissions(input / "bin" / "run.sh", fs::perms(0755));
    writeFile(root / "outside.txt", "outside");
    fs::create_directories(root / "outside-folder");
    fs::create_symlink("real.txt", input / "file-link");
    fs::create_symlink("../real.txt", input / "bin" / "parent-link");
    fs::create_directory_symlink("bin", input / "folder-link");
    fs::create_symlink("missing", input / "dangling-link");
    fs::create_symlink(root / "outside.txt", input / "outside-link");
    fs::create_directory_symlink(root / "outside-folder", input / "outside-folder-link");

    const auto archive = root / name.toStdString();
    const auto created = createArchiveFile(archive, {input}, ArchiveFormat(format));
    QVERIFY2(created, created.error.message.c_str());
    auto opened = ArchiveReader::open(archive.string());
    QVERIFY(opened);
    const auto entries = opened.value().entries();
    QVERIFY(entries);
    const auto* link = findEntry(entries.value(), "input/file-link");
    QVERIFY(link && link->isSymlink);

    // The second pass replaces the links created by the first.
    for (int pass = 0; pass < 2; ++pass) {
        const auto extracted = opened.value().extract((root / "output").string(), {});
        QVERIFY2(extracted, extracted.error.message.c_str());
        QVERIFY2(extracted.warning.empty(), extracted.warning.c_str());
    }
    const auto output = root / "output" / "input";
    QCOMPARE(fs::read_symlink(output / "file-link"), fs::path("real.txt"));
    QCOMPARE(fs::read_symlink(output / "bin" / "parent-link"), fs::path("../real.txt"));
    QCOMPARE(fs::read_symlink(output / "folder-link"), fs::path("bin"));
    QCOMPARE(fs::read_symlink(output / "dangling-link"), fs::path("missing"));
    QCOMPARE(readFile(output / "bin" / "parent-link"), std::string("real"));
    QVERIFY(!fs::is_symlink(output / "outside-link"));
    QCOMPARE(readFile(output / "outside-link"), std::string("outside"));
    QVERIFY(!fs::exists(fs::symlink_status(output / "outside-folder-link")));
#ifndef Q_OS_WIN
    QCOMPARE(permissions(output / "bin" / "run.sh") & 0111, permissions(input / "bin" / "run.sh") & 0111);
    // ISO images are read-only by design and mark every file executable.
    if (ArchiveFormat(format) != ArchiveFormat::Iso) QCOMPARE(permissions(output / "real.txt") & 0111, 0u);
#endif
}

void EngineTests::escapingLinksAreSkipped_data() {
    QTest::addColumn<bool>("zip");
    QTest::newRow("zip") << true;
    QTest::newRow("tar") << false;
}

void EngineTests::escapingLinksAreSkipped() {
    QFETCH(bool, zip);
    QTemporaryDir tmp;
    const fs::path root = tmp.path().toStdString();
    const auto archive = root / (zip ? "links.zip" : "links.tar");
    const std::vector<TarItem> items{
        {"absolute", '2', "/etc/hosts"},
        {"parent", '2', "../secret"},
        {"folder/deep", '2', "../../secret"},
        {"folder/up", '2', ".."},
        {"chain", '2', "folder/up/../secret"},
        {"good", '2', "file.txt"},
        {"file.txt", '0', "data", 0755},
    };
    if (zip) writeZipLinks(archive, items);
    else writeTar(archive, items);
    writeFile(root / "secret", "secret");
    auto opened = ArchiveReader::open(archive.string());
    QVERIFY(opened);
    const auto result = opened.value().extract((root / "output").string(), {});
    QVERIFY2(result, result.error.message.c_str());
    for (const auto* name : {"absolute", "parent", "folder/deep", "chain"}) {
        QVERIFY2(result.warning.find(name) != std::string::npos, result.warning.c_str());
        QVERIFY2(!fs::exists(fs::symlink_status(root / "output" / name)), name);
    }
    QCOMPARE(readFile(root / "output" / "good"), std::string("data"));
    QVERIFY(permissions(root / "output" / "file.txt") & 0100);
    QCOMPARE(fs::read_symlink(root / "output" / "folder" / "up"), fs::path(".."));
}

void EngineTests::entriesAreNotWrittenThroughLinks() {
    QTemporaryDir tmp;
    const fs::path root = tmp.path().toStdString();
    writeFile(root / "output" / "target" / "file", "original");
    for (const bool zip : {true, false}) {
        const auto archive = root / (zip ? "through.zip" : "through.tar");
        const std::vector<TarItem> items{{"link", '2', "target"}, {"link/file", '0', "changed"}};
        if (zip) writeZipLinks(archive, items);
        else writeTar(archive, items);
        auto opened = ArchiveReader::open(archive.string());
        QVERIFY(opened);
        QVERIFY(!opened.value().extract((root / "output").string(), {}));
        QCOMPARE(readFile(root / "output" / "target" / "file"), std::string("original"));
    }
}

void EngineTests::linkConflictRules() {
    QTemporaryDir tmp;
    const fs::path root = tmp.path().toStdString();
    const auto archive = root / "a.tar";
    writeTar(archive, {{"new", '0', "new"}, {"link", '2', "new"}});
    auto opened = ArchiveReader::open(archive.string());
    QVERIFY(opened);
    const auto output = root / "output";
    fs::create_directories(output);
    fs::create_symlink("old", output / "link");
    ExtractOptions options;
    options.fileConflict = FileConflictRule::Skip;
    QVERIFY(opened.value().extract(output.string(), options));
    QCOMPARE(fs::read_symlink(output / "link"), fs::path("old"));
    options.fileConflict = FileConflictRule::KeepBoth;
    QVERIFY(opened.value().extract(output.string(), options));
    QCOMPARE(fs::read_symlink(output / "link"), fs::path("old"));
    QCOMPARE(fs::read_symlink(output / "link (2)"), fs::path("new"));
    options.fileConflict = FileConflictRule::Replace;
    QVERIFY(opened.value().extract(output.string(), options));
    QCOMPARE(fs::read_symlink(output / "link"), fs::path("new"));

    // Dropping folders also drops links, whose targets would no longer resolve.
    options.keepDirectoryStructure = false;
    QVERIFY(opened.value().extract((root / "flat").string(), options));
    QCOMPARE(filesIn(root / "flat"), std::vector<std::string>{"new"});
}

void EngineTests::tarHardLinks() {
    QTemporaryDir tmp;
    const fs::path root = tmp.path().toStdString();
    const auto archive = root / "hard.tar";
    writeTar(archive, {{"original", '0', "shared"}, {"copy", '1', "original", 0755}, {"after", '0', "after"}});
    auto opened = ArchiveReader::open(archive.string());
    QVERIFY(opened);
    auto result = opened.value().extract((root / "all").string(), {});
    QVERIFY2(result, result.error.message.c_str());
    QCOMPARE(readFile(root / "all" / "copy"), std::string("shared"));
    QCOMPARE(readFile(root / "all" / "after"), std::string("after"));
    ExtractOptions options;
    options.onlyPaths = {"copy"};
    result = opened.value().extract((root / "one").string(), options);
    QVERIFY2(result, result.error.message.c_str());
    QCOMPARE(filesIn(root / "one"), std::vector<std::string>{"copy"});
    QCOMPARE(readFile(root / "one" / "copy"), std::string("shared"));

    writeTar(root / "outside.tar", {{"copy", '1', "../secret"}});
    writeFile(root / "secret", "secret");
    auto outside = ArchiveReader::open((root / "outside.tar").string());
    QVERIFY(outside);
    QVERIFY(!outside.value().extract((root / "outside").string(), {}));
    QVERIFY(!fs::exists(root / "outside" / "copy"));
}

// True when macOS still holds a disk image from the folder.
bool holdsDiskImage(const QTemporaryDir& folder) {
#ifdef Q_OS_MACOS
    QProcess tool;
    tool.start("/usr/bin/hdiutil", {"info"});
    tool.waitForFinished();
    return tool.readAll().contains(QFileInfo(folder.path()).fileName().toUtf8());
#else
    return folder.path().isEmpty();
#endif
}

void EngineTests::cancelAndProgress_data() {
    linksAndPermissionsRoundTrip_data();
}

void EngineTests::cancelAndProgress() {
    QFETCH(int, format);
    QFETCH(QString, name);
    QTemporaryDir tmp;
    const fs::path root = tmp.path().toStdString();
    std::string payload(3 << 20, '\0');
    unsigned state = 3;
    for (auto& byte : payload) byte = static_cast<char>((state = state * 1103515245u + 12345u) >> 16);
    writeFile(root / "input" / "one.bin", payload);
    writeFile(root / "input" / "two.bin", payload);
    const auto archive = root / "work" / name.toStdString();
    fs::create_directories(archive.parent_path());

    int checks = 0;
    AddOptions cancelled;
    cancelled.shouldCancel = [&checks] { return ++checks > 5; };
    const auto stopped = createArchiveFile(archive, {root / "input"}, ArchiveFormat(format), cancelled);
    QVERIFY(!stopped);
    QVERIFY2(stopped.error.message.find("ancel") != std::string::npos, stopped.error.message.c_str());
    QVERIFY(filesIn(archive.parent_path()).empty());

    struct Track {
        int calls = 0;
        std::uint64_t last = 0;
        bool ordered = true;
        ProgressCallback callback() {
            return [this](std::uint64_t current, std::uint64_t total) {
                ++calls;
                ordered &= current >= last && current <= total;
                last = current;
            };
        }
    };
    Track creating, extracting, testing;
    const auto created = createArchiveFile(archive, {root / "input"}, ArchiveFormat(format), {}, creating.callback());
    QVERIFY2(created, created.error.message.c_str());
    auto opened = ArchiveReader::open(archive.string());
    QVERIFY(opened);
    ExtractOptions options;
    options.progress = extracting.callback();
    const auto extracted = opened.value().extract((root / "output").string(), options);
    QVERIFY2(extracted, extracted.error.message.c_str());
    QCOMPARE(readFile(root / "output" / "input" / "two.bin"), payload);
    const auto tested = opened.value().test("", testing.callback());
    QVERIFY2(tested, tested.error.message.c_str());
    for (const auto* track : {&creating, &extracting, &testing}) {
        QVERIFY(track->ordered);
        // Brotli hides its compressed position, so reading reports nothing.
        if (track == &creating || ArchiveFormat(format) != ArchiveFormat::TarBrotli) QVERIFY(track->calls >= 2);
    }
    checks = 0;
    QVERIFY(!opened.value().test("", {}, [&checks] { return ++checks > 1; }));
    if (ArchiveFormat(format) == ArchiveFormat::Dmg) QVERIFY(!holdsDiskImage(tmp));
}

void EngineTests::testsDiskImages() {
#ifndef Q_OS_MACOS
    QSKIP("Disk images need macOS");
#endif
    if (!diskImagesIncluded()) QSKIP("CTest runs the disk image tests separately");
    QTemporaryDir tmp;
    const fs::path root = tmp.path().toStdString();
    std::string payload(1 << 20, '\0');
    unsigned state = 5;
    for (auto& byte : payload) byte = static_cast<char>((state = state * 1103515245u + 12345u) >> 16);
    writeFile(root / "input" / "data.bin", payload);
    const auto image = root / "a.dmg";
    QVERIFY(createArchiveFile(image, {root / "input"}, ArchiveFormat::Dmg));
    auto opened = ArchiveReader::open(image.string());
    QVERIFY(opened);
    const auto good = opened.value().test("");
    QVERIFY2(good, good.error.message.c_str());
    auto bytes = readFile(image);
    for (int offset = 0; offset < 200; ++offset) bytes[bytes.size() / 2 + offset] ^= 0x55;
    writeFile(image, bytes);
    QVERIFY(!opened.value().test(""));
    QVERIFY(!holdsDiskImage(tmp));
}

void EngineTests::extractsIsoTwice() {
    QTemporaryDir tmp;
    const fs::path root = tmp.path().toStdString();
    writeFile(root / "input" / "folder" / "file.txt", "data");
    QVERIFY(createArchiveFile(root / "a.iso", {root / "input"}, ArchiveFormat::Iso));
    auto opened = ArchiveReader::open((root / "a.iso").string());
    QVERIFY(opened);
    for (int pass = 0; pass < 2; ++pass) {
        const auto result = opened.value().extract((root / "output").string(), {});
        QVERIFY2(result, result.error.message.c_str());
    }
    QVERIFY(permissions(root / "output" / "input" / "folder") & 0200);
}

void EngineTests::unusualZipNames() {
    QTemporaryDir tmp;
    const fs::path root = tmp.path().toStdString();
    writeZipLinks(root / "names.zip", {{"folder\\file.txt", '0', "windows"}, {"./dot.txt", '0', "dot"}});
    auto opened = ArchiveReader::open((root / "names.zip").string());
    QVERIFY(opened);
    const auto result = opened.value().extract((root / "output").string(), {});
    QVERIFY2(result, result.error.message.c_str());
    QCOMPARE(readFile(root / "output" / "folder" / "file.txt"), std::string("windows"));
    QCOMPARE(readFile(root / "output" / "dot.txt"), std::string("dot"));
    QVERIFY(opened.value().test(""));
    const auto read = opened.value().readEntry("folder/file.txt", 100);
    QVERIFY(read);
}

void EngineTests::rejectsWindowsDevicePaths() {
#ifndef Q_OS_WIN
    QSKIP("Windows path rules only");
#endif
    QTemporaryDir tmp;
    const auto root = fs::u8path(tmp.path().toStdString());
    for (const auto* entry : {"CON.txt", "folder/AUX", "trailing.", "stream:payload"}) {
        writeZipLinks(root / "unsafe.zip", {{entry, '0', "data"}});
        auto archive = ArchiveReader::open((root / "unsafe.zip").string());
        QVERIFY(archive);
        QVERIFY(!archive.value().extract((root / "output").string(), {}));
    }
}

void EngineTests::skipsSystemClutter() {
    QVERIFY(isSystemMetadata(fs::path("Thumbs.db")));
    QVERIFY(isSystemMetadata(fs::path("folder/desktop.ini")));
    QVERIFY(isSystemMetadata(fs::path(".directory")));
    QVERIFY(isSystemMetadata(fs::path(".nfs0001")));
    QVERIFY(isSystemMetadata(fs::path("lost+found")));
    QVERIFY(isSystemMetadataPath("folder/Thumbs.db"));
    QVERIFY(isSystemMetadataPath("__MACOSX/junk"));
    QVERIFY(!isSystemMetadataPath("folder/notes.txt"));
    QVERIFY(!isSystemMetadata(fs::path("notes.tmp")));
    QVERIFY(!isSystemMetadata(fs::path("shortcut.lnk")));
    QVERIFY(!isSystemMetadata(fs::path("core")));
    QVERIFY(!isSystemMetadata(fs::path("report.dmp")));

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const fs::path root = tmp.path().toStdString();
    writeFile(root / "input" / "keep.txt", "keep");
    writeFile(root / "input" / "notes.tmp", "tmp");
    writeFile(root / "input" / "shortcut.lnk", "lnk");
    writeFile(root / "input" / "report.dmp", "dmp");
    writeFile(root / "input" / ".env", "env");
    writeFile(root / "input" / "Thumbs.db", "thumb");
    writeFile(root / "input" / "desktop.ini", "ini");
    writeFile(root / "input" / "~$Report.docx", "lock");
    writeFile(root / "input" / "aquota.user", "quota");
    writeFile(root / "input" / ".directory", "kde");
    writeFile(root / "input" / ".nfs00001", "nfs");
    writeFile(root / "input" / ".fuse_hidden0001", "fuse");
    writeFile(root / "input" / "lost+found" / "old", "lost");
    writeFile(root / "input" / ".Trash-1000" / "old", "trash");
    writeFile(root / "input" / "$RECYCLE.BIN" / "old", "recycle");
    writeFile(root / "input" / "__MACOSX" / "junk", "junk");
    writeFile(root / "input" / ".DS_Store", "store");
    writeFile(root / "input" / "notes.txt:Zone.Identifier", "zone");
    {
        auto archive = ZipArchive::create((root / "out.zip").string());
        QVERIFY2(archive.ok(), archive.ok() ? "" : archive.error().message.c_str());
        AddOptions options;
        options.includeHidden = true;
        options.removeSystemClutter = true;
        const auto added = archive.value().addPath((root / "input").string(), "input", options);
        QVERIFY2(added, added.error.message.c_str());
        const auto saved = archive.value().save();
        QVERIFY2(saved, saved.error.message.c_str());
    }
    auto opened = ZipArchive::open((root / "out.zip").string());
    QVERIFY2(opened.ok(), opened.ok() ? "" : opened.error().message.c_str());
    auto list = opened.value().entries();
    QVERIFY2(list.ok(), list.ok() ? "" : list.error().message.c_str());
    for (const auto* kept : {"input/keep.txt", "input/notes.tmp", "input/shortcut.lnk", "input/report.dmp", "input/.env"}) {
        QVERIFY2(containsEntry(list.value(), kept), kept);
    }
    for (const auto* skipped : {"input/Thumbs.db", "input/desktop.ini", "input/~$Report.docx", "input/aquota.user",
                                "input/.directory", "input/.nfs00001", "input/.fuse_hidden0001", "input/lost+found/old",
                                "input/.Trash-1000/old", "input/$RECYCLE.BIN/old", "input/__MACOSX/junk",
                                "input/.DS_Store", "input/notes.txt:Zone.Identifier"}) {
        QVERIFY2(!containsEntry(list.value(), skipped), skipped);
    }
}

void EngineTests::omitsZoneIdentifierStreams() {
    QVERIFY(isZoneIdentifierPath("doc.txt:Zone.Identifier"));
    QVERIFY(isZoneIdentifierPath("folder/figure.png:Zone.Identifier:$DATA"));
    QVERIFY(!isZoneIdentifierPath("doc.txt"));
    QVERIFY(!isZoneIdentifierPath("folder/Zone.Identifier"));
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const fs::path root = tmp.path().toStdString();
    writeZipLinks(root / "stream.zip", {{"doc.txt", '0', "safe"},
        {"doc.txt:Zone.Identifier", '0', "[ZoneTransfer]\r\nZoneId=3\r\n"}});
    auto zip = ArchiveReader::open((root / "stream.zip").string());
    QVERIFY2(zip.ok(), zip.ok() ? "" : zip.error().message.c_str());
    const auto zipResult = zip.value().extract((root / "zip-out").string(), {});
    QVERIFY2(zipResult, zipResult.error.message.c_str());
    QCOMPARE(readFile(root / "zip-out" / "doc.txt"), std::string("safe"));
#ifndef Q_OS_WIN
    QVERIFY(!fs::exists(root / "zip-out" / "doc.txt:Zone.Identifier"));
#endif
    writeTar(root / "stream.tar", {{"doc.txt", '0', "safe"}, {"doc.txt:Zone.Identifier", '0', "zone"}});
    auto tar = ArchiveReader::open((root / "stream.tar").string());
    QVERIFY2(tar.ok(), tar.ok() ? "" : tar.error().message.c_str());
    const auto tarResult = tar.value().extract((root / "tar-out").string(), {});
    QVERIFY2(tarResult, tarResult.error.message.c_str());
    QCOMPARE(readFile(root / "tar-out" / "doc.txt"), std::string("safe"));
#ifndef Q_OS_WIN
    QVERIFY(!fs::exists(root / "tar-out" / "doc.txt:Zone.Identifier"));
#endif
}

void EngineTests::entryParents() {
    ArchiveEntry entry;
    entry.path = "a/b/c";
    for (const bool folder : {false, true}) {
        entry.isDirectory = folder;
        QCOMPARE(entry.parentPath(), std::string("a/b"));
    }
    entry.path = "a";
    QCOMPARE(entry.parentPath(), std::string());
}

QTEST_MAIN(EngineTests)
#include "engine_tests.moc"
