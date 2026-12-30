#include "ExtractionWriter.h"
#include "ExtractionPath.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include "NativeFile.h"
#include <utility>
#ifdef __APPLE__
#include <sys/xattr.h>
#endif

namespace bs {
namespace {

namespace fs = std::filesystem;

fs::path temporaryName(const fs::path& target) {
    static std::atomic<unsigned> sequence{0};
    return target.parent_path() /
        (".bitsquash-" + std::to_string(native::processId()) + '-' + std::to_string(++sequence));
}

Status systemFailure(const std::string& context) {
    return Status::failure(1, context + ": " + std::strerror(errno));
}

#ifdef __APPLE__
constexpr const char* quarantineAttribute = "com.apple.quarantine";

Status quarantineResult(int result, const fs::path& file) {
    // Some volumes store no attributes. Inside a sandbox, macOS adds its own mark and rejects ours.
    if (result == 0 || errno == ENOTSUP || errno == EPERM) return Status::ok();
    return systemFailure("Cannot mark as downloaded: " + file.string());
}
#endif

} // namespace

StagedFile::StagedFile(fs::path target, fs::path temporary, int descriptor)
    : target_(std::move(target)), temporary_(std::move(temporary)), descriptor_(descriptor) {}

StagedFile::StagedFile(StagedFile&& other) noexcept
    : target_(std::move(other.target_)), temporary_(std::exchange(other.temporary_, {})),
      descriptor_(std::exchange(other.descriptor_, -1)) {}

StagedFile::~StagedFile() {
    if (descriptor_ >= 0) native::closeFile(descriptor_);
    std::error_code ignored;
    if (!temporary_.empty()) fs::remove(temporary_, ignored);
}

std::string readQuarantine(const fs::path& file) {
#ifdef __APPLE__
    char value[1024];
    const auto size = getxattr(file.c_str(), quarantineAttribute, value, sizeof(value), 0, 0);
    if (size > 0) return std::string(value, static_cast<std::size_t>(size));
#else
    (void)file;
#endif
    return {};
}

Status writeQuarantine(const fs::path& file, const std::string& value) {
#ifdef __APPLE__
    if (!value.empty()) {
        return quarantineResult(setxattr(file.c_str(), quarantineAttribute, value.data(), value.size(), 0, XATTR_NOFOLLOW), file);
    }
#else
    (void)file;
    (void)value;
#endif
    return Status::ok();
}

std::string inheritedQuarantine(const std::string& archiveValue) {
    const auto end = archiveValue.find(';');
    if (end == std::string::npos || end == 0 || end > 4 ||
        !std::all_of(archiveValue.begin(), archiveValue.begin() + end, [](unsigned char c) { return std::isxdigit(c); })) {
        return archiveValue;
    }
    constexpr unsigned long userApproved = 0x0040;
    char flags[8];
    std::snprintf(flags, sizeof(flags), "%04lx", std::stoul(archiveValue.substr(0, end), nullptr, 16) & ~userApproved);
    return flags + archiveValue.substr(end);
}

std::string quarantineFor(const ExtractOptions& options, const fs::path& root, const fs::path& output) {
    if (options.quarantineApps) return options.quarantine;
    for (const auto& part : output.lexically_relative(root)) {
        auto extension = native::pathUtf8(part.extension());
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return std::tolower(c); });
        if (extension == ".app") return {};
    }
    return options.quarantine;
}

Status createFolders(const fs::path& root, const fs::path& folder, const ExtractOptions& options) {
    std::vector<fs::path> missing;
    std::error_code error;
    for (auto path = folder; path != root && path.has_relative_path() && !fs::exists(path, error); path = path.parent_path()) {
        missing.push_back(path);
    }
    fs::create_directories(folder, error);
    if (error) return Status::failure(1, "Cannot create folder: " + native::pathUtf8(folder));
    for (const auto& path : missing) {
        const auto marked = writeQuarantine(path, quarantineFor(options, root, path));
        if (!marked) return marked;
    }
    return Status::ok();
}

Result<StagedFile> StagedFile::create(const fs::path& target, unsigned mode, const std::string& quarantine) {
    mode &= 0777;
    for (int attempt = 0; attempt < 100; ++attempt) {
        auto temporary = temporaryName(target);
        const int descriptor = native::exclusiveFile(temporary, mode ? mode : 0666);
        if (descriptor >= 0) {
            StagedFile file(target, std::move(temporary), descriptor);
#ifdef __APPLE__
            // Mark the file before it gets its final name, so it is never visible unmarked.
            if (!quarantine.empty()) {
                const auto marked = quarantineResult(
                    fsetxattr(descriptor, quarantineAttribute, quarantine.data(), quarantine.size(), 0, 0), target);
                if (!marked) return marked.error;
            }
#else
            (void)quarantine;
#endif
            return file;
        }
        if (errno != EEXIST) break;
    }
    return systemFailure("Cannot write file: " + native::pathUtf8(target)).error;
}

Status StagedFile::write(const void* data, std::size_t size) {
    const auto* bytes = static_cast<const char*>(data);
    while (size > 0) {
        const auto count = native::writeFile(descriptor_, bytes, size);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return systemFailure("Write failed: " + native::pathUtf8(target_));
        bytes += count;
        size -= static_cast<std::size_t>(count);
    }
    return Status::ok();
}

Status StagedFile::resize(std::uint64_t size) {
    return native::resizeFile(descriptor_, size) == 0 ? Status::ok()
        : systemFailure("Write failed: " + native::pathUtf8(target_));
}

Status StagedFile::commit(std::int64_t modified) {
    if (native::closeFile(std::exchange(descriptor_, -1)) != 0) return systemFailure("Write failed: " + native::pathUtf8(target_));
    std::error_code error;
    if (modified > 0) {
        fs::last_write_time(temporary_, native::fileTime(
            std::chrono::sys_seconds(std::chrono::seconds(modified))), error);
    }
    fs::rename(temporary_, target_, error);
    if (error) return Status::failure(1, "Cannot write file: " + native::pathUtf8(target_) + ": " + error.message());
    temporary_.clear();
    return Status::ok();
}

bool isContainedLink(const fs::path& link, const std::string& target) {
    const auto destination = fs::u8path(target);
    if (target.empty() || target.find('\0') != std::string::npos || destination.has_root_path()) return false;
    auto depth = std::distance(link.begin(), link.end()) - 1;
    bool descended = false;
    for (const auto& part : destination) {
        if (part.empty() || part == ".") continue;
        if (part != "..") {
            descended = true;
            continue;
        }
        // "name/.." could climb out if another link sits at "name".
        if (descended || --depth < 0) return false;
    }
    return true;
}

void LinkWriter::add(ArchiveEntry entry, fs::path relative, std::string target) {
    links_.push_back({std::move(entry), std::move(relative), std::move(target)});
}

Status LinkWriter::finish(const fs::path& root, const fs::path& archive, const ExtractOptions& options) const {
    const auto& rename = options.publishedName ? options.publishedName : options.renameEntry;
    std::vector<std::string> skipped;
    std::error_code error;
    for (const auto& [entry, relative, original] : links_) {
        if (options.shouldCancel && options.shouldCancel()) return Status::failure(1, "Extraction cancelled");
        fs::path published = relative;
        auto target = original;
        if (rename) {
            published = fs::u8path(rename(entry.path));
            const auto source = fs::u8path(entry.path);
            auto resolved = (source.parent_path() / fs::u8path(original)).lexically_normal();
            if (!resolved.has_filename()) resolved = resolved.parent_path();
            if (isContainedLink(source, original) && !resolved.empty() && resolved != ".") {
                const auto mapped = rename(resolved.generic_string());
                if (mapped != resolved.generic_string() || published != source) {
                    target = native::pathUtf8(fs::u8path(mapped).lexically_relative(published.parent_path()));
                }
            }
        }
        if (!isContainedLink(published, target)) {
            skipped.push_back(entry.path);
            continue;
        }
        const auto output = extractionPath(root, relative, entry, options);
        if (!output) return Status::failure(output.error().code, output.error().message);
        if (!output.value()) continue;
        const auto& path = *output.value();
        if (path == archive || (!fs::is_symlink(path, error) && fs::equivalent(path, archive, error))) {
            return Status::failure(1, "Cannot replace the open archive");
        }
        const auto folder = createFolders(root, path.parent_path(), options);
        if (!folder) return folder;
        const auto temporary = temporaryName(path);
        error.clear();
        const auto destination = fs::u8path(target);
        native::createLink(destination, temporary, error);
        if (!error) {
#ifdef _WIN32
            std::error_code lookup;
            const DWORD attributes = GetFileAttributesW(path.c_str());
            const bool directoryLink = attributes != INVALID_FILE_ATTRIBUTES &&
                (attributes & FILE_ATTRIBUTE_DIRECTORY) && fs::is_symlink(fs::symlink_status(path, lookup));
            if (directoryLink) {
                const auto backup = temporaryName(path);
                fs::rename(path, backup, error);
                if (!error) {
                    fs::rename(temporary, path, error);
                    std::error_code cleanup;
                    if (error) fs::rename(backup, path, cleanup);
                    else fs::remove(backup, cleanup);
                }
            } else {
                fs::rename(temporary, path, error);
            }
#else
            fs::rename(temporary, path, error);
#endif
            std::error_code ignored;
            if (error) fs::remove(temporary, ignored);
        }
        if (error) return Status::failure(1, "Cannot create link " + entry.path + ": " + error.message());
    }
    auto result = Status::ok();
    if (!skipped.empty()) {
        result.warning = "Skipped " + std::to_string(skipped.size()) +
            (skipped.size() == 1 ? " link that points" : " links that point") + " outside the extracted folder: ";
        for (std::size_t index = 0; index < skipped.size() && index < 5; ++index) {
            result.warning += (index ? ", " : "") + skipped[index];
        }
        if (skipped.size() > 5) result.warning += ", …";
    }
    return result;
}

} // namespace bs
