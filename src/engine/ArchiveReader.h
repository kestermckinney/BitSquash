#pragma once

#include "ZipArchive.h"
#include "ArchiveVolumes.h"

#include <filesystem>
#include <optional>

namespace bs {

class ArchiveReader {
public:
    static Result<ArchiveReader> open(const std::string& path);
    bool isZip() const { return zip_.has_value(); }
    bool isEditableZip() const { return isZip() && !volumeStorage_; }
    Result<std::vector<ArchiveEntry>> entries() const;
    Result<ArchiveStats> stats() const;
    Result<std::vector<std::uint8_t>> readEntry(const std::string& entry, std::uint64_t limit) const;
    Result<std::string> comment() const;
    Status extract(const std::string& destination, const ExtractOptions& options) const;
    Status test(const std::string& password, ProgressCallback progress = {},
                std::function<bool()> shouldCancel = {}) const;

private:
    ArchiveReader(std::string path, std::optional<ZipArchive> zip);
    std::string path_;
    std::shared_ptr<TemporaryFolder> volumeStorage_;
    std::optional<ZipArchive> zip_;
};

enum class ArchiveFormat { Zip, Tar, TarGzip, TarBzip2, TarXz, TarCompress, TarZstd, TarBrotli, SevenZip, Xar, Iso, Dmg };

Status createArchiveFile(const std::filesystem::path& destination,
                         const std::vector<std::filesystem::path>& inputs,
                         ArchiveFormat format, const AddOptions& options = {},
                         ProgressCallback progress = {});

} // namespace bs
