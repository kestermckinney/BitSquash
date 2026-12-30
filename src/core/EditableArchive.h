#pragma once

#include "ArchiveAccess.h"

namespace bs {

class EditableArchive {
public:
    static Result<EditableArchive> open(const QString& path, bool sevenZip);
    Result<std::vector<ArchiveEntry>> entries() const;
    Status addPath(const std::string& source, const std::string& target, const AddOptions& options = {});
    Status addFile(const std::string& target, const std::string& source, const AddOptions& options = {});
    Status addDirectoryEntry(const std::string& path);
    Status removeEntry(const std::string& path);
    Status renameEntry(const std::string& from, const std::string& to);
    Status setComment(const std::string& comment);
    Status changePassword(const std::string& oldPassword, const std::string& newPassword);
    Result<bool> testEntry(const std::string& path, const std::string& password);
    Status save();

private:
    Status flushRemovals();
    Status commit();
    std::string quarantine_;
    QString path_;
    std::optional<ZipArchive> zip_;
    QStringList removals_;
    QList<QPair<QString, QString>> renames_;
};

} // namespace bs
