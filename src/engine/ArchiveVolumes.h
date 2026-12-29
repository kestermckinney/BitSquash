#pragma once

#include "Result.h"

#include <filesystem>
#include <memory>
#include <vector>

namespace bs {

class TemporaryFolder {
public:
    static Result<std::shared_ptr<TemporaryFolder>> create(const std::filesystem::path& parent);
    explicit TemporaryFolder(std::filesystem::path folder) : path(std::move(folder)) {}
    ~TemporaryFolder();

    const std::filesystem::path path;
};

struct JoinedArchive {
    std::filesystem::path file;
    std::shared_ptr<TemporaryFolder> storage;
};

Result<JoinedArchive> joinArchiveVolumes(const std::filesystem::path& path);
Status splitArchiveVolumes(const std::filesystem::path& source, const std::filesystem::path& output,
                           std::uint64_t partSize);

} // namespace bs
