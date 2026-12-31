#include "ZipArchive.h"
#include "NativeFile.h"
#include "ExtractionPath.h"
#include "ExtractionWriter.h"
#include "SourceFilter.h"

#include <zip.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sys/stat.h>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace bs {
namespace {

std::string normalized(std::string p) {
    std::replace(p.begin(), p.end(), '\\', '/');
    while (p.rfind("./", 0) == 0) p.erase(0, 2);
    while (!p.empty() && p.front() == '/') p.erase(p.begin());
    while (!p.empty() && p.back() == '/') p.pop_back();
    return p;
}

std::optional<std::string> safeRelative(const std::string& path) {
    if (path.empty()) return std::nullopt;
    std::string p = path;
    std::replace(p.begin(), p.end(), '\\', '/');
    if (p.front() == '/') return std::nullopt;
    if (p.size() >= 2 && p[1] == ':') return std::nullopt;

    std::string out;
    std::size_t start = 0;
    while (start <= p.size()) {
        std::size_t end = p.find('/', start);
        if (end == std::string::npos) end = p.size();
        const std::string comp = p.substr(start, end - start);
        if (comp == "..") return std::nullopt;
        if (!comp.empty() && comp != ".") {
            if (!out.empty()) out += '/';
            out += comp;
        }
        if (end == p.size()) break;
        start = end + 1;
    }
    if (out.empty()) return std::nullopt;
    return out;
}

std::string errorFromCode(int code) {
    zip_error_t err;
    zip_error_init_with_code(&err, code);
    std::string msg = zip_error_strerror(&err);
    zip_error_fini(&err);
    return msg;
}

std::string lastError(zip_t* zip) {
    return std::string(zip_error_strerror(zip_get_error(zip)));
}

std::string lastNameError(zip_t* zip, const std::string& name) {
    return "'" + name + "': " + lastError(zip);
}

zip_int64_t locateEntry(zip_t* zip, const std::string& rawPath) {
    const std::string p = normalized(rawPath);
    if (p.empty()) return -1;
    zip_int64_t idx = zip_name_locate(zip, p.c_str(), ZIP_FL_ENC_GUESS);
    if (idx < 0) idx = zip_name_locate(zip, (p + "/").c_str(), ZIP_FL_ENC_GUESS);
    // Stored names can differ from the listed ones, for example with Windows separators.
    const auto count = idx < 0 ? zip_get_num_entries(zip, 0) : 0;
    for (zip_int64_t index = 0; index < count; ++index) {
        const char* name = zip_get_name(zip, static_cast<zip_uint64_t>(index), 0);
        if (name && normalized(name) == p) return index;
    }
    return idx;
}

zip_t* openZipFile(const std::string& path, int flags, int* code) {
#ifdef _WIN32
    zip_error_t error;
    zip_error_init(&error);
    auto* source = zip_source_win32w_create(fs::u8path(path).c_str(), 0, -1, &error);
    auto* archive = source ? zip_open_from_source(source, flags, &error) : nullptr;
    if (!archive && source) zip_source_free(source);
    *code = zip_error_code_zip(&error);
    zip_error_fini(&error);
    return archive;
#else
    return zip_open(path.c_str(), flags, code);
#endif
}

std::string absolutePath(const std::string& path) {
    std::error_code ec;
    const fs::path result = fs::absolute(fs::u8path(path), ec);
    return ec ? path : native::pathUtf8(result);
}

std::int64_t mtimeOfPath(const fs::path& path) {
    std::error_code ec;
    const auto ft = fs::last_write_time(path, ec);
    if (ec) return 0;
    const auto sys = std::chrono::time_point_cast<std::chrono::seconds>(
        ft - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    return static_cast<std::int64_t>(sys.time_since_epoch().count());
}

bool matchesOnly(const std::vector<std::string>& only, const std::string& entryPath) {
    if (only.empty()) return true;
    for (const auto& raw : only) {
        const std::string want = normalized(raw);
        if (want.empty()) continue;
        if (entryPath == want) return true;
        if (entryPath.size() > want.size() && entryPath.compare(0, want.size(), want) == 0 &&
            entryPath[want.size()] == '/') {
            return true;
        }
    }
    return false;
}

// Decompresses one entry into a staged file. The CRC is checked before the destination changes.
Status writeZipEntry(zip_t* zip, zip_uint64_t index, const ArchiveEntry& entry, const fs::path& target,
                     const std::string& quarantine, const std::string& password, const std::function<bool()>& shouldCancel = {},
                     const std::function<void(std::uint64_t)>& received = {}) {
    std::unique_ptr<zip_file_t, decltype(&zip_fclose)> file(
        zip_fopen_index_encrypted(zip, index, 0, password.empty() ? nullptr : password.c_str()), zip_fclose);
    if (!file) {
        if (entry.isEncrypted && password.empty()) {
            return Status::failure(ZIP_ER_NOPASSWD, "Password required for: " + entry.path);
        }
        return Status::failure(ZIP_ER_READ, lastNameError(zip, entry.path));
    }
    auto output = StagedFile::create(target, entry.mode, quarantine);
    if (!output) return Status::failure(ZIP_ER_OPEN, output.error().message);
    std::uint8_t chunk[65536];
    while (true) {
        if (shouldCancel && shouldCancel()) return Status::failure(ZIP_ER_CANCELLED, "Extraction cancelled");
        const zip_int64_t count = zip_fread(file.get(), chunk, sizeof(chunk));
        if (count < 0) {
            return Status::failure(ZIP_ER_READ, "'" + entry.path + "': " + zip_file_strerror(file.get()));
        }
        if (count == 0) break;
        const auto written = output.value().write(chunk, static_cast<std::size_t>(count));
        if (!written) return written;
        if (received) received(static_cast<std::uint64_t>(count));
    }
    if (const int code = zip_fclose(file.release()); code != 0) {
        return Status::failure(ZIP_ER_READ, "'" + entry.path + "': " + errorFromCode(code));
    }
    return output.value().commit(entry.modified);
}

} // namespace

struct ZipArchive::Impl {
    zip_t* zip = nullptr;
    std::string path;
    bool readOnly = false;
};

ZipArchive::ZipArchive() : impl_(std::make_unique<Impl>()) {}

ZipArchive::~ZipArchive() {
    if (impl_ && impl_->zip) {
        zip_discard(impl_->zip);
        impl_->zip = nullptr;
    }
}

ZipArchive::ZipArchive(ZipArchive&& other) noexcept = default;
ZipArchive& ZipArchive::operator=(ZipArchive&& other) noexcept = default;

Result<ZipArchive> ZipArchive::open(const std::string& path) {
    int err = 0;
    zip_t* zip = openZipFile(path, ZIP_RDONLY, &err);
    if (!zip) return Error{err, errorFromCode(err)};
    ZipArchive archive;
    archive.impl_->zip = zip;
    archive.impl_->path = absolutePath(path);
    archive.impl_->readOnly = true;
    return archive;
}

Result<ZipArchive> ZipArchive::openWritable(const std::string& path) {
    int err = 0;
    zip_t* zip = openZipFile(path, 0, &err);
    if (!zip) return Error{err, errorFromCode(err)};
    ZipArchive archive;
    archive.impl_->zip = zip;
    archive.impl_->path = absolutePath(path);
    archive.impl_->readOnly = false;
    return archive;
}

Result<ZipArchive> ZipArchive::create(const std::string& path) {
    int err = 0;
    zip_t* zip = openZipFile(path, ZIP_CREATE | ZIP_TRUNCATE, &err);
    if (!zip) return Error{err, errorFromCode(err)};
    ZipArchive archive;
    archive.impl_->zip = zip;
    archive.impl_->path = absolutePath(path);
    archive.impl_->readOnly = false;
    return archive;
}

bool ZipArchive::isOpen() const { return impl_ && impl_->zip != nullptr; }
bool ZipArchive::isReadOnly() const { return !impl_ || impl_->readOnly; }
std::string ZipArchive::path() const { return impl_ ? impl_->path : std::string(); }

Status ZipArchive::save(ProgressCallback progress, std::function<bool()> shouldCancel) {
    if (!isOpen()) return Status::failure(ZIP_ER_INVAL, "Archive is not open");
    if (impl_->readOnly) return Status::failure(ZIP_ER_INVAL, "Archive is read-only");
    if (zip_set_archive_flag(impl_->zip, ZIP_AFL_CREATE_OR_KEEP_FILE_FOR_EMPTY_ARCHIVE, 1) != 0) {
        return Status::failure(ZIP_ER_INTERNAL, lastError(impl_->zip));
    }
    if (progress) {
        const auto report = [](zip_t*, double fraction, void* context) noexcept {
            try {
                (*static_cast<ProgressCallback*>(context))(static_cast<std::uint64_t>(fraction * 1000), 1000);
            } catch (...) {}
        };
        if (zip_register_progress_callback_with_state(impl_->zip, 0.01, report, nullptr, &progress) != 0) {
            return Status::failure(ZIP_ER_INTERNAL, lastError(impl_->zip));
        }
    }
    if (shouldCancel) {
        const auto cancel = [](zip_t*, void* context) noexcept {
            try {
                return (*static_cast<std::function<bool()>*>(context))() ? 1 : 0;
            } catch (...) {
                return 1;
            }
        };
        if (zip_register_cancel_callback_with_state(impl_->zip, cancel, nullptr, &shouldCancel) != 0) {
            zip_register_progress_callback_with_state(impl_->zip, 0.01, nullptr, nullptr, nullptr);
            return Status::failure(ZIP_ER_INTERNAL, lastError(impl_->zip));
        }
    }
    if (zip_close(impl_->zip) != 0) {
        const auto error = lastError(impl_->zip);
        if (progress) zip_register_progress_callback_with_state(impl_->zip, 0.01, nullptr, nullptr, nullptr);
        if (shouldCancel) zip_register_cancel_callback_with_state(impl_->zip, nullptr, nullptr, nullptr);
        return Status::failure(ZIP_ER_INTERNAL, error);
    }
    impl_->zip = nullptr;
    impl_->readOnly = true;
    return Status::ok();
}

Result<std::vector<ArchiveEntry>> ZipArchive::entries() const {
    if (!isOpen()) return Error{ZIP_ER_INVAL, "Archive is not open"};
    const zip_int64_t count = zip_get_num_entries(impl_->zip, 0);
    if (count < 0) return Error{ZIP_ER_INVAL, lastError(impl_->zip)};

    std::vector<ArchiveEntry> result;
    result.reserve(static_cast<std::size_t>(count));
    for (zip_uint64_t i = 0; i < static_cast<zip_uint64_t>(count); ++i) {
        zip_stat_t st;
        zip_stat_init(&st);
        if (zip_stat_index(impl_->zip, i, 0, &st) != 0) continue;
        if (!st.name) continue;
        const std::string rawName = st.name;
        ArchiveEntry entry;
        entry.path = normalized(rawName);
        entry.index = i;
        const auto* original = zip_get_name(impl_->zip, i, ZIP_FL_ENC_RAW);
        const auto* strict = zip_get_name(impl_->zip, i, ZIP_FL_ENC_STRICT);
        if (original && strict && std::string_view(original) != strict) {
            entry.legacyNameBytes = original;
        }
        if (entry.path.empty()) continue;
        entry.isDirectory = !rawName.empty() && rawName.back() == '/';
        entry.size = (st.valid & ZIP_STAT_SIZE) ? st.size : 0;
        entry.compressedSize = (st.valid & ZIP_STAT_COMP_SIZE) ? st.comp_size : 0;
        entry.modified = (st.valid & ZIP_STAT_MTIME) ? static_cast<std::int64_t>(st.mtime) : 0;
        entry.crc = (st.valid & ZIP_STAT_CRC) ? st.crc : 0;
        entry.isEncrypted = (st.valid & ZIP_STAT_ENCRYPTION_METHOD) &&
                            st.encryption_method != ZIP_EM_NONE;
        zip_uint8_t system = 0;
        zip_uint32_t attributes = 0;
        if (zip_file_get_external_attributes(impl_->zip, i, 0, &system, &attributes) == 0 &&
            (system == ZIP_OPSYS_UNIX || system == ZIP_OPSYS_OS_X)) {
            const auto mode = attributes >> 16;
            entry.mode = mode & 0777;
            entry.isSymlink = !entry.isDirectory && (mode & 0170000) == 0120000;
        }
        zip_uint32_t commentLen = 0;
        const char* comment = zip_file_get_comment(impl_->zip, i, &commentLen, 0);
        if (comment && commentLen > 0) {
            entry.comment.assign(comment, commentLen);
            entry.hasComment = true;
        }
        result.push_back(std::move(entry));
    }
    return result;
}

Result<ArchiveStats> ZipArchive::stats() const {
    auto list = entries();
    if (!list) return list.error();
    ArchiveStats stats;
    stats.entryCount = list.value().size();
    for (const auto& e : list.value()) {
        if (e.isDirectory) {
            ++stats.folderCount;
        } else {
            ++stats.fileCount;
            stats.totalSize += e.size;
            stats.totalPacked += e.compressedSize;
        }
    }
    return stats;
}

Result<std::vector<std::uint8_t>> ZipArchive::readEntryWithProgress(
    const std::string& entryPath, const std::string& password, ProgressCallback progress) const {
    if (!isOpen()) return Error{ZIP_ER_INVAL, "Archive is not open"};
    const std::string wanted = normalized(entryPath);
    const zip_int64_t idx = locateEntry(impl_->zip, wanted);
    if (idx < 0) return Error{ZIP_ER_NOENT, "Entry not found: " + wanted};

    zip_stat_t st;
    zip_stat_init(&st);
    if (zip_stat_index(impl_->zip, static_cast<zip_uint64_t>(idx), 0, &st) != 0) {
        return Error{ZIP_ER_INVAL, lastError(impl_->zip)};
    }
    if (!st.name || st.name[0] == '\0' ||
        st.name[std::char_traits<char>::length(st.name) - 1] == '/') {
        return Error{ZIP_ER_INVAL, "Entry is a folder: " + wanted};
    }

    const char* pw = password.empty() ? nullptr : password.c_str();
    zip_file_t* file =
        zip_fopen_index_encrypted(impl_->zip, static_cast<zip_uint64_t>(idx), 0, pw);
    if (!file) {
        const std::string msg = lastError(impl_->zip);
        if (st.encryption_method != ZIP_EM_NONE && password.empty()) {
            return Error{ZIP_ER_NOPASSWD, "Password required for: " + wanted};
        }
        return Error{ZIP_ER_READ, msg};
    }

    std::vector<std::uint8_t> data;
    data.reserve(static_cast<std::size_t>(st.size));
    std::uint8_t chunk[65536];
    std::uint64_t done = 0;
    while (true) {
        const zip_int64_t n = zip_fread(file, chunk, sizeof(chunk));
        if (n < 0) {
            const std::string msg = zip_file_strerror(file);
            zip_fclose(file);
            return Error{ZIP_ER_READ, msg};
        }
        if (n == 0) break;
        data.insert(data.end(), chunk, chunk + n);
        done += static_cast<std::uint64_t>(n);
        if (progress) progress(done, st.size);
    }
    if (zip_fclose(file) != 0) {
        return Error{ZIP_ER_CRC, lastError(impl_->zip)};
    }
    if (progress) progress(static_cast<std::uint64_t>(st.size), st.size);
    return data;
}

Result<std::vector<std::uint8_t>> ZipArchive::readEntry(const std::string& entryPath,
                                                        const std::string& password) const {
    return readEntryWithProgress(entryPath, password, {});
}

Status ZipArchive::extractEntryTo(const std::string& entryPath, const std::string& destFilePath,
                                  const std::string& password) const {
    if (!isOpen()) return Status::failure(ZIP_ER_INVAL, "Archive is not open");
    const std::string wanted = normalized(entryPath);
    if (isZoneIdentifierPath(wanted)) return Status::failure(ZIP_ER_INVAL, "Metadata stream is not extracted: " + wanted);
    const zip_int64_t idx = locateEntry(impl_->zip, wanted);
    if (idx < 0) return Status::failure(ZIP_ER_NOENT, "Entry not found: " + wanted);

    zip_stat_t st;
    zip_stat_init(&st);
    if (zip_stat_index(impl_->zip, static_cast<zip_uint64_t>(idx), 0, &st) != 0) {
        return Status::failure(ZIP_ER_INVAL, lastError(impl_->zip));
    }
    if (!st.name || st.name[0] == '\0' ||
        st.name[std::char_traits<char>::length(st.name) - 1] == '/') {
        return Status::failure(ZIP_ER_INVAL, "Entry is a folder: " + wanted);
    }

    std::error_code ec;
    const fs::path dest(destFilePath);
    if (dest.has_parent_path()) fs::create_directories(dest.parent_path(), ec);
    if (ec) return Status::failure(ZIP_ER_OPEN, ec.message());
    ArchiveEntry entry;
    entry.path = wanted;
    entry.isEncrypted = st.encryption_method != ZIP_EM_NONE;
    entry.modified = (st.valid & ZIP_STAT_MTIME) ? static_cast<std::int64_t>(st.mtime) : 0;
    return writeZipEntry(impl_->zip, static_cast<zip_uint64_t>(idx), entry, dest, {}, password);
}

Status ZipArchive::extract(const std::string& destDir, const ExtractOptions& options) const {
    if (!isOpen()) return Status::failure(ZIP_ER_INVAL, "Archive is not open");
    auto list = entries();
    if (!list) return Status::failure(list.error().code, list.error().message);

    std::error_code rootEc;
    fs::create_directories(fs::u8path(destDir), rootEc);
    if (rootEc) return Status::failure(ZIP_ER_OPEN, "Cannot create folder: " + destDir);
    const auto root = fs::canonical(fs::u8path(destDir), rootEc);
    if (rootEc) return Status::failure(ZIP_ER_OPEN, "Cannot resolve folder: " + destDir);
    const auto archive = fs::weakly_canonical(fs::u8path(path()), rootEc);
    if (rootEc) return Status::failure(ZIP_ER_OPEN, "Cannot resolve archive: " + path());
    std::error_code ec;
    const auto included = [&](const ArchiveEntry& entry) {
        return !isZoneIdentifierPath(entry.path) && matchesOnly(options.onlyPaths, entry.path) &&
               (!options.includeEntry || options.includeEntry(entry));
    };

    std::uint64_t total = 0;
    for (const auto& e : list.value()) {
        if (!e.isDirectory && included(e)) total += e.size;
    }

    std::uint64_t done = 0;
    LinkWriter links;
    for (const auto& e : list.value()) {
        if (options.shouldCancel && options.shouldCancel()) return Status::failure(ZIP_ER_CANCELLED, "Extraction cancelled");
        if (!included(e)) continue;
        if (options.progress) options.progress(done, total);

        if (e.isDirectory && (!options.keepDirectoryStructure || options.skipEmptyDirectories)) continue;
        // A link has no meaning once its folder is dropped.
        if (e.isSymlink && !options.keepDirectoryStructure) continue;
        const auto mapped = options.renameEntry ? options.renameEntry(e.path) : e.path;
        const auto rel = safeRelative(options.keepDirectoryStructure ? mapped : native::pathUtf8(fs::u8path(mapped).filename()));
        if (!rel || !safeRelative(e.path)) return Status::failure(ZIP_ER_INVAL, "Refusing unsafe archive path: " + e.path);
        if (e.isSymlink) {
            if (e.size > 4096) return Status::failure(ZIP_ER_INVAL, "Invalid link: " + e.path);
            const auto content = readEntry(e.path, options.password);
            if (!content) return Status::failure(content.error().code, content.error().message);
            links.add(e, *rel, std::string(content.value().begin(), content.value().end()));
            done += e.size;
            continue;
        }
        const auto output = extractionPath(root, fs::u8path(*rel), e, options);
        if (!output) return Status::failure(output.error().code, output.error().message);
        if (!output.value()) {
            done += e.size;
            continue;
        }
        const auto target = *output.value();
        if (target == archive || fs::equivalent(target, archive, ec)) {
            return Status::failure(ZIP_ER_INVAL, "Cannot replace the open archive");
        }
        ec.clear();

        if (e.isDirectory) {
            const auto folder = createFolders(root, target, options);
            if (!folder) return folder;
            continue;
        }

        const auto folder = createFolders(root, target.parent_path(), options);
        if (!folder) return folder;

        const auto written = writeZipEntry(impl_->zip, e.index, e, target, quarantineFor(options, root, target),
            options.password, options.shouldCancel, [&](std::uint64_t count) {
                done += count;
                if (options.progress) options.progress(done, total);
            });
        if (!written) return written;
    }
    const auto linked = links.finish(root, archive, options);
    if (!linked) return linked;
    if (options.progress) options.progress(total, total);
    return linked;
}

Status ZipArchive::addFile(const std::string& archivePath, const std::string& sourcePath,
                           const AddOptions& options) {
    if (!isOpen()) return Status::failure(ZIP_ER_INVAL, "Archive is not open");
    if (impl_->readOnly) return Status::failure(ZIP_ER_INVAL, "Archive is read-only");

    const std::string dest = normalized(archivePath);
    if (!safeRelative(dest)) return Status::failure(ZIP_ER_INVAL, "Unsafe archive path: " + dest);
    if (isZoneIdentifierPath(dest) || isZoneIdentifierPath(native::pathUtf8(fs::u8path(sourcePath).filename()))) {
        return Status::ok();
    }
    std::error_code ec;
    if (!fs::is_regular_file(fs::u8path(sourcePath), ec)) {
        return Status::failure(ZIP_ER_NOENT, "Source file not found: " + sourcePath);
    }

#ifdef _WIN32
    const auto resolved = fs::canonical(fs::u8path(sourcePath), ec);
    if (ec) return Status::failure(ZIP_ER_READ, "Cannot resolve source: " + sourcePath);
    auto* src = zip_source_win32w(impl_->zip, resolved.c_str(), 0, -1);
#else
    auto* src = zip_source_file(impl_->zip, sourcePath.c_str(), 0, -1);
#endif
    if (!src) return Status::failure(ZIP_ER_READ, lastError(impl_->zip));

    const zip_int64_t idx = zip_file_add(impl_->zip, dest.c_str(), src,
                                         ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE);
    if (idx < 0) {
        return Status::failure(ZIP_ER_INTERNAL, lastNameError(impl_->zip, dest));
    }

    if (options.compressionLevel == 0) {
        zip_set_file_compression(impl_->zip, static_cast<zip_uint64_t>(idx), ZIP_CM_STORE, 0);
    } else if (options.compressionLevel > 0) {
        zip_set_file_compression(impl_->zip, static_cast<zip_uint64_t>(idx), ZIP_CM_DEFLATE,
                                 static_cast<zip_uint32_t>(options.compressionLevel));
    }
    const std::int64_t mtime = mtimeOfPath(fs::u8path(sourcePath));
    if (mtime > 0) {
        zip_file_set_mtime(impl_->zip, static_cast<zip_uint64_t>(idx),
                           static_cast<time_t>(mtime), 0);
    }
    if (!options.password.empty()) {
        if (zip_file_set_encryption(impl_->zip, static_cast<zip_uint64_t>(idx), ZIP_EM_AES_256,
                                    options.password.c_str()) != 0) {
            return Status::failure(ZIP_ER_INTERNAL, lastNameError(impl_->zip, dest));
        }
    }
    return Status::ok();
}

Status ZipArchive::addLink(const std::string& archivePath, const std::string& sourcePath, const AddOptions& options) {
    if (!isOpen() || impl_->readOnly) return Status::failure(ZIP_ER_INVAL, "Archive is not writable");
    const std::string dest = normalized(archivePath);
    if (!safeRelative(dest)) return Status::failure(ZIP_ER_INVAL, "Unsafe archive path: " + dest);
    std::error_code ec;
    const auto target = native::pathUtf8(fs::read_symlink(fs::u8path(sourcePath), ec));
    if (ec) return Status::failure(ZIP_ER_READ, "Cannot read link: " + sourcePath);
    auto* content = std::malloc(target.size());
    if (!content) return Status::failure(ZIP_ER_MEMORY, "Out of memory");
    std::memcpy(content, target.data(), target.size());
    // libzip owns the buffer from here and frees it with the source.
    auto* source = zip_source_buffer(impl_->zip, content, target.size(), 1);
    if (!source) {
        std::free(content);
        return Status::failure(ZIP_ER_READ, lastError(impl_->zip));
    }
    const auto index = zip_file_add(impl_->zip, dest.c_str(), source, ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE);
    if (index < 0) {
        zip_source_free(source);
        return Status::failure(ZIP_ER_INTERNAL, lastNameError(impl_->zip, dest));
    }
    const auto item = static_cast<zip_uint64_t>(index);
#ifndef _WIN32
    struct stat info {};
    if (lstat(sourcePath.c_str(), &info) == 0) zip_file_set_mtime(impl_->zip, item, info.st_mtime, 0);
#endif
    if (zip_file_set_external_attributes(impl_->zip, item, 0, ZIP_OPSYS_UNIX,
                                        static_cast<zip_uint32_t>(0120000 | 0755) << 16) != 0 ||
        (!options.password.empty() && zip_file_set_encryption(impl_->zip, item, ZIP_EM_AES_256,
                                                              options.password.c_str()) != 0)) {
        return Status::failure(ZIP_ER_INTERNAL, lastNameError(impl_->zip, dest));
    }
    return Status::ok();
}

Status ZipArchive::addDirectoryEntry(const std::string& archivePath, std::int64_t modified) {
    if (!isOpen()) return Status::failure(ZIP_ER_INVAL, "Archive is not open");
    if (impl_->readOnly) return Status::failure(ZIP_ER_INVAL, "Archive is read-only");
    const std::string dir = normalized(archivePath);
    if (dir.empty()) return Status::ok();
    if (!safeRelative(dir)) return Status::failure(ZIP_ER_INVAL, "Unsafe archive path: " + dir);
    if (locateEntry(impl_->zip, dir) >= 0) return Status::ok();
    const zip_int64_t idx =
        zip_dir_add(impl_->zip, (dir + "/").c_str(), ZIP_FL_ENC_UTF_8);
    if (idx < 0) return Status::failure(ZIP_ER_INTERNAL, lastNameError(impl_->zip, dir));
    if (modified > 0) zip_file_set_mtime(impl_->zip, static_cast<zip_uint64_t>(idx), static_cast<time_t>(modified), 0);
    return Status::ok();
}

Status ZipArchive::addPath(const std::string& sourcePath, const std::string& archivePrefix,
                           const AddOptions& options) {
    std::error_code ec;
    const auto source = fs::u8path(sourcePath);
    if (options.linkRoot.empty()) {
        auto rooted = options;
        rooted.linkRoot = source;
        return addPath(sourcePath, archivePrefix, rooted);
    }
    if (!fs::exists(fs::symlink_status(source, ec))) {
        return Status::failure(ZIP_ER_NOENT, "Source not found: " + sourcePath);
    }
    const std::string prefix = normalized(archivePrefix);
    if (!includeSource(options, source, prefix.empty() ? native::pathUtf8(source.filename()) : prefix)) {
        return Status::ok();
    }
    if (!prefix.empty() && !safeRelative(prefix)) {
        return Status::failure(ZIP_ER_INVAL, "Unsafe archive path: " + prefix);
    }

    auto ensureParentDirs = [this](const std::string& entryPath) -> Status {
        // Add each ancestor folder as an explicit directory entry.
        std::size_t pos = 0;
        while (true) {
            pos = entryPath.find('/', pos);
            if (pos == std::string::npos) break;
            Status st = addDirectoryEntry(entryPath.substr(0, pos));
            if (!st) return st;
            ++pos;
        }
        return Status::ok();
    };

    const auto link = sourceLink(source, options.linkRoot);
    if (link == SourceLink::Skip) return Status::ok();
    if (link == SourceLink::Keep) {
        const auto name = prefix.empty() ? native::pathUtf8(source.filename()) : prefix;
        const auto parents = ensureParentDirs(name);
        return parents ? addLink(name, sourcePath, options) : parents;
    }

    if (fs::is_directory(source, ec)) {
        if (!prefix.empty()) {
            const std::size_t slash = prefix.find_last_of('/');
            if (slash != std::string::npos) {
                Status st = ensureParentDirs(prefix);
                if (!st) return st;
            }
            Status st = addDirectoryEntry(prefix, mtimeOfPath(fs::u8path(sourcePath)));
            if (!st) return st;
        }
        std::vector<fs::path> children;
        for (fs::directory_iterator it(source, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            children.push_back(it->path());
        }
        std::sort(children.begin(), children.end());
        for (const auto& child : children) {
            if (!options.excludedOutput.empty() &&
                fs::weakly_canonical(child, ec) == options.excludedOutput) continue;
            const std::string childName = native::pathUtf8(child.filename());
            if (!options.includeHidden && !childName.empty() && childName[0] == '.') continue;
            const std::string childArchive =
                prefix.empty() ? childName : prefix + "/" + childName;
            Status st = addPath(native::pathUtf8(child), childArchive, options);
            if (!st) return st;
        }
        return Status::ok();
    }

    if (fs::is_regular_file(fs::u8path(sourcePath), ec)) {
        const std::string dest =
            prefix.empty() ? native::pathUtf8(source.filename()) : prefix;
        Status st = ensureParentDirs(dest);
        if (!st) return st;
        return addFile(dest, sourcePath, options);
    }
    return Status::ok();
}

Status ZipArchive::removeEntry(const std::string& entryPath) {
    if (!isOpen()) return Status::failure(ZIP_ER_INVAL, "Archive is not open");
    if (impl_->readOnly) return Status::failure(ZIP_ER_INVAL, "Archive is read-only");
    const std::string target = normalized(entryPath);
    const zip_int64_t idx = locateEntry(impl_->zip, target);
    if (idx < 0) return Status::failure(ZIP_ER_NOENT, "Entry not found: " + target);
    if (zip_delete(impl_->zip, static_cast<zip_uint64_t>(idx)) != 0) {
        return Status::failure(ZIP_ER_INTERNAL, lastNameError(impl_->zip, target));
    }
    return Status::ok();
}

Status ZipArchive::renameEntry(const std::string& fromPath, const std::string& toPath) {
    if (!isOpen()) return Status::failure(ZIP_ER_INVAL, "Archive is not open");
    if (impl_->readOnly) return Status::failure(ZIP_ER_INVAL, "Archive is read-only");
    const std::string from = normalized(fromPath);
    const std::string to = normalized(toPath);
    if (!safeRelative(to)) return Status::failure(ZIP_ER_INVAL, "Unsafe archive path: " + to);

    const zip_int64_t index = locateEntry(impl_->zip, from);
    if (index < 0) return Status::failure(ZIP_ER_NOENT, "Entry not found: " + from);
    if (from == to) return Status::ok();
    const char* name = zip_get_name(impl_->zip, static_cast<zip_uint64_t>(index), 0);
    if (!name) return Status::failure(ZIP_ER_INTERNAL, lastError(impl_->zip));
    const auto destination = std::string_view(name).ends_with('/') ? to + "/" : to;
    if (zip_file_rename(impl_->zip, static_cast<zip_uint64_t>(index), destination.c_str(),
                        ZIP_FL_ENC_UTF_8) != 0) {
        return Status::failure(ZIP_ER_INTERNAL, lastNameError(impl_->zip, to));
    }
    return Status::ok();
}

Result<std::string> ZipArchive::comment() const {
    if (!isOpen()) return Error{ZIP_ER_INVAL, "Archive is not open"};
    int len = 0;
    const char* data = zip_get_archive_comment(impl_->zip, &len, 0);
    if (!data || len <= 0) return std::string();
    return std::string(data, static_cast<std::size_t>(len));
}

Status ZipArchive::setComment(const std::string& commentText) {
    if (!isOpen()) return Status::failure(ZIP_ER_INVAL, "Archive is not open");
    if (impl_->readOnly) return Status::failure(ZIP_ER_INVAL, "Archive is read-only");
    if (commentText.size() > 65535) {
        return Status::failure(ZIP_ER_INVAL, "Archive comment is too long (max 65535 bytes)");
    }
    if (zip_set_archive_comment(impl_->zip, commentText.data(),
                                static_cast<zip_uint16_t>(commentText.size())) != 0) {
        return Status::failure(ZIP_ER_INTERNAL, lastError(impl_->zip));
    }
    return Status::ok();
}

Result<bool> ZipArchive::testEntry(const std::string& entryPath,
                                   const std::string& password) const {
    const std::string wanted = normalized(entryPath);
    const zip_int64_t idx = locateEntry(impl_->zip, wanted);
    if (idx < 0) return Error{ZIP_ER_NOENT, "Entry not found: " + wanted};
    return testIndex(static_cast<std::uint64_t>(idx), wanted, password);
}

Result<bool> ZipArchive::testIndex(std::uint64_t idx, const std::string& wanted, const std::string& password) const {
    zip_stat_t st;
    zip_stat_init(&st);
    if (zip_stat_index(impl_->zip, idx, 0, &st) != 0) {
        return Error{ZIP_ER_INVAL, lastError(impl_->zip)};
    }
    if (!st.name || st.name[0] == '\0' ||
        st.name[std::char_traits<char>::length(st.name) - 1] == '/') {
        return true;
    }

    const char* pw = password.empty() ? nullptr : password.c_str();
    zip_file_t* file =
        zip_fopen_index_encrypted(impl_->zip, static_cast<zip_uint64_t>(idx), 0, pw);
    if (!file) {
        if (st.encryption_method != ZIP_EM_NONE && password.empty()) {
            return Error{ZIP_ER_NOPASSWD, "Password required for: " + wanted};
        }
        return Error{ZIP_ER_READ, lastNameError(impl_->zip, wanted)};
    }
    std::uint8_t chunk[65536];
    while (true) {
        const zip_int64_t n = zip_fread(file, chunk, sizeof(chunk));
        if (n < 0) {
            const std::string msg = zip_file_strerror(file);
            zip_fclose(file);
            return Error{ZIP_ER_CRC, msg};
        }
        if (n == 0) break;
    }
    if (zip_fclose(file) != 0) {
        return Error{ZIP_ER_CRC, lastError(impl_->zip)};
    }
    return true;
}

Status ZipArchive::changePassword(const std::string& previous, const std::string& replacement) {
    if (!isOpen() || impl_->readOnly || previous.empty() || replacement.empty()) {
        return Status::failure(ZIP_ER_INVAL, "Changing a password requires a writable ZIP and both passwords");
    }
    auto list = entries();
    if (!list) return Status::failure(list.error().code, list.error().message);
    if (zip_set_default_password(impl_->zip, previous.c_str()) != 0) {
        return Status::failure(ZIP_ER_INVAL, lastError(impl_->zip));
    }
    bool updated = false;
    for (const auto& entry : list.value()) {
        if (entry.isDirectory || !entry.isEncrypted) continue;
        const auto index = locateEntry(impl_->zip, entry.path);
        if (index < 0 || zip_file_set_encryption(impl_->zip, index, ZIP_EM_AES_256, replacement.c_str()) != 0) {
            return Status::failure(ZIP_ER_INVAL, lastNameError(impl_->zip, entry.path));
        }
        updated = true;
    }
    return updated ? Status::ok() : Status::failure(ZIP_ER_INVAL, "The ZIP has no encrypted files");
}

Status ZipArchive::test(const std::string& password, ProgressCallback progress,
                        std::function<bool()> shouldCancel) const {
    if (!isOpen()) return Status::failure(ZIP_ER_INVAL, "Archive is not open");
    auto list = entries();
    if (!list) return Status::failure(list.error().code, list.error().message);

    std::uint64_t total = 0;
    for (const auto& e : list.value()) total += e.size;

    std::uint64_t done = 0;
    std::string firstFailure;
    std::uint64_t failed = 0;
    for (const auto& e : list.value()) {
        if (shouldCancel && shouldCancel()) return Status::failure(ZIP_ER_CANCELLED, "Archive test cancelled");
        if (e.isDirectory) continue;
        auto ok = testIndex(e.index, e.path, password);
        if (!ok) {
            if (firstFailure.empty()) firstFailure = e.path + ": " + ok.error().message;
            ++failed;
        }
        done += e.size;
        if (progress) progress(done, total);
    }
    if (failed > 0) {
        std::string msg = std::to_string(failed) + " entr" + (failed == 1 ? "y" : "ies") +
                          " failed the integrity test";
        if (!firstFailure.empty()) msg += " (" + firstFailure + ")";
        return Status::failure(ZIP_ER_CRC, msg);
    }
    return Status::ok();
}

std::string ZipArchive::errorString(int zipErrorCode) { return errorFromCode(zipErrorCode); }

} // namespace bs
