#include "ArchiveReader.h"
#include "ExtractionPath.h"
#include "ExtractionWriter.h"
#include "SourceFilter.h"

#include "BrotliStream.h"

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <mutex>
#include <map>
#include <set>
#include <sys/stat.h>
#include <thread>
#include "NativeFile.h"
#include <utility>
#ifdef __APPLE__
#include <csignal>
#include <spawn.h>
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/wait.h>
#include <crt_externs.h>
#include <CoreFoundation/CoreFoundation.h>
#include <climits>
#include <cstdio>
#include <cerrno>
#endif

namespace bs {
namespace {

namespace fs = std::filesystem;
using Reader = std::unique_ptr<archive, decltype(&archive_read_free)>;
using Writer = std::unique_ptr<archive, decltype(&archive_write_free)>;
using Entry = std::unique_ptr<archive_entry, decltype(&archive_entry_free)>;

std::string lowerExtension(const std::string& path) {
    auto extension = native::pathUtf8(fs::u8path(path).extension());
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return extension;
}

Status failed(archive* stream, const std::string& context) {
    const char* message = archive_error_string(stream);
    return Status::failure(1, message ? context + ": " + message : context);
}

Result<Reader> openStream(const std::string& path, const std::string& password = {}) {
    Reader stream(archive_read_new(), archive_read_free);
    for (auto enable : {archive_read_support_filter_gzip, archive_read_support_filter_bzip2,
                        archive_read_support_filter_xz, archive_read_support_filter_lzma,
                        archive_read_support_filter_zstd, archive_read_support_filter_compress,
                        archive_read_support_filter_rpm, archive_read_support_filter_none}) {
        if (enable(stream.get()) != ARCHIVE_OK) {
            return failed(stream.get(), "Cannot initialize built-in archive filter").error;
        }
    }
    archive_read_support_format_7zip(stream.get());
    archive_read_support_format_ar(stream.get());
    archive_read_support_format_cab(stream.get());
    archive_read_support_format_cpio(stream.get());
    archive_read_support_format_iso9660(stream.get());
    archive_read_support_format_lha(stream.get());
    archive_read_support_format_tar(stream.get());
    archive_read_support_format_xar(stream.get());
    const auto extension = lowerExtension(path);
    archive_read_support_format_rar(stream.get());
    archive_read_support_format_rar5(stream.get());
    const bool brotli = extension == ".br" || extension == ".tbr";
    if (extension == ".br" || extension == ".gz" || extension == ".bz" || extension == ".bz2" ||
        extension == ".xz" || extension == ".zst" || extension == ".z") {
        archive_read_support_format_raw(stream.get());
    }
    if (!password.empty()) archive_read_add_passphrase(stream.get(), password.c_str());
#ifdef _WIN32
    const auto nativePath = fs::u8path(path);
    const int opened = brotli ? openBrotliReader(stream.get(), nativePath)
                              : archive_read_open_filename_w(stream.get(), nativePath.c_str(), 65536);
#else
    const int opened = brotli ? openBrotliReader(stream.get(), path)
                              : archive_read_open_filename(stream.get(), path.c_str(), 65536);
#endif
    if (opened != ARCHIVE_OK) {
        return failed(stream.get(), "Cannot open archive").error;
    }
    return stream;
}

bool safePath(const std::string& name) {
    if (name.empty() || name.front() == '/' || name.find_first_of("\\:") != std::string::npos) return false;
    for (const auto& part : fs::u8path(name)) {
        if (part == "..") return false;
    }
    return true;
}

bool selected(const ExtractOptions& options, const std::string& name) {
    return options.onlyPaths.empty() ||
           std::any_of(options.onlyPaths.begin(), options.onlyPaths.end(), [&](const auto& selection) {
               return name == selection || name.starts_with(selection + '/');
           });
}

std::string entryPath(std::string path) {
    while (path.starts_with("./")) path.erase(0, 2);
    while (path.ends_with('/') && path.size() > 1) path.pop_back();
    return path;
}

std::string entryName(archive* stream, archive_entry* entry, const std::string& source) {
    if (archive_format(stream) == ARCHIVE_FORMAT_RAW) {
        return native::pathUtf8(fs::u8path(source).stem());
    }
    const char* name = archive_entry_pathname_utf8(entry);
    if (!name) name = archive_entry_pathname(entry);
    return entryPath(name ? name : "");
}

using ByteCount = std::function<void(std::uint64_t)>;

Status transferEntry(archive* source, StagedFile* destination = nullptr,
                     const std::function<bool()>& shouldCancel = {}, const ByteCount& received = {}) {
    static constexpr std::array<char, 65536> zeros{};
    const void* data;
    size_t size;
    la_int64_t offset;
    la_int64_t written = 0;
    int result;
    while ((result = archive_read_data_block(source, &data, &size, &offset)) == ARCHIVE_OK) {
        if (shouldCancel && shouldCancel()) return Status::failure(1, "Extraction cancelled");
        if (received) received(size);
        if (!destination) continue;
        if (offset < written) return Status::failure(1, "Archive data is out of order");
        while (written < offset) { // Sparse files leave gaps between blocks.
            const auto gap = std::min<la_int64_t>(offset - written, zeros.size());
            const auto filled = destination->write(zeros.data(), static_cast<std::size_t>(gap));
            if (!filled) return filled;
            written += gap;
        }
        const auto status = destination->write(data, size);
        if (!status) return status;
        written += static_cast<la_int64_t>(size);
    }
    return result == ARCHIVE_EOF ? Status::ok() : failed(source, "Cannot read entry");
}

Status writeEntryFile(archive* source, archive_entry* header, const fs::path& target, const ArchiveEntry& entry,
                      const std::function<bool()>& shouldCancel, const ByteCount& received = {},
                      const std::string& quarantine = {}) {
    auto file = StagedFile::create(target, entry.mode, quarantine);
    if (!file) return Status::failure(file.error().code, file.error().message);
    auto status = transferEntry(source, &file.value(), shouldCancel, received);
    if (status && archive_entry_sparse_count(header) > 0) {
        status = file.value().resize(static_cast<std::uint64_t>(archive_entry_size(header)));
    }
    return status ? file.value().commit(entry.modified) : status;
}

Status copyStaged(const fs::path& source, const fs::path& target, const ArchiveEntry& entry,
                  const std::function<bool()>& shouldCancel, const ByteCount& received = {},
                      const std::string& quarantine = {}) {
    std::ifstream input(source, std::ios::binary);
    if (!input) return Status::failure(1, "Cannot read " + native::pathUtf8(source));
    auto file = StagedFile::create(target, entry.mode, quarantine);
    if (!file) return Status::failure(file.error().code, file.error().message);
    std::array<char, 65536> buffer;
    while (input.read(buffer.data(), buffer.size()) || input.gcount()) {
        if (shouldCancel && shouldCancel()) return Status::failure(1, "Extraction cancelled");
        const auto status = file.value().write(buffer.data(), static_cast<std::size_t>(input.gcount()));
        if (!status) return status;
        if (received) received(static_cast<std::uint64_t>(input.gcount()));
    }
    if (!input.eof()) return Status::failure(1, "Cannot read " + native::pathUtf8(source));
    return file.value().commit(entry.modified);
}

// Reports how much of the archive file has been read. The total size of the
// contents is unknown until a compressed stream has been read to its end.
ByteCount streamProgress(archive* stream, const std::string& path, const ProgressCallback& progress) {
    const auto extension = lowerExtension(path);
    std::error_code error;
    const auto total = fs::file_size(path, error);
    // The Brotli reader only counts decompressed bytes.
    if (!progress || error || extension == ".br" || extension == ".tbr") return {};
    return [stream, progress, total](std::uint64_t) {
        const auto position = static_cast<std::uint64_t>(std::max<la_int64_t>(0, archive_filter_bytes(stream, -1)));
        progress(std::min<std::uint64_t>(position, total), total);
    };
}

using LinkedFiles = std::map<std::string, std::vector<std::pair<ArchiveEntry, fs::path>>>;

// Hard links whose original was not extracted, for example because only the link was selected.
Status extractLinkedFiles(const std::string& path, const fs::path& root, const ExtractOptions& options, LinkedFiles missing) {
    if (missing.empty()) return Status::ok();
    auto reader = openStream(path, options.password);
    if (!reader) return Status::failure(reader.error().code, reader.error().message);
    auto* source = reader.value().get();
    archive_entry* header;
    int result = ARCHIVE_OK;
    while (!missing.empty() && (result = archive_read_next_header(source, &header)) == ARCHIVE_OK) {
        const auto found = missing.find(entryName(source, header, path));
        if (found == missing.end() || archive_entry_hardlink(header) || archive_entry_filetype(header) != AE_IFREG) continue;
        const auto& [first, target] = found->second.front();
        auto status = createFolders(root, target.parent_path(), options);
        if (status) status = writeEntryFile(source, header, target, first, options.shouldCancel, {}, quarantineFor(options, root, target));
        for (std::size_t index = 1; status && index < found->second.size(); ++index) {
            const auto& [entry, output] = found->second[index];
            status = createFolders(root, output.parent_path(), options);
            if (status) status = copyStaged(target, output, entry, options.shouldCancel, {}, quarantineFor(options, root, output));
        }
        if (!status) return status;
        missing.erase(found);
    }
    if (result != ARCHIVE_OK && result != ARCHIVE_EOF) return failed(source, "Cannot extract archive");
    return missing.empty() ? Status::ok()
        : Status::failure(1, "The archive is missing the original of a linked file: " + missing.begin()->first);
}

struct FileDescriptor {
    int value;
    ~FileDescriptor() { if (value >= 0) native::closeFile(value); }
};

struct TemporaryOutput {
    fs::path path;
    ~TemporaryOutput() {
        std::error_code ignored;
        if (!path.empty()) fs::remove(path, ignored);
    }
};

Status configureWriter(archive* stream, ArchiveFormat format, int threads) {
    int result = ARCHIVE_OK;
    switch (format) {
    case ArchiveFormat::SevenZip: result = archive_write_set_format_7zip(stream); break;
    case ArchiveFormat::Xar: result = archive_write_set_format_xar(stream); break;
    case ArchiveFormat::Iso: result = archive_write_set_format_iso9660(stream); break;
    default: result = archive_write_set_format_pax_restricted(stream); break;
    }
    if (result != ARCHIVE_OK) return failed(stream, "Cannot configure archive format");
    switch (format) {
    case ArchiveFormat::TarGzip: result = archive_write_add_filter_gzip(stream); break;
    case ArchiveFormat::TarBzip2: result = archive_write_add_filter_bzip2(stream); break;
    case ArchiveFormat::TarXz: result = archive_write_add_filter_xz(stream); break;
    case ArchiveFormat::TarCompress: result = archive_write_add_filter_compress(stream); break;
    case ArchiveFormat::TarZstd: result = archive_write_add_filter_zstd(stream); break;
    default: break;
    }
    if (result != ARCHIVE_OK) return failed(stream, "Cannot configure compression");
    const char* filter = format == ArchiveFormat::TarXz ? "xz" : format == ArchiveFormat::TarZstd ? "zstd" : nullptr;
    // A library built without threads reports a warning and compresses normally.
    if (filter && threads > 0) archive_write_set_filter_option(stream, filter, "threads", std::to_string(threads).c_str());
    return Status::ok();
}

Status writeEntry(archive* stream, const fs::path& source, const fs::path& name, SourceLink link,
                  const std::function<bool()>& shouldCancel = {}, const ByteCount& received = {}) {
    const auto type = link == SourceLink::Follow ? fs::status(source) : fs::symlink_status(source);
    const bool symlink = link == SourceLink::Keep;
    if (!symlink && !fs::is_directory(type) && !fs::is_regular_file(type)) {
        return Status::failure(1, "Unsupported input: " + native::pathUtf8(source));
    }
    Entry entry(archive_entry_new(), archive_entry_free);
    archive_entry_set_pathname_utf8(entry.get(), native::pathUtf8(name).c_str());
    archive_entry_set_filetype(entry.get(), symlink ? AE_IFLNK : fs::is_directory(type) ? AE_IFDIR : AE_IFREG);
    if (symlink) archive_entry_set_symlink_utf8(entry.get(), native::pathUtf8(fs::read_symlink(source)).c_str());
    archive_entry_set_perm(entry.get(), static_cast<int>(type.permissions()) & 0777);
#ifdef _WIN32
    std::error_code metadataError;
    const auto modified = symlink ? fs::file_time_type{} : fs::last_write_time(source, metadataError);
    const auto size = !metadataError && fs::is_regular_file(type) ? fs::file_size(source, metadataError) : 0;
    if (metadataError) return Status::failure(1, "Cannot read " + native::pathUtf8(source));
    if (!symlink) {
        archive_entry_set_mtime(entry.get(), std::chrono::system_clock::to_time_t(
            native::systemTime(modified)), 0);
    }
    archive_entry_set_size(entry.get(), size);
#else
    struct stat info {};
    if ((symlink ? lstat(source.c_str(), &info) : stat(source.c_str(), &info)) != 0) {
        return Status::failure(1, "Cannot read " + native::pathUtf8(source));
    }
    archive_entry_set_mtime(entry.get(), info.st_mtime, 0);
    archive_entry_set_size(entry.get(), fs::is_regular_file(type) ? info.st_size : 0);
#endif
    if (archive_write_header(stream, entry.get()) != ARCHIVE_OK) {
        return failed(stream, "Cannot add " + native::pathUtf8(source));
    }
    if (fs::is_regular_file(type)) {
        std::ifstream file(source, std::ios::binary);
        std::array<char, 65536> buffer;
        while (file.read(buffer.data(), buffer.size()) || file.gcount()) {
            if (shouldCancel && shouldCancel()) return Status::failure(1, "Operation cancelled");
            if (archive_write_data(stream, buffer.data(), file.gcount()) != file.gcount()) {
                return failed(stream, "Cannot add " + native::pathUtf8(source));
            }
            if (received) received(static_cast<std::uint64_t>(file.gcount()));
        }
        if (!file.eof()) return Status::failure(1, "Cannot read " + native::pathUtf8(source));
    }
    if (archive_write_finish_entry(stream) != ARCHIVE_OK) return failed(stream, "Cannot finish entry");
    return Status::ok();
}

#ifdef __APPLE__
// Errors go to a file when the caller wants to know the reason of a failure.
bool diskImageCommand(std::vector<std::string> arguments, const std::function<bool()>& shouldCancel = {},
                      const std::string& errorFile = "/dev/null") {
    std::vector<char*> argv;
    for (auto& argument : arguments) argv.push_back(argument.data());
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) return false;
    const auto input = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    const auto output = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    const auto errors = posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, errorFile.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    pid_t child;
    const auto launched = input == 0 && output == 0 && errors == 0 &&
        posix_spawn(&child, argv.front(), &actions, nullptr, argv.data(), *_NSGetEnviron()) == 0;
    posix_spawn_file_actions_destroy(&actions);
    if (!launched) return false;

    int status;
    pid_t waited;
    bool stopped = false;
    for (;;) {
        waited = waitpid(child, &status, shouldCancel && !stopped ? WNOHANG : 0);
        if (waited == child || (waited < 0 && errno != EINTR)) break;
        if (waited != 0) continue;
        if (shouldCancel()) {
            kill(child, SIGTERM);
            stopped = true;
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    if (stopped) return false;
    return waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// hdiutil can leave an image attached without a volume when a mount fails or when it is stopped.
// Such an image blocks the next attempt and stays until a restart. Mounted images are left alone.
void detachUnmounted(const fs::path& source) {
    std::string listing;
    if (auto* pipe = popen("/usr/bin/hdiutil info -plist 2>/dev/null", "r")) {
        std::array<char, 16384> buffer;
        while (const auto count = fread(buffer.data(), 1, buffer.size(), pipe)) listing.append(buffer.data(), count);
        pclose(pipe);
    }
    const auto data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(listing.data()), static_cast<CFIndex>(listing.size()));
    const auto root = CFPropertyListCreateWithData(nullptr, data, kCFPropertyListImmutable, nullptr, nullptr);
    CFRelease(data);
    if (!root) return;
    const auto field = [](CFTypeRef owner, CFStringRef key, CFTypeID type) -> CFTypeRef {
        if (!owner || CFGetTypeID(owner) != CFDictionaryGetTypeID()) return nullptr;
        const auto value = CFDictionaryGetValue(static_cast<CFDictionaryRef>(owner), key);
        return value && CFGetTypeID(value) == type ? value : nullptr;
    };
    const auto text = [&field](CFTypeRef owner, CFStringRef key) {
        std::array<char, PATH_MAX> buffer{};
        const auto value = static_cast<CFStringRef>(field(owner, key, CFStringGetTypeID()));
        if (value) CFStringGetFileSystemRepresentation(value, buffer.data(), buffer.size());
        return std::string(buffer.data());
    };
    std::error_code error;
    const auto wanted = fs::weakly_canonical(source, error);
    std::vector<std::string> devices;
    const auto images = static_cast<CFArrayRef>(field(root, CFSTR("images"), CFArrayGetTypeID()));
    for (CFIndex index = 0; images && index < CFArrayGetCount(images); ++index) {
        const auto image = CFArrayGetValueAtIndex(images, index);
        if (fs::weakly_canonical(text(image, CFSTR("image-path")), error) != wanted) continue;
        const auto parts = static_cast<CFArrayRef>(field(image, CFSTR("system-entities"), CFArrayGetTypeID()));
        bool mounted = false;
        std::set<std::string> disks; // The same image can be attached more than once.
        for (CFIndex part = 0; parts && part < CFArrayGetCount(parts); ++part) {
            const auto entity = CFArrayGetValueAtIndex(parts, part);
            mounted |= !text(entity, CFSTR("mount-point")).empty();
            // "/dev/disk4s1" is a part of "/dev/disk4".
            const std::string prefix = "/dev/disk";
            const auto name = text(entity, CFSTR("dev-entry"));
            if (name.starts_with(prefix)) disks.insert(name.substr(0, name.find_first_not_of("0123456789", prefix.size())));
        }
        if (!mounted) devices.insert(devices.end(), disks.begin(), disks.end());
    }
    CFRelease(root);
    for (const auto& device : devices) diskImageCommand({"/usr/bin/hdiutil", "detach", "-force", device});
}

class MountedImage {
public:
    static Result<std::unique_ptr<MountedImage>> open(const std::string& source) {
        static std::mutex mountMutex;
        std::unique_lock lock(mountMutex);
        auto folder = TemporaryFolder::create(fs::canonical(fs::temp_directory_path()));
        if (!folder) return folder.error();
        auto mount = std::unique_ptr<MountedImage>(new MountedImage(std::move(folder.value()), std::move(lock)));
        const std::vector<std::string> attach{"/usr/bin/hdiutil", "attach", "-readonly", "-nobrowse",
            "-noautoopen", "-mount", "required", "-mountpoint", mount->root().string(), fs::absolute(source).string()};
        auto reasons = TemporaryFolder::create(fs::temp_directory_path());
        if (!reasons) return reasons.error();
        const auto reasonFile = (reasons.value()->path / "hdiutil.txt").string();
        auto attached = diskImageCommand(attach, {}, reasonFile);
        const auto failure = [&reasonFile] {
            std::ifstream input(reasonFile);
            std::string reason;
            // hdiutil can print warnings before the reason.
            for (std::string line; std::getline(input, line);) if (!line.empty()) reason = line;
            return reason;
        };
        // macOS can hold a valid image for a few seconds after another job used it.
        // Other failures, such as damage, get one more try.
        for (int retry = 0; !attached && retry < 10; ++retry) {
            if (retry > 0 && failure().find("temporarily unavailable") == std::string::npos) break;
            detachUnmounted(source);
            std::this_thread::sleep_for(std::chrono::seconds(1));
            attached = diskImageCommand(attach, {}, reasonFile);
        }
        struct statfs filesystem {};
        mount->mounted_ = statfs(mount->root().c_str(), &filesystem) == 0 &&
            mount->root() == fs::path(filesystem.f_mntonname);
        if (!mount->mounted_) detachUnmounted(source);
        if (!attached || !mount->mounted_) {
            const auto reason = failure();
            return Error{1, "macOS could not open the disk image" + (reason.empty() ? std::string() : ": " + reason)};
        }
        return mount;
    }

    ~MountedImage() {
        if (!mounted_) return;
        if (!diskImageCommand({"/usr/bin/hdiutil", "detach", root().string()})) {
            diskImageCommand({"/usr/bin/hdiutil", "detach", "-force", root().string()});
        }
    }

    const fs::path& root() const { return folder_->path; }

private:
    MountedImage(std::shared_ptr<TemporaryFolder> folder, std::unique_lock<std::mutex> lock)
        : lock_(std::move(lock)), folder_(std::move(folder)) {}
    std::unique_lock<std::mutex> lock_;
    std::shared_ptr<TemporaryFolder> folder_;
    bool mounted_ = false;
};

ArchiveEntry diskImageEntry(const fs::directory_entry& item, const fs::path& root) {
    struct stat info {};
    if (lstat(item.path().c_str(), &info) != 0) {
        throw fs::filesystem_error("Cannot read disk image item", item.path(),
                                   std::error_code(errno, std::generic_category()));
    }
    ArchiveEntry entry;
    entry.path = item.path().lexically_relative(root).generic_string();
    entry.isDirectory = S_ISDIR(info.st_mode);
    entry.isSymlink = S_ISLNK(info.st_mode);
    if (!entry.isDirectory) entry.size = static_cast<std::uint64_t>(info.st_size);
    entry.modified = info.st_mtime;
    entry.mode = info.st_mode & 0777;
    return entry;
}

Result<std::vector<ArchiveEntry>> listDiskImage(const std::string& source) try {
    auto mount = MountedImage::open(source);
    if (!mount) return mount.error();
    const auto& root = mount.value()->root();
    std::vector<ArchiveEntry> entries;
    for (const auto& item : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied)) {
        const auto type = item.symlink_status();
        if (!fs::is_regular_file(type) && !fs::is_directory(type) && !fs::is_symlink(type)) continue;
        const auto entry = diskImageEntry(item, root);
        if (!safePath(entry.path)) continue;
        if (entry.isSymlink && !isContainedLink(entry.path, fs::read_symlink(item.path()).string())) continue;
        entries.push_back(entry);
    }
    return entries;
} catch (const fs::filesystem_error& error) {
    return Error{1, error.what()};
}

Result<std::vector<std::uint8_t>> readDiskImageEntry(
    const std::string& source, const std::string& name, std::uint64_t limit) try {
    if (!safePath(name)) return Error{1, "Unsafe disk image entry path"};
    auto mount = MountedImage::open(source);
    if (!mount) return mount.error();
    auto item = mount.value()->root();
    for (const auto& component : fs::path(name)) {
        item /= component;
        if (fs::is_symlink(fs::symlink_status(item))) return Error{1, "Cannot preview a symbolic link"};
    }
    if (!fs::is_regular_file(item)) return Error{1, "Disk image file not found"};
    const auto size = fs::file_size(item);
    if (size > limit || size > std::vector<std::uint8_t>().max_size() ||
        size > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max())) {
        return Error{1, "Preview exceeds the size limit"};
    }
    std::ifstream input(item, std::ios::binary);
    std::vector<std::uint8_t> bytes(size);
    if (!input || (size && !input.read(reinterpret_cast<char*>(bytes.data()), size))) {
        return Error{1, "Cannot read disk image file"};
    }
    return bytes;
} catch (const fs::filesystem_error& error) {
    return Error{1, error.what()};
}
Status extractDiskImage(const std::string& source, const std::string& destination,
                        const ExtractOptions& options) try {
    auto mount = MountedImage::open(source);
    if (!mount) return Status::failure(mount.error().code, mount.error().message);

    const auto& input = mount.value()->root();
    fs::create_directories(destination);
    const auto root = fs::canonical(destination);
    const auto image = fs::canonical(source);
    Writer disk(archive_write_disk_new(), archive_write_free);
    archive_write_disk_set_options(disk.get(), ARCHIVE_EXTRACT_SECURE_SYMLINKS |
        ARCHIVE_EXTRACT_SECURE_NODOTDOT | ARCHIVE_EXTRACT_SAFE_WRITES | ARCHIVE_EXTRACT_TIME);

    std::uint64_t total = 0;
    std::uint64_t done = 0;
    if (options.progress) {
        for (const auto& item : fs::recursive_directory_iterator(input)) {
            const auto entry = diskImageEntry(item, input);
            if (item.is_regular_file() && selected(options, entry.path)) total += entry.size;
        }
    }
    const auto received = [&](std::uint64_t count) {
        done += count;
        if (options.progress) options.progress(std::min(done, total), total);
    };
    LinkWriter links;
    for (const auto& item : fs::recursive_directory_iterator(input)) {
        if (options.shouldCancel && options.shouldCancel()) return Status::failure(1, "Extraction cancelled");
        const auto type = item.symlink_status();
        if (!fs::is_regular_file(type) && !fs::is_directory(type) && !fs::is_symlink(type)) continue;
        const auto entry = diskImageEntry(item, input);
        if (!selected(options, entry.path)) continue;
        if (!safePath(entry.path)) return Status::failure(1, "Unsafe archive path: " + entry.path);
        if (entry.isDirectory && (!options.keepDirectoryStructure || options.skipEmptyDirectories)) continue;
        if (entry.isSymlink) {
            // Installer images usually link to /Applications. Such links are not listed either.
            const auto target = fs::read_symlink(item.path()).string();
            if (!options.keepDirectoryStructure || !isContainedLink(entry.path, target)) continue;
            if (options.includeEntry && !options.includeEntry(entry)) continue;
            const auto name = options.renameEntry ? options.renameEntry(entry.path) : entry.path;
            if (!safePath(name)) return Status::failure(1, "Unsafe destination path: " + name);
            links.add(entry, name, target);
            continue;
        }
        if (options.includeEntry && !options.includeEntry(entry)) continue;

        const auto name = options.renameEntry ? options.renameEntry(entry.path) : entry.path;
        if (!safePath(name)) return Status::failure(1, "Unsafe destination path: " + name);
        const auto relative = options.keepDirectoryStructure ? fs::path(name) : fs::path(name).filename();
        auto output = extractionPath(root, relative, entry, options);
        if (!output) return Status::failure(output.error().code, output.error().message);
        if (!output.value()) continue;
        std::error_code equivalentError;
        if (*output.value() == image || fs::equivalent(*output.value(), image, equivalentError)) {
            return Status::failure(1, "Cannot replace the open archive");
        }
        const auto quarantine = quarantineFor(options, root, *output.value());
        auto written = createFolders(root, output.value()->parent_path(), options);
        if (!written) return written;
        const bool newFolder = entry.isDirectory && !fs::exists(*output.value());
        written = entry.isDirectory ? writeEntry(disk.get(), item.path(), *output.value(), SourceLink::None)
            : copyStaged(item.path(), *output.value(), entry, options.shouldCancel, received, quarantine);
        if (written && newFolder) written = writeQuarantine(*output.value(), quarantine);
        if (!written) return written;
    }
    auto linked = links.finish(root, image, options);
    if (!linked) return linked;
    return archive_write_close(disk.get()) == ARCHIVE_OK ? linked
        : failed(disk.get(), "Cannot finish extraction");
} catch (const fs::filesystem_error& error) {
    return Status::failure(1, error.what());
}
#endif

std::uint64_t inputBytes(const std::vector<fs::path>& inputs) {
    std::uint64_t total = 0;
    std::error_code error;
    const auto add = [&](const fs::path& path) {
        if (!fs::is_regular_file(fs::symlink_status(path, error))) return;
        const auto size = fs::file_size(path, error);
        if (!error) total += size;
    };
    for (const auto& input : inputs) {
        add(input);
        fs::recursive_directory_iterator item(input, fs::directory_options::skip_permission_denied, error);
        for (; !error && item != fs::recursive_directory_iterator(); item.increment(error)) add(item->path());
        error.clear();
    }
    return total;
}

#ifdef __APPLE__
Status testDiskImage(const std::string& source, const ProgressCallback& progress,
                     const std::function<bool()>& shouldCancel) try {
    // This only reads the header. Stopping it halfway would leave the image attached.
    const bool readable = diskImageCommand({"/usr/bin/hdiutil", "imageinfo", source});
    if (shouldCancel && shouldCancel()) return Status::failure(1, "Archive test cancelled");
    if (!readable) return Status::failure(1, "The disk image is damaged");
    auto mount = MountedImage::open(source);
    if (!mount) return Status::failure(1, mount.error().message);
    const auto& root = mount.value()->root();
    std::uint64_t total = 0;
    std::uint64_t done = 0;
    for (const auto& item : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied)) {
        if (fs::is_regular_file(item.symlink_status())) total += item.file_size();
    }
    std::array<char, 65536> buffer;
    for (const auto& item : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied)) {
        if (!fs::is_regular_file(item.symlink_status())) continue;
        std::ifstream file(item.path(), std::ios::binary);
        std::uint64_t size = 0;
        while (file.read(buffer.data(), buffer.size()) || file.gcount()) {
            if (shouldCancel && shouldCancel()) return Status::failure(1, "Archive test cancelled");
            size += static_cast<std::uint64_t>(file.gcount());
            done += static_cast<std::uint64_t>(file.gcount());
            if (progress) progress(done, total);
        }
        if (!file.eof() || size != item.file_size()) {
            return Status::failure(1, item.path().lexically_relative(root).string() + ": Cannot read file");
        }
    }
    return Status::ok();
} catch (const fs::filesystem_error& error) {
    return Status::failure(1, error.what());
}
#endif

Status writeDiskImage(const fs::path& output, const std::vector<fs::path>& inputs,
                      const AddOptions& options, ProgressCallback progress) {
#ifdef __APPLE__
    auto temporary = TemporaryFolder::create(output.parent_path());
    if (!temporary) return Status::failure(temporary.error().code, temporary.error().message);
    const auto stage = temporary.value()->path;
    const auto contents = stage / "Contents";
    fs::create_directory(contents);
    // Copying is the first half of the work. hdiutil reports no progress for the second.
    const auto total = progress ? inputBytes(inputs) : 0;
    std::uint64_t done = 0;
    const auto copy = [&](const fs::path& source, const fs::path& target) {
        ArchiveEntry entry;
        struct stat info {};
        if (stat(source.c_str(), &info) != 0) return Status::failure(1, "Cannot read " + source.string());
        entry.mode = info.st_mode & 0777;
        entry.modified = info.st_mtime;
        return copyStaged(source, target, entry, options.shouldCancel, [&](std::uint64_t count) {
            done += count;
            if (progress && total) progress(std::min(done, total), total * 2);
        });
    };
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const auto& source = inputs[i];
        if (!includeSource(options, source, source.filename().string())) continue;
        const auto target = contents / source.filename();
        const auto linkRoot = options.linkRoot.empty() ? source : options.linkRoot;
        if (sourceLink(source, linkRoot) == SourceLink::Keep) {
            fs::copy_symlink(source, target);
            continue;
        }
        const auto sourceStatus = fs::status(source);
        if (fs::is_regular_file(sourceStatus)) {
            const auto copied = copy(source, target);
            if (!copied) return copied;
        } else if (fs::is_directory(sourceStatus)) {
            fs::create_directory(target);
            for (fs::recursive_directory_iterator it(source), end; it != end; ++it) {
                if (options.shouldCancel && options.shouldCancel()) return Status::failure(1, "Archive creation cancelled");
                const auto& path = it->path();
                const auto name = path.filename().string();
                const auto canonical = fs::weakly_canonical(path);
                const auto relative = source.filename() / path.lexically_relative(source);
                if ((!options.includeHidden && name.starts_with('.')) ||
                    !includeSource(options, path, relative.string()) || canonical == stage || canonical == output || canonical == options.excludedOutput) {
                    it.disable_recursion_pending();
                    continue;
                }
                const auto dest = target / path.lexically_relative(source);
                const auto link = sourceLink(path, linkRoot);
                if (link == SourceLink::Skip) continue;
                const auto type = link == SourceLink::Follow ? it->status() : it->symlink_status();
                if (link == SourceLink::Keep) fs::copy_symlink(path, dest);
                else if (fs::is_directory(type)) fs::create_directory(dest);
                else if (fs::is_regular_file(type)) {
                    const auto copied = copy(path, dest);
                    if (!copied) return copied;
                }
            }
        } else {
            return Status::failure(1, "Choose a regular file or directory for the disk image");
        }
    }

    const auto image = stage / "Disk Image.dmg";
    if (!diskImageCommand({"/usr/bin/hdiutil", "create", "-quiet", "-format", "UDZO", "-srcfolder", contents.string(),
                           "-volname", output.stem().string(), "-ov", image.string()}, options.shouldCancel)) {
        detachUnmounted(image);
        return Status::failure(1, options.shouldCancel && options.shouldCancel() ? "Archive creation cancelled"
                                                                                : "hdiutil could not create the disk image");
    }
    // hdiutil sometimes leaves the new image attached. After the rename it could not be opened.
    detachUnmounted(image);
    fs::rename(image, output);
    return Status::ok();
#else
    (void)output;
    (void)inputs;
    (void)options;
    (void)progress;
    return Status::failure(1, "Disk image creation requires macOS");
#endif
}

} // namespace

ArchiveReader::ArchiveReader(std::string path, std::optional<ZipArchive> zip)
    : path_(std::move(path)), zip_(std::move(zip)) {}

Result<ArchiveReader> ArchiveReader::open(const std::string& source) {
    auto volumes = joinArchiveVolumes(fs::u8path(source));
    if (!volumes) return volumes.error();
    const auto path = native::pathUtf8(volumes.value().file);
    const auto extension = lowerExtension(path);
    const auto finalize = [&](std::optional<ZipArchive> zip) {
        ArchiveReader archive(path, std::move(zip));
        archive.volumeStorage_ = std::move(volumes.value().storage);
        return archive;
    };
    if (extension == ".dmg") {
#ifdef __APPLE__
        if (!fs::is_regular_file(path)) return Error{1, "Disk image file not found"};
        return finalize(std::nullopt);
#else
        return Error{1, "Disk image browsing requires macOS"};
#endif
    }
    auto zip = ZipArchive::open(path);
    if (zip) return finalize(std::move(zip.value()));
    auto stream = openStream(path);
    if (!stream) return stream.error();
    archive_entry* first;
    const int result = archive_read_next_header(stream.value().get(), &first);
    if (result != ARCHIVE_OK && result != ARCHIVE_EOF) {
        return failed(stream.value().get(), "Cannot identify archive").error;
    }
    if (archive_format(stream.value().get()) == ARCHIVE_FORMAT_RAW &&
        archive_filter_code(stream.value().get(), 0) == ARCHIVE_FILTER_NONE && extension != ".br") {
        return Error{1, "Unrecognized archive format"};
    }
    return finalize(std::nullopt);
}

Result<std::vector<ArchiveEntry>> ArchiveReader::entries() const {
#ifdef __APPLE__
    if (lowerExtension(path_) == ".dmg") return listDiskImage(path_);
#endif
    if (zip_) return zip_->entries();
    auto reader = openStream(path_);
    if (!reader) return reader.error();
    auto* stream = reader.value().get();
    std::vector<ArchiveEntry> entries;
    archive_entry* header;
    int result;
    while ((result = archive_read_next_header(stream, &header)) == ARCHIVE_OK) {
        auto name = entryName(stream, header, path_);
        if (name.empty() || name == ".") continue;
        ArchiveEntry entry;
        entry.path = std::move(name);
        entry.isDirectory = archive_entry_filetype(header) == AE_IFDIR;
        entry.isSymlink = archive_entry_filetype(header) == AE_IFLNK;
        entry.mode = archive_entry_perm(header) & 0777;
        entry.isEncrypted = archive_entry_is_encrypted(header) > 0;
        entry.size = std::max<la_int64_t>(0, archive_entry_size(header));
        entry.modified = archive_entry_mtime(header);
        entries.push_back(std::move(entry));
    }
    if (result != ARCHIVE_EOF) return failed(stream, "Cannot list archive").error;
    return entries;
}

Result<std::vector<std::uint8_t>> ArchiveReader::readEntry(const std::string& name, std::uint64_t limit) const {
#ifdef __APPLE__
    if (lowerExtension(path_) == ".dmg") return readDiskImageEntry(path_, name, limit);
#endif
    if (zip_) {
        auto list = zip_->entries();
        if (!list) return list.error();
        const auto found = std::ranges::find(list.value(), name, &ArchiveEntry::path);
        if (found == list.value().end() || found->isDirectory || found->size > limit) {
            return Error{1, "File cannot be previewed"};
        }
        return zip_->readEntry(name);
    }
    auto reader = openStream(path_);
    if (!reader) return reader.error();
    auto* stream = reader.value().get();
    archive_entry* header;
    int status;
    while ((status = archive_read_next_header(stream, &header)) == ARCHIVE_OK) {
        if (entryName(stream, header, path_) != name) continue;
        if (archive_entry_filetype(header) != AE_IFREG || archive_entry_is_encrypted(header) == 1 ||
            archive_entry_hardlink(header) || archive_entry_size(header) > static_cast<la_int64_t>(limit)) {
            return Error{1, "File cannot be previewed"};
        }
        std::vector<std::uint8_t> data;
        std::array<std::uint8_t, 65536> buffer;
        for (;;) {
            const auto count = archive_read_data(stream, buffer.data(), buffer.size());
            if (count < 0) return failed(stream, "Cannot read preview").error;
            if (!count) return data;
            if (static_cast<std::uint64_t>(count) > limit - data.size()) return Error{1, "Preview exceeds the size limit"};
            data.insert(data.end(), buffer.begin(), buffer.begin() + count);
        }
    }
    return Error{1, "Archive entry not found: " + name};
}

Result<ArchiveStats> ArchiveReader::stats() const {
    if (zip_) return zip_->stats();
    auto list = entries();
    if (!list) return list.error();
    ArchiveStats stats;
    stats.entryCount = list.value().size();
    for (const auto& entry : list.value()) {
        if (entry.isDirectory) ++stats.folderCount;
        else {
            ++stats.fileCount;
            stats.totalSize += entry.size;
        }
    }
    return stats;
}

Result<std::string> ArchiveReader::comment() const {
    return zip_ ? zip_->comment() : Result<std::string>(std::string{});
}

Status ArchiveReader::extract(const std::string& destination, const ExtractOptions& options) const {
    if (zip_) return zip_->extract(destination, options);
#ifdef __APPLE__
    if (lowerExtension(path_) == ".dmg") return extractDiskImage(path_, destination, options);
#endif
    auto reader = openStream(path_, options.password);
    if (!reader) return Status::failure(reader.error().code, reader.error().message);
    auto* source = reader.value().get();
    Writer disk(archive_write_disk_new(), archive_write_free);
    int flags = ARCHIVE_EXTRACT_SECURE_SYMLINKS | ARCHIVE_EXTRACT_SECURE_NODOTDOT |
                ARCHIVE_EXTRACT_SAFE_WRITES | ARCHIVE_EXTRACT_TIME;
    archive_write_disk_set_options(disk.get(), flags);
    std::error_code directoryError;
    fs::create_directories(fs::u8path(destination), directoryError);
    if (directoryError) return Status::failure(1, directoryError.message());
    const auto root = fs::canonical(fs::u8path(destination), directoryError);
    if (directoryError) return Status::failure(1, directoryError.message());
    const auto received = streamProgress(source, path_, options.progress);
    LinkWriter links;
    std::map<std::string, fs::path> extracted;
    LinkedFiles missing;
    archive_entry* header;
    int result;
    while ((result = archive_read_next_header(source, &header)) == ARCHIVE_OK) {
        auto name = entryName(source, header, path_);
        if (name.empty() || name == "." || !selected(options, name)) continue;
        if (isZoneIdentifierPath(name)) continue;
        if (!safePath(name)) return Status::failure(1, "Unsafe archive path: " + name);
        const auto type = archive_entry_filetype(header);
        const char* hardlink = archive_entry_hardlink_utf8(header);
        if (!hardlink) hardlink = archive_entry_hardlink(header);
        // Some formats store the shared data with the last link instead of the first.
        const bool sharesData = hardlink && !(archive_entry_size_is_set(header) && archive_entry_size(header) > 0);
        if (!hardlink && type != AE_IFREG && type != AE_IFDIR && type != AE_IFLNK) {
            return Status::failure(1, "Unsupported archive entry: " + name);
        }
        if (type == AE_IFDIR && (!options.keepDirectoryStructure || options.skipEmptyDirectories)) continue;
        if (options.shouldCancel && options.shouldCancel()) return Status::failure(1, "Extraction cancelled");
        ArchiveEntry entry;
        entry.path = name;
        entry.isDirectory = type == AE_IFDIR;
        entry.isSymlink = !hardlink && type == AE_IFLNK;
        entry.mode = archive_entry_perm(header) & 0777;
        entry.size = std::max<la_int64_t>(0, archive_entry_size(header));
        entry.modified = archive_entry_mtime(header);
        if (options.includeEntry && !options.includeEntry(entry)) continue;
        const auto mapped = options.renameEntry ? options.renameEntry(name) : name;
        if (!safePath(mapped)) return Status::failure(1, "Unsafe destination path: " + mapped);
        const auto relative = options.keepDirectoryStructure ? fs::u8path(mapped) : fs::u8path(mapped).filename();
        if (entry.isSymlink) {
            const char* target = archive_entry_symlink_utf8(header);
            if (!target) target = archive_entry_symlink(header);
            if (options.keepDirectoryStructure) links.add(entry, relative, target ? target : "");
            continue;
        }
        const auto destinationPath = extractionPath(root, relative, entry, options);
        if (!destinationPath) return Status::failure(destinationPath.error().code, destinationPath.error().message);
        if (!destinationPath.value()) continue;
        const auto& output = *destinationPath.value();
        std::error_code equivalentError;
        if (output == fs::weakly_canonical(fs::u8path(path_)) || fs::equivalent(output, fs::u8path(path_), equivalentError)) {
            return Status::failure(1, "Cannot replace the open archive");
        }
        const auto quarantine = quarantineFor(options, root, output);
        const auto folder = createFolders(root, output.parent_path(), options);
        if (!folder) return folder;
        if (sharesData) {
            const auto original = entryPath(hardlink);
            if (const auto found = extracted.find(original); found != extracted.end()) {
                const auto copied = copyStaged(found->second, output, entry, options.shouldCancel, {}, quarantine);
                if (!copied) return copied;
                extracted[name] = output;
            } else {
                missing[original].emplace_back(entry, output);
            }
            continue;
        }
        if (!entry.isDirectory) {
            const auto status = writeEntryFile(source, header, output, entry, options.shouldCancel, received, quarantine);
            if (!status) return Status::failure(status.error.code, name + ": " + status.error.message);
            extracted[name] = output;
            continue;
        }
        const bool newFolder = !fs::exists(output);
        archive_entry_set_pathname_utf8(header, native::pathUtf8(output).c_str());
        // ISO images mark every folder read-only, which would block later changes to the extracted copy.
        const bool iso = (archive_format(source) & ARCHIVE_FORMAT_BASE_MASK) == ARCHIVE_FORMAT_ISO9660;
        archive_entry_set_perm(header, (archive_entry_perm(header) & 0777) | (iso ? 0200 : 0));
        if (archive_write_header(disk.get(), header) != ARCHIVE_OK) {
            return failed(disk.get(), "Cannot extract " + name);
        }
        if (archive_write_finish_entry(disk.get()) != ARCHIVE_OK) {
            return failed(disk.get(), "Cannot finish " + name);
        }
        if (newFolder) {
            const auto marked = writeQuarantine(output, quarantine);
            if (!marked) return marked;
        }
    }
    if (result != ARCHIVE_EOF) return failed(source, "Cannot extract archive");
    const auto recovered = extractLinkedFiles(path_, root, options, std::move(missing));
    if (!recovered) return recovered;
    auto linked = links.finish(root, fs::weakly_canonical(fs::u8path(path_), directoryError), options);
    if (!linked) return linked;
    return archive_write_close(disk.get()) == ARCHIVE_OK ? linked
                                                        : failed(disk.get(), "Cannot finish extraction");
}

Status ArchiveReader::test(const std::string& password, ProgressCallback progress,
                            std::function<bool()> shouldCancel) const {
    if (zip_) return zip_->test(password, std::move(progress), std::move(shouldCancel));
#ifdef __APPLE__
    if (lowerExtension(path_) == ".dmg") return testDiskImage(path_, progress, shouldCancel);
#endif
    auto reader = openStream(path_, password);
    if (!reader) return Status::failure(reader.error().code, reader.error().message);
    auto* stream = reader.value().get();
    const auto received = streamProgress(stream, path_, progress);
    archive_entry* header;
    int result;
    while ((result = archive_read_next_header(stream, &header)) == ARCHIVE_OK) {
        if (shouldCancel && shouldCancel()) return Status::failure(1, "Archive test cancelled");
        auto status = transferEntry(stream, nullptr, shouldCancel, received);
        if (!status) {
            const auto name = entryName(stream, header, path_);
            return Status::failure(status.error.code, name + ": " + status.error.message);
        }
    }
    return result == ARCHIVE_EOF ? Status::ok() : failed(stream, "Cannot test archive");
}

Status createArchiveFile(const fs::path& destination, const std::vector<fs::path>& inputs,
                         ArchiveFormat format, const AddOptions& options, ProgressCallback progress) try {
    const auto output = fs::weakly_canonical(destination);
    std::set<fs::path> names;
    if (inputs.empty()) return Status::failure(1, "Choose at least one input");
    for (const auto& input : inputs) {
        if (input.filename().empty() || !names.insert(input.filename()).second ||
            fs::weakly_canonical(input) == output) {
            return Status::failure(1, "Choose distinct inputs and a different output file");
        }
    }

    if (options.requireNew && !options.splitBytes) {
        const auto stage = TemporaryFolder::create(output.parent_path());
        if (!stage) return Status::failure(stage.error().code, stage.error().message);
        auto settings = options;
        settings.requireNew = false;
        settings.excludedOutput = stage.value()->path;
        const auto staged = stage.value()->path / output.filename();
        const auto created = createArchiveFile(staged, inputs, format, settings, std::move(progress));
        if (!created) return created;
        std::error_code error;
#ifdef _WIN32
        if (!MoveFileW(staged.c_str(), output.c_str())) {
            error = std::error_code(GetLastError(), std::system_category());
        }
#else
        fs::create_hard_link(staged, output, error);
#endif
        return error ? Status::failure(1, "Cannot publish " + native::pathUtf8(output) + ": " + error.message())
                     : Status::ok();
    }

    if (options.splitBytes) {
        const auto stage = TemporaryFolder::create(output.parent_path());
        if (!stage) return Status::failure(stage.error().code, stage.error().message);
        auto settings = options;
        settings.splitBytes = 0;
        settings.requireNew = false;
        settings.excludedOutput = stage.value()->path;
        const auto staged = stage.value()->path / output.filename();
        const auto created = createArchiveFile(staged, inputs, format, settings, std::move(progress));
        return created ? splitArchiveVolumes(staged, output, options.splitBytes) : created;
    }

    if (format == ArchiveFormat::Zip) {
        auto zip = ZipArchive::create(native::pathUtf8(destination));
        if (!zip) return Status::failure(zip.error().code, zip.error().message);
        auto settings = options;
        if (settings.excludedOutput.empty()) settings.excludedOutput = output;
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            if (options.shouldCancel && options.shouldCancel()) return Status::failure(1, "Archive creation cancelled");
            const auto& source = inputs[i];
            auto status = zip.value().addPath(native::pathUtf8(source), native::pathUtf8(source.filename()), settings);
            if (!status) return status;
        }
        if (!options.archiveComment.empty()) {
            auto status = zip.value().setComment(options.archiveComment);
            if (!status) return status;
        }
        return zip.value().save(std::move(progress), options.shouldCancel);
    }

    if (!options.password.empty() || options.compressionLevel != -1 || !options.archiveComment.empty()) {
        return Status::failure(1, "Password, compression level and comment options currently require ZIP");
    }
    if (format == ArchiveFormat::Dmg) return writeDiskImage(output, inputs, options, std::move(progress));
#ifdef _WIN32
    auto staging = TemporaryFolder::create(fs::absolute(output).parent_path());
    if (!staging) return Status::failure(staging.error().code, staging.error().message);
    const auto pattern = staging.value()->path / "archive";
    FileDescriptor fd{native::exclusiveFile(pattern, 0600)};
#else
    auto pattern = (output.parent_path() / ".bitsquash-XXXXXX").string();
    FileDescriptor fd{mkstemp(pattern.data())};
#endif
    if (fd.value < 0) return Status::failure(1, "Cannot create output file in " + native::pathUtf8(output.parent_path()));
    TemporaryOutput temporary{pattern};
    Writer stream(archive_write_new(), archive_write_free);
    auto status = configureWriter(stream.get(), format, options.threads);
    if (!status) return status;
    const int opened = format == ArchiveFormat::TarBrotli
        ? openBrotliWriter(stream.get(), fd.value) : archive_write_open_fd(stream.get(), fd.value);
    if (opened != ARCHIVE_OK) {
        return failed(stream.get(), "Cannot open output");
    }

    const auto total = progress ? inputBytes(inputs) : 0;
    std::uint64_t done = 0;
    const auto received = [&](std::uint64_t count) {
        done += count;
        if (progress && total) progress(std::min(done, total), total + 1);
    };
    status = [&] {
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const auto& source = inputs[i];
            if (!includeSource(options, source, native::pathUtf8(source.filename()))) continue;
            const auto linkRoot = options.linkRoot.empty() ? source : options.linkRoot;
            const auto link = sourceLink(source, linkRoot);
            auto added = writeEntry(stream.get(), source, source.filename(), link, options.shouldCancel, received);
            if (!added) return added;
            if (link != SourceLink::Keep && fs::is_directory(source)) {
                for (auto it = fs::recursive_directory_iterator(source); it != fs::recursive_directory_iterator(); ++it) {
                    if (options.shouldCancel && options.shouldCancel()) return Status::failure(1, "Archive creation cancelled");
                    const auto& child = it->path();
                    const auto filename = native::pathUtf8(child.filename());
                    std::error_code canonicalError;
                    const auto canonical = fs::weakly_canonical(child, canonicalError);
                    const auto relative = source.filename() / child.lexically_relative(source);
                    if ((!options.includeHidden && filename.starts_with('.')) ||
                        !includeSource(options, child, native::pathUtf8(relative)) || (!canonicalError && (canonical == output ||
                        canonical == temporary.path || canonical == options.excludedOutput))) {
                        it.disable_recursion_pending();
                        continue;
                    }
                    const auto childLink = sourceLink(child, linkRoot);
                    if (childLink == SourceLink::Skip) continue;
                    added = writeEntry(stream.get(), child, relative, childLink, options.shouldCancel, received);
                    if (!added) return added;
                }
            }
        }
        if (options.shouldCancel && options.shouldCancel()) return Status::failure(1, "Archive creation cancelled");
        if (archive_write_close(stream.get()) != ARCHIVE_OK) return failed(stream.get(), "Cannot finish archive");
        return Status::ok();
    }();
    // Without this, libarchive pads the unfinished entry to its full size while closing.
    if (!status) archive_write_fail(stream.get());
    stream.reset();
    if (native::closeFile(std::exchange(fd.value, -1)) != 0 && status) {
        return Status::failure(1, "Cannot close output file");
    }
    if (!status) return status;
    fs::rename(temporary.path, destination);
    temporary.path.clear();
    return Status::ok();
} catch (const fs::filesystem_error& error) {
    return Status::failure(1, error.what());
}

} // namespace bs
