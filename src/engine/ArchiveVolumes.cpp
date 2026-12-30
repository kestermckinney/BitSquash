#include "ArchiveVolumes.h"
#include "NativeFile.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <random>
#ifndef _WIN32
#include <unistd.h>
#endif

namespace bs {
namespace {

namespace fs = std::filesystem;

int partIndex(std::string_view suffix) {
    if (suffix.size() != 4 || suffix.front() != '.') return 0;
    int index = 0;
    const auto end = suffix.data() + suffix.size();
    const auto [position, error] = std::from_chars(suffix.data() + 1, end, index);
    return error == std::errc{} && position == end && index > 0 ? index : 0;
}

fs::path volumePath(const fs::path& base, unsigned index) {
    std::ostringstream suffix;
    suffix << '.' << std::setfill('0') << std::setw(3) << index;
    auto result = base;
    result += suffix.str();
    return result;
}

} // namespace

TemporaryFolder::~TemporaryFolder() {
    std::error_code error;
    fs::remove_all(path, error);
}

Result<std::shared_ptr<TemporaryFolder>> TemporaryFolder::create(const fs::path& parent) {
#ifdef _WIN32
    std::random_device random;
    for (int attempt = 0; attempt < 100; ++attempt) {
        auto path = parent / (".bitsquash-" + std::to_string(random()));
        std::error_code error;
        if (fs::create_directory(path, error)) return std::make_shared<TemporaryFolder>(std::move(path));
        if (error && error != std::errc::file_exists) break;
    }
    return Error{1, "Cannot create a temporary folder in " + native::pathUtf8(parent)};
#else
    auto pattern = (parent / ".bitsquash-XXXXXX").string();
    if (!mkdtemp(pattern.data())) return Error{1, "Cannot create a temporary folder in " + native::pathUtf8(parent)};
    return std::make_shared<TemporaryFolder>(pattern);
#endif
}

Result<JoinedArchive> joinArchiveVolumes(const fs::path& path) try {
    const int index = partIndex(native::pathUtf8(path.extension()));
    if (!index) return JoinedArchive{path, {}};

    const auto absolute = fs::absolute(path);
    const auto base = absolute.parent_path() / absolute.stem();
    const auto prefix = native::pathUtf8(base.filename());
    int lastPart = index;
    for (const auto& entry : fs::directory_iterator(base.parent_path())) {
        const auto filename = native::pathUtf8(entry.path().filename());
        if (!filename.starts_with(prefix)) continue;
        lastPart = std::max(lastPart, partIndex(std::string_view(filename).substr(prefix.size())));
    }

    for (int part = 1; part <= lastPart; ++part) {
        auto filename = volumePath(base, part);
        if (!fs::is_regular_file(filename)) return Error{1, "Missing archive part: " + native::pathUtf8(filename.filename())};
    }

    auto temporary = TemporaryFolder::create(fs::temp_directory_path());
    if (!temporary) return temporary.error();
    const auto joined = temporary.value()->path / base.filename();
    std::ofstream output(joined, std::ios::binary);
    if (!output) return Error{1, "Cannot create a temporary copy of the split archive"};
    for (int part = 1; part <= lastPart; ++part) {
        const auto filename = volumePath(base, part);
        std::ifstream input(filename, std::ios::binary);
        if (!input || !(output << input.rdbuf())) return Error{1, "Cannot read archive part: " + native::pathUtf8(filename.filename())};
    }
    output.close();
    if (!output) return Error{1, "Cannot finish the temporary copy of the split archive"};
    return JoinedArchive{joined, std::move(temporary.value())};
} catch (const fs::filesystem_error& error) {
    return Error{1, error.what()};
}

Status splitArchiveVolumes(const fs::path& source, const fs::path& output, std::uint64_t partSize) try {
    if (!partSize) return Status::failure(1, "Choose a nonzero part size");
    const auto size = fs::file_size(source);
    const auto count = size / partSize + (size % partSize != 0);
    if (count == 0 || count > 999) return Status::failure(1, "Choose a size that creates between 1 and 999 parts");
    const auto base = fs::absolute(output);
    const auto prefix = native::pathUtf8(base.filename());
    for (const auto& entry : fs::directory_iterator(base.parent_path())) {
        const auto name = native::pathUtf8(entry.path().filename());
        if (name.starts_with(prefix) && partIndex(std::string_view(name).substr(prefix.size()))) {
            return Status::failure(1, "An archive part already exists: " + name);
        }
    }
    const auto stage = TemporaryFolder::create(base.parent_path());
    if (!stage) return Status::failure(stage.error().code, stage.error().message);
    const auto stagedBase = stage.value()->path / base.filename();
    std::ifstream input(source, std::ios::binary);
    if (!input) return Status::failure(1, "Cannot read the archive to split");
    std::vector<char> buffer(256 * 1024);
    auto remaining = size;
    for (unsigned part = 1; part <= count; ++part) {
        std::ofstream chunk(volumePath(stagedBase, part), std::ios::binary);
        for (auto left = std::min<std::uint64_t>(remaining, partSize); left > 0;) {
            const auto bytes = std::min<std::uint64_t>(left, buffer.size());
            if (!input.read(buffer.data(), bytes) || !chunk.write(buffer.data(), bytes)) {
                return Status::failure(1, "Cannot write archive part " + std::to_string(part));
            }
            left -= bytes;
            remaining -= bytes;
        }
        chunk.close();
        if (!chunk) return Status::failure(1, "Cannot finish archive part " + std::to_string(part));
    }

    for (unsigned part = 1; part <= count; ++part) {
        std::error_code error;
        const auto target = volumePath(base, part);
        fs::create_hard_link(volumePath(stagedBase, part), target, error);
        if (!error) continue;
        for (unsigned published = 1; published < part; ++published) {
            std::error_code rollback;
            const auto previous = volumePath(base, published);
            if (fs::equivalent(previous, volumePath(stagedBase, published), rollback)) fs::remove(previous, rollback);
        }
        return Status::failure(1, "Cannot publish " + native::pathUtf8(target) + ": " + error.message());
    }
    return Status::ok();
} catch (const fs::filesystem_error& error) {
    return Status::failure(1, error.what());
}

} // namespace bs
