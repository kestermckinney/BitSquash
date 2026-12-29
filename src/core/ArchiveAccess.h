#pragma once

#include "engine/ArchiveReader.h"
#include "ArchiveLayout.h"

#include <QJsonObject>
#include <QStringList>

namespace bs {

constexpr int archivePasswordRequired = -42;

struct ArchiveHelper {
    QString name;
    QString extension;
    QString executable;
    QStringList listArguments;
    QStringList readArguments;
    QStringList testArguments;
};

Result<ArchiveHelper> parseArchiveHelper(const QJsonObject& definition);
QList<ArchiveHelper> archiveHelpers();
QString sevenZipExecutable();

class ArchiveAccess {
public:
    static Result<ArchiveAccess> open(const std::string& source, const std::string& password = {});
    bool isZip() const { return native_ && native_->isZip(); }
    bool isEditableZip() const { return native_ && native_->isEditableZip(); }
    bool isEditableSevenZip() const { return editableSevenZip_; }
    bool hasPackedSizes() const { return isZip() || sevenZip_; }
    QString formatName() const;
    Result<std::vector<ArchiveEntry>> entries() const;
    Result<ArchiveStats> stats() const;
    Result<std::string> comment() const;
    Result<std::vector<std::uint8_t>> readEntry(const std::string& entry, std::uint64_t limit) const;
    Status extract(const std::string& destination, const ExtractOptions& options) const;
    Status test(const std::string& password, ProgressCallback progress = {},
                std::function<bool()> shouldCancel = {}) const;

private:
    std::optional<ArchiveReader> native_;
    std::shared_ptr<TemporaryFolder> volumeStorage_;
    std::optional<ArchiveHelper> helper_;
    bool sevenZip_ = false;
    bool editableSevenZip_ = false;
    QString path_;
    QString original_;
    std::string password_;
    std::vector<ArchiveEntry> entries_;
};

Status createArchive(const std::filesystem::path& destination,
                     const std::vector<std::filesystem::path>& inputs,
                     ArchiveFormat format, const AddOptions& options = {},
                     ProgressCallback progress = {}, const ArchiveLayout& layout = {});

Status runSevenZipEdit(const QString& archive, const QString& command, const QStringList& entries,
                       const QString& workingDirectory = {});

} // namespace bs
