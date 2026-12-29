#include "ArchiveVolumes.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <unistd.h>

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
    return fs::path(base.string() + suffix.str());
}

} // namespace

TemporaryFolder::~TemporaryFolder() {
    std::error_code error;
    fs::remove_all(path, error);
}

Result<std::shared_ptr<TemporaryFolder>> TemporaryFolder::create(const fs::path& parent) {
    auto pattern = (parent / ".bitsquash-XXXXXX").string();
    if (!mkdtemp(pattern.data())) return Error{1, "Cannot create a temporary folder in " + parent.string()};
    return std::make_shared<TemporaryFolder>(pattern);
}

Result<JoinedArchive> joinArchiveVolumes(const fs::path& path) try {
    const int index = partIndex(path.extension().string());
    if (!index) return JoinedArchive{path, {}};

    const auto absolute = fs::absolute(path);
    const auto base = absolute.parent_path() / absolute.stem();
    const auto prefix = base.filename().string();
    int lastPart = index;
    for (const auto& entry : fs::directory_iterator(base.parent_path())) {
        const auto filename = entry.path().filename().string();
        if (!filename.starts_with(prefix)) continue;
        lastPart = std::max(lastPart, partIndex(std::string_view(filename).substr(prefix.size())));
    }

    for (int part = 1; part <= lastPart; ++part) {
        auto filename = volumePath(base, part);
        if (!fs::is_regular_file(filename)) return Error{1, "Missing archive part: " + filename.filename().string()};
    }

    auto temporary = TemporaryFolder::create(fs::temp_directory_path());
    if (!temporary) return temporary.error();
    const auto joined = temporary.value()->path / base.filename();
    std::ofstream output(joined, std::ios::binary);
    if (!output) return Error{1, "Cannot create a temporary copy of the split archive"};
    for (int part = 1; part <= lastPart; ++part) {
        const auto filename = volumePath(base, part);
        std::ifstream input(filename, std::ios::binary);
        if (!input || !(output << input.rdbuf())) return Error{1, "Cannot read archive part: " + filename.filename().string()};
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
    const auto prefix = base.filename().string();
    for (const auto& entry : fs::directory_iterator(base.parent_path())) {
        const auto name = entry.path().filename().string();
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
        return Status::failure(1, "Cannot publish " + target.string() + ": " + error.message());
    }
    return Status::ok();
} catch (const fs::filesystem_error& error) {
    return Status::failure(1, error.what());
}

} // namespace bs
