#include "ExtractionWriter.h"
#include "ExtractionPath.h"

#include <atomic>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <utility>

namespace bs {
namespace {

namespace fs = std::filesystem;

fs::path temporaryName(const fs::path& target) {
    static std::atomic<unsigned> sequence{0};
    return target.parent_path() /
        (".bitsquash-" + std::to_string(getpid()) + '-' + std::to_string(++sequence));
}

Status systemFailure(const std::string& context) {
    return Status::failure(1, context + ": " + std::strerror(errno));
}

} // namespace

StagedFile::StagedFile(fs::path target, fs::path temporary, int descriptor)
    : target_(std::move(target)), temporary_(std::move(temporary)), descriptor_(descriptor) {}

StagedFile::StagedFile(StagedFile&& other) noexcept
    : target_(std::move(other.target_)), temporary_(std::exchange(other.temporary_, {})),
      descriptor_(std::exchange(other.descriptor_, -1)) {}

StagedFile::~StagedFile() {
    if (descriptor_ >= 0) close(descriptor_);
    std::error_code ignored;
    if (!temporary_.empty()) fs::remove(temporary_, ignored);
}

Result<StagedFile> StagedFile::create(const fs::path& target, unsigned mode) {
    mode &= 0777;
    for (int attempt = 0; attempt < 100; ++attempt) {
        auto temporary = temporaryName(target);
        const int descriptor = open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode ? mode : 0666);
        if (descriptor >= 0) return StagedFile(target, std::move(temporary), descriptor);
        if (errno != EEXIST) break;
    }
    return systemFailure("Cannot write file: " + target.string()).error;
}

Status StagedFile::write(const void* data, std::size_t size) {
    const auto* bytes = static_cast<const char*>(data);
    while (size > 0) {
        const auto count = ::write(descriptor_, bytes, size);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return systemFailure("Write failed: " + target_.string());
        bytes += count;
        size -= static_cast<std::size_t>(count);
    }
    return Status::ok();
}

Status StagedFile::resize(std::uint64_t size) {
    return ftruncate(descriptor_, static_cast<off_t>(size)) == 0 ? Status::ok()
        : systemFailure("Write failed: " + target_.string());
}

Status StagedFile::commit(std::int64_t modified) {
    if (close(std::exchange(descriptor_, -1)) != 0) return systemFailure("Write failed: " + target_.string());
    std::error_code error;
    if (modified > 0) {
        fs::last_write_time(temporary_, fs::file_time_type::clock::from_sys(
            std::chrono::sys_seconds(std::chrono::seconds(modified))), error);
    }
    fs::rename(temporary_, target_, error);
    if (error) return Status::failure(1, "Cannot write file: " + target_.string() + ": " + error.message());
    temporary_.clear();
    return Status::ok();
}

bool isContainedLink(const fs::path& link, const std::string& target) {
    const fs::path destination(target);
    if (target.empty() || target.find('\0') != std::string::npos || destination.is_absolute()) return false;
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
            published = rename(entry.path);
            const fs::path source(entry.path);
            auto resolved = (source.parent_path() / original).lexically_normal();
            if (!resolved.has_filename()) resolved = resolved.parent_path();
            if (isContainedLink(source, original) && !resolved.empty() && resolved != ".") {
                const auto mapped = rename(resolved.generic_string());
                if (mapped != resolved.generic_string() || published != source) {
                    target = fs::path(mapped).lexically_relative(published.parent_path()).generic_string();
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
        fs::create_directories(path.parent_path(), error);
        const auto temporary = temporaryName(path);
        if (!error) fs::create_symlink(target, temporary, error);
        if (!error) {
            fs::rename(temporary, path, error);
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
