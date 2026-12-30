#include "EditableArchive.h"

#include "engine/SourceFilter.h"

#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>

#include <algorithm>

namespace bs {
namespace {

namespace fs = std::filesystem;

bool safe(const QString& name) {
    if (name.startsWith('/') || name.contains('\\') || name.contains(':') || name.contains(QChar::Null) ||
        name.contains('\n') || name.contains('\r')) return false;
    for (const auto& part : name.split('/')) {
        if (part.isEmpty() || part == "." || part == "..") return false;
    }
    return true;
}

Status stageInput(const fs::path& file, const fs::path& stage, const fs::path& relative,
                  const AddOptions& options, const fs::path& linkRoot) try {
    const auto link = sourceLink(file, linkRoot);
    if (link == SourceLink::Skip) return Status::ok();
    const auto type = link == SourceLink::Follow ? fs::status(file) : fs::symlink_status(file);
    if (!includeSource(options, file, relative.generic_string())) return Status::ok();
    const auto dest = stage / relative;
    fs::create_directories(dest.parent_path());
    if (link == SourceLink::Keep) {
        native::copyLinkForSevenZip(file, dest);
    } else if (fs::is_directory(type)) {
        fs::create_directory(dest);
        for (const auto& child : fs::directory_iterator(file)) {
            if (!options.includeHidden && native::pathUtf8(child.path().filename()).starts_with('.')) continue;
            auto result = stageInput(child.path(), stage, relative / child.path().filename(), options, linkRoot);
            if (!result) return result;
        }
    } else if (fs::is_regular_file(type)) {
        fs::copy_file(file, dest);
        fs::last_write_time(dest, fs::last_write_time(file));
    } else {
        return Status::failure(1, "Choose a regular file or directory.");
    }
    return Status::ok();
} catch (const fs::filesystem_error& error) {
    return Status::failure(1, error.what());
}

Status unsupported() {
    return Status::failure(1, "This operation requires a ZIP archive.");
}

} // namespace

Result<EditableArchive> EditableArchive::open(const QString& path, bool sevenZip) {
    EditableArchive archive;
    archive.path_ = path;
    archive.quarantine_ = readQuarantine(fs::u8path(path.toStdString()));
    if (sevenZip) {
        auto probe = ArchiveAccess::open(path.toStdString());
        if (!probe) return probe.error();
        if (!probe.value().isEditableSevenZip()) return Error{1, "Editing requires a non-solid, unencrypted 7z archive."};
    } else {
        auto zip = ZipArchive::openWritable(path.toStdString());
        if (!zip) return zip.error();
        archive.zip_.emplace(std::move(zip.value()));
    }
    return archive;
}

Result<std::vector<ArchiveEntry>> EditableArchive::entries() const {
    if (zip_) return zip_->entries();
    auto archive = ArchiveAccess::open(path_.toStdString());
    if (!archive) return archive.error();
    return archive.value().entries();
}

Status EditableArchive::flushRemovals() {
    if (removals_.isEmpty()) return Status::ok();
    auto status = runSevenZipEdit(path_, "d", removals_);
    if (status) removals_.clear();
    return status;
}

Status EditableArchive::addPath(const std::string& source, const std::string& target, const AddOptions& options) {
    if (zip_) return zip_->addPath(source, target, options);
    const auto name = QString::fromStdString(target);
    if (!safe(name) || !options.password.empty()) return Status::failure(1, "Unsupported 7z entry path or password.");
    QTemporaryDir stage;
    if (!stage.isValid()) return Status::failure(1, stage.errorString().toStdString());
    auto copied = stageInput(fs::u8path(source), fs::u8path(stage.path().toStdString()), fs::u8path(target), options,
                             options.linkRoot.empty() ? fs::u8path(source) : options.linkRoot);
    if (!copied || !QFileInfo::exists(stage.filePath(name))) return copied;
    auto removed = flushRemovals();
    if (!removed) return removed;
    return runSevenZipEdit(path_, "a", {name}, stage.path());
}

Status EditableArchive::addFile(const std::string& target, const std::string& source, const AddOptions& options) {
    return zip_ ? zip_->addFile(target, source, options) : addPath(source, target, options);
}

Status EditableArchive::addDirectoryEntry(const std::string& path) {
    if (zip_) return zip_->addDirectoryEntry(path);
    const auto name = QString::fromStdString(path);
    QTemporaryDir stage;
    if (!safe(name) || !stage.isValid() || !QDir(stage.path()).mkpath(name)) return Status::failure(1, "Cannot create the archive folder.");
    return runSevenZipEdit(path_, "a", {name}, stage.path());
}

Status EditableArchive::removeEntry(const std::string& path) {
    if (zip_) return zip_->removeEntry(path);
    auto name = QString::fromStdString(path);
    if (!safe(name)) return Status::failure(1, "Unsafe archive entry.");
    removals_.push_back(std::move(name));
    return Status::ok();
}

Status EditableArchive::renameEntry(const std::string& from, const std::string& to) {
    if (zip_) return zip_->renameEntry(from, to);
    auto old = QString::fromStdString(from);
    auto name = QString::fromStdString(to);
    if (!safe(old) || !safe(name)) return Status::failure(1, "Unsafe archive entry.");
    if (old != name) renames_.append({std::move(old), std::move(name)});
    return Status::ok();
}

Status EditableArchive::setComment(const std::string& comment) { return zip_ ? zip_->setComment(comment) : unsupported(); }
Status EditableArchive::changePassword(const std::string& oldPassword, const std::string& newPassword) {
    return zip_ ? zip_->changePassword(oldPassword, newPassword) : unsupported();
}
Result<bool> EditableArchive::testEntry(const std::string& path, const std::string& password) {
    return zip_ ? zip_->testEntry(path, password) : Result<bool>(unsupported().error);
}

Status EditableArchive::save() {
    const auto saved = commit();
    // Both libraries replace the file, which drops its download mark.
    return saved ? writeQuarantine(fs::u8path(path_.toStdString()), quarantine_) : saved;
}

Status EditableArchive::commit() {
    if (zip_) return zip_->save();
    auto status = flushRemovals();
    if (!status || renames_.isEmpty()) return status;
    std::sort(renames_.begin(), renames_.end(), [](const auto& first, const auto& second) {
        return first.first.size() < second.first.size();
    });
    QList<QPair<QString, QString>> roots;
    QStringList arguments;
    for (const auto& [source, target] : renames_) {
        if (std::ranges::any_of(roots, [&](const auto& root) {
            return source.startsWith(root.first + '/') && target == root.second + source.mid(root.first.size());
        })) continue;
        roots << qMakePair(source, target);
        arguments << source << target;
    }
    return runSevenZipEdit(path_, "rn", arguments);
}

} // namespace bs
