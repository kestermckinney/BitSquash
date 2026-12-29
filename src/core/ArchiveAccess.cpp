#include "ArchiveAccess.h"

#include "engine/ExtractionPath.h"
#include "engine/SourceFilter.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <algorithm>
#include <set>
#include <unordered_set>

namespace bs {
namespace {

namespace fs = std::filesystem;
using Sink = std::function<bool(const QByteArray&)>;

QString display(const fs::path& path) { return QString::fromStdString(path.string()); }

Status fail(const QString& message, int code = 1) {
    return Status::failure(code, message.toStdString());
}

bool safeEntry(QStringView path) {
    if (path.isEmpty() || path.startsWith('/') || path.contains('\\') || path.contains(':') ||
        path.contains(QChar::Null) || path.contains('\n') || path.contains('\r')) return false;
    for (const auto& component : path.split('/')) {
        if (component.isEmpty() || component == "." || component == "..") return false;
    }
    return true;
}

Status run(const QString& executable, const QStringList& arguments, const std::string& password,
           const Sink& output = {}, const std::function<bool()>& cancel = {}, const QString& cwd = {},
           bool sevenZip = false) {
    if (password.find_first_of(std::string("\0\r\n", 3)) != std::string::npos) {
        return fail("This helper requires a single-line password.");
    }
    QProcess process;
    if (!cwd.isEmpty()) process.setWorkingDirectory(cwd);
    if (!output) process.setStandardOutputFile(QProcess::nullDevice());
    process.start(executable, arguments);
    if (!process.waitForStarted(5000)) return fail(process.errorString());
    if (!password.empty()) {
        auto secret = QByteArray::fromStdString(password) + '\n';
        process.write(secret);
        secret.fill('\0');
    }
    process.closeWriteChannel();
    QByteArray errors;
    auto drain = [&] {
        auto data = process.readAllStandardOutput();
        auto diagnostic = process.readAllStandardError();
        if (errors.size() < 8192) errors += diagnostic.left(8192 - errors.size());
        return !output || data.isEmpty() || output(data);
    };
    while (process.state() != QProcess::NotRunning) {
        if ((cancel && cancel()) || !drain()) {
            process.kill();
            process.waitForFinished(3000);
            return fail("Archive operation cancelled or exceeded its output limit.");
        }
        process.waitForReadyRead(80);
    }
    if (!drain()) return fail("The helper output exceeded its limit.");
    if (process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0) return Status::ok();
    auto message = QString::fromUtf8(errors).trimmed();
    if (sevenZip && (message.contains("Wrong password", Qt::CaseInsensitive) ||
        message.contains("Cannot open encrypted archive", Qt::CaseInsensitive) ||
        (password.empty() && process.exitCode() == 255 && message.contains("Break signaled")))) {
        return fail(password.empty() ? "Enter the archive password." : "The archive password was rejected.",
                    archivePasswordRequired);
    }
    if (!password.empty()) message.replace(QString::fromStdString(password), "[password]");
    return fail(message.isEmpty() ? QStringLiteral("The archive helper exited with status %1.").arg(process.exitCode())
                                  : message);
}

QStringList sevenArguments(const QString& command, const QString& archive, QStringList entries = {},
                           QStringList extra = {}) {
    QStringList arguments{command, "-sccUTF-8", "-bse2", "-bsp0", "-spd"};
    arguments << extra << "--" << archive << entries;
    return arguments;
}

QStringList substitute(const QStringList& arguments, const QString& archive, const QString& entry = {}) {
    QStringList result;
    for (const auto& argument : arguments) {
        result << (argument == "{archive}" ? archive : argument == "{entry}" ? entry : argument);
    }
    return result;
}

Result<QByteArray> capture(const QString& tool, const QStringList& arguments, const std::string& password = {},
                           bool sevenZip = false) {
    QByteArray bytes;
    const auto status = run(tool, arguments, password, [&](const QByteArray& chunk) {
        if (chunk.size() > 32 * 1024 * 1024 - bytes.size()) return false;
        bytes += chunk;
        return true;
    }, {}, {}, sevenZip);
    if (!status) return status.error;
    return bytes;
}

struct Listing {
    std::vector<ArchiveEntry> entries;
    bool editable = false;
};

Result<Listing> listing(const QByteArray& bytes, bool sevenZip) {
    Listing result;
    std::unordered_set<std::string> names;
    auto add = [&](ArchiveEntry entry) {
        if (!safeEntry(QString::fromStdString(entry.path)) || !names.insert(entry.path).second) return false;
        result.entries.push_back(std::move(entry));
        return true;
    };
    if (!sevenZip) {
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(bytes, &error);
        const auto raw = document.object().value("entries");
        if (error.error != QJsonParseError::NoError || !raw.isArray()) return Error{1, "Invalid helper listing JSON"};
        for (const auto& row : raw.toArray()) {
            const auto item = row.toObject();
            const auto size = item.value("size").toInteger(-1);
            if (size < 0) return Error{1, "A helper entry has an invalid size"};
            ArchiveEntry entry;
            entry.path = item.value("path").toString().toStdString();
            entry.isDirectory = item.value("directory").toBool();
            entry.size = static_cast<std::uint64_t>(size);
            entry.modified = item.value("modified").toInteger();
            if (!add(std::move(entry))) return Error{1, "Unsafe or duplicate entry in helper listing"};
        }
        return result;
    }

    const auto text = QString::fromUtf8(bytes);
    const QStringView view(text);
    const auto separator = view.indexOf(u"\n----------\n");
    if (separator < 0 || !view.left(separator).contains(u"\nType = 7z\n")) return Error{1, "Invalid 7-Zip listing"};
    const auto header = view.left(separator);
    result.editable = header.contains(u"\nSolid = -\n") && !header.contains(u"7zAES");
    const auto records = view.mid(separator + 12).split(u"\n\n", Qt::SkipEmptyParts);
    result.entries.reserve(static_cast<std::size_t>(records.size()));
    names.reserve(static_cast<std::size_t>(records.size()));
    QHash<QStringView, std::int64_t> dates;
    for (const auto& record : records) {
        if (record.trimmed().isEmpty()) continue;
        QHash<QStringView, QStringView> fields;
        for (const auto& line : record.split(u'\n', Qt::SkipEmptyParts)) {
            const auto equals = line.indexOf(u" = ");
            if (equals < 1 || fields.contains(line.left(equals))) return Error{1, "Ambiguous 7-Zip listing"};
            fields.insert(line.left(equals), line.mid(equals + 3));
        }
        const auto attributes = fields.value(u"Attributes");
        if (attributes.contains(u" l") || fields.contains(u"Symbolic Link") || fields.contains(u"Hard Link")) continue;
        const auto path = fields.value(u"Path");
        bool sizeValid = false;
        ArchiveEntry entry;
        entry.size = fields.value(u"Size").toULongLong(&sizeValid);
        if (!sizeValid || !safeEntry(path)) return Error{1, "Unsafe or ambiguous entry in 7-Zip listing"};
        entry.path = path.toString().toStdString();
        if (!names.insert(entry.path).second) return Error{1, "Unsafe or ambiguous entry in 7-Zip listing"};
        entry.isDirectory = attributes.startsWith(u'D') || fields.value(u"Folder") == u"+";
        entry.compressedSize = fields.value(u"Packed Size").toULongLong();
        entry.isEncrypted = fields.value(u"Encrypted") == u"+";
        const auto stamp = fields.value(u"Modified").left(19);
        const auto cached = dates.constFind(stamp);
        if (cached != dates.cend()) {
            entry.modified = cached.value();
        } else if (!stamp.isEmpty()) {
            const auto date = QDateTime::fromString(stamp, Qt::ISODate);
            if (date.isValid()) entry.modified = date.toSecsSinceEpoch();
            if (dates.size() < 4096) dates.insert(stamp, entry.modified);
        }
        result.entries.push_back(std::move(entry));
    }
    return result;
}

Status streamEntry(const ArchiveHelper& helper, bool sevenZip, const QString& archive, const QString& entry,
                   const std::string& password, std::uint64_t expected, const Sink& sink,
                   const std::function<bool()>& cancel = {}) {
    auto received = std::uint64_t{0};
    const auto args = sevenZip ? sevenArguments("x", archive, {entry}, {"-so", "-bso0"})
                               : substitute(helper.readArguments, archive, entry);
    const auto status = run(helper.executable, args, password, [&](const QByteArray& chunk) {
        const auto size = static_cast<std::uint64_t>(chunk.size());
        if (size > expected - received || !sink(chunk)) return false;
        received += size;
        return true;
    }, cancel, {}, sevenZip);
    if (!status) return status;
    return received == expected ? Status::ok() : fail("The helper returned an unexpected entry size.");
}

bool suffixMatches(const QString& path, const QString& suffix) {
    return path.endsWith('.' + suffix, Qt::CaseInsensitive);
}

void copyInputs(const fs::path& source, const fs::path& root, const fs::path& relative,
                const fs::path& stagePath, const fs::path& outputPath, const AddOptions& options) {
    const auto type = fs::symlink_status(source);
    const auto canonical = fs::weakly_canonical(source);
    if (canonical == stagePath || canonical == outputPath || !includeSource(options, source, relative.generic_string())) return;
    if (fs::is_directory(type)) {
        fs::create_directory(root / relative);
        for (const auto& child : fs::directory_iterator(source)) {
            if (!options.includeHidden && child.path().filename().string().starts_with('.')) continue;
            copyInputs(child.path(), root, relative / child.path().filename(), stagePath, outputPath, options);
        }
    } else if (fs::is_regular_file(type)) {
        fs::copy_file(source, root / relative);
        fs::last_write_time(root / relative, fs::last_write_time(source));
    }
}

} // namespace

Result<ArchiveHelper> parseArchiveHelper(const QJsonObject& definition) {
    ArchiveHelper helper;
    helper.name = definition.value("name").toString().trimmed();
    helper.extension = definition.value("extension").toString().trimmed().toLower();
    helper.executable = definition.value("executable").toString();
    static const QRegularExpression suffix(R"(^[a-z0-9][a-z0-9_-]{0,19}$)");
    if (helper.name.isEmpty() || !suffix.match(helper.extension).hasMatch() ||
        !QDir::isAbsolutePath(helper.executable) || !QFileInfo(helper.executable).isExecutable()) {
        return Error{1, "Provide a name, a file extension, and an absolute path to an executable."};
    }
    std::set<QString> reserved{"zip", "7z", "rar", "tar", "gz", "tgz", "tbz", "tbz2", "bz2",
        "xz", "txz", "z", "zst", "br", "xar", "iso", "dmg", "cab", "lha", "lzh", "deb",
        "cbz", "cbr", "jar", "war", "ear", "epub", "cpio", "001"};
    if (reserved.contains(helper.extension)) return Error{1, "That extension already has a built-in handler."};
    auto parse = [&](const char* key, QStringList& target, bool entry = false) {
        for (const auto& item : definition.value(key).toArray()) {
            if (!item.isString() || item.toString().contains(QChar::Null)) return false;
            target << item.toString();
        }
        return target.contains("{archive}") && (!entry || target.contains("{entry}"));
    };
    if (!parse("listArguments", helper.listArguments) || !parse("readArguments", helper.readArguments, true) ||
        !parse("testArguments", helper.testArguments)) {
        return Error{1, "Each argument list requires {archive}. The read command also requires {entry}."};
    }
    return helper;
}

QList<ArchiveHelper> archiveHelpers() {
    QList<ArchiveHelper> helpers;
    for (const auto& source : QSettings().value("archiveHelperDefinitions").toList()) {
        auto definition = parseArchiveHelper(QJsonDocument::fromJson(source.toByteArray()).object());
        if (definition) helpers << definition.value();
    }
    return helpers;
}

QString sevenZipExecutable() {
    const QDir directory(QCoreApplication::applicationDirPath());
    for (const auto& candidate : {directory.filePath("7zz"), directory.filePath("../Helpers/7zz")}) {
        if (QFileInfo(candidate).isExecutable()) return QDir::cleanPath(candidate);
    }
    return QStandardPaths::findExecutable("7zz");
}

Result<ArchiveAccess> ArchiveAccess::open(const std::string& source, const std::string& password) {
    ArchiveAccess result;
    result.original_ = QFileInfo(QString::fromStdString(source)).absoluteFilePath();
    result.path_ = result.original_;
    const auto sevenZip = sevenZipExecutable();
    const auto sourceVolume = result.path_.endsWith(".7z.001", Qt::CaseInsensitive) ||
        QRegularExpression(R"(\.7z\.[0-9]{3}$)", QRegularExpression::CaseInsensitiveOption).match(result.path_).hasMatch();
    if (!sevenZip.isEmpty() && (suffixMatches(result.path_, "7z") || sourceVolume)) {
        auto joined = joinArchiveVolumes(result.path_.toStdString());
        if (!joined) return joined.error();
        result.path_ = display(joined.value().file);
        result.volumeStorage_ = std::move(joined.value().storage);
        result.sevenZip_ = true;
        result.helper_ = ArchiveHelper{"7-Zip", "7z", sevenZip, {}, {}, {}};
    } else {
        for (const auto& helper : archiveHelpers()) {
            if (!suffixMatches(result.path_, helper.extension)) continue;
            result.helper_ = helper;
            break;
        }
    }
    if (result.sevenZip_) {
        QFile probe(result.path_);
        if (!probe.open(QIODevice::ReadOnly)) return Error{1, probe.errorString().toStdString()};
        static const auto signature = QByteArray::fromHex("377abcaf271c");
        if (probe.peek(signature.size()) != signature) {
            result.sevenZip_ = false;
            result.helper_.reset();
        }
    }
    if (!result.helper_) {
        auto native = ArchiveReader::open(source);
        if (!native) return native.error();
        result.native_.emplace(std::move(native.value()));
        return result;
    }
    if (!QFileInfo(result.path_).isFile()) return Error{1, "The archive does not exist"};
    result.password_ = password;
    const auto args = result.sevenZip_ ? sevenArguments("l", result.path_, {}, {"-slt"})
                                       : substitute(result.helper_->listArguments, result.path_);
    auto raw = capture(result.helper_->executable, args, password, result.sevenZip_);
    if (!raw) return raw.error();
    auto parsed = listing(raw.value(), result.sevenZip_);
    if (!parsed) return parsed.error();
    result.editableSevenZip_ = parsed.value().editable && !result.volumeStorage_;
    result.entries_ = std::move(parsed.value().entries);
    return result;
}

QString ArchiveAccess::formatName() const {
    return helper_ ? helper_->name : isZip() ? QStringLiteral("ZIP archive") : QStringLiteral("Archive");
}

Result<std::vector<ArchiveEntry>> ArchiveAccess::entries() const {
    return helper_ ? Result<std::vector<ArchiveEntry>>(entries_) : native_->entries();
}

Result<ArchiveStats> ArchiveAccess::stats() const {
    if (!helper_) return native_->stats();
    ArchiveStats stats;
    stats.entryCount = entries_.size();
    for (const auto& entry : entries_) {
        if (entry.isDirectory) ++stats.folderCount;
        else ++stats.fileCount;
        stats.totalSize += entry.size;
        stats.totalPacked += entry.compressedSize;
    }
    return stats;
}

Result<std::string> ArchiveAccess::comment() const {
    return native_ ? native_->comment() : Result<std::string>(std::string{});
}

Result<std::vector<std::uint8_t>> ArchiveAccess::readEntry(const std::string& entry, std::uint64_t limit) const {
    if (native_) {
        auto result = native_->readEntry(entry, limit);
        if (result || !helper_) return result;
    }
    const auto item = std::ranges::find(entries_, entry, &ArchiveEntry::path);
    if (item == entries_.end() || item->isDirectory || item->size > limit) return Error{1, "Cannot preview this entry"};
    if (sevenZip_ && !item->isEncrypted && password_.empty()) {
        auto native = ArchiveReader::open(path_.toStdString());
        if (native) {
            auto result = native.value().readEntry(entry, limit);
            if (result) return result;
        }
    }
    std::vector<std::uint8_t> bytes;
    auto status = streamEntry(*helper_, sevenZip_, path_, QString::fromStdString(entry), password_, item->size,
        [&](const QByteArray& chunk) { bytes.insert(bytes.end(), chunk.begin(), chunk.end()); return true; });
    if (!status) return status.error;
    return bytes;
}

Status ArchiveAccess::test(const std::string& password, ProgressCallback progress,
                           std::function<bool()> shouldCancel) const {
    if (!helper_) return native_->test(password, std::move(progress), std::move(shouldCancel));
    const auto args = sevenZip_ ? sevenArguments("t", path_, {}, {"-bso0"})
                                : substitute(helper_->testArguments, path_);
    const auto status = run(helper_->executable, args, password.empty() ? password_ : password, {}, shouldCancel, {}, sevenZip_);
    if (status && progress) progress(1, 1);
    return status;
}

Status ArchiveAccess::extract(const std::string& destination, const ExtractOptions& options) const try {
    if (!options.replaceFolders.empty()) {
        const auto root = fs::canonical(destination);
        QTemporaryDir stage(display(root / ".bitsquash-extract-XXXXXX"));
        if (!stage.isValid()) return fail(stage.errorString());
        const auto stageRoot = fs::path(stage.path().toStdString());
        const auto stageName = stageRoot.filename().generic_string();

        struct Replacement {
            fs::path original;
            fs::path incoming;
            fs::path backup;
            fs::file_time_type modified;
        };
        std::vector<Replacement> replacements;
        ArchiveEntry folder;
        folder.isDirectory = true;
        for (const auto& name : options.replaceFolders) {
            const fs::path relative(name);
            if (!relative.is_relative() || name.empty() || name.find_first_of("\\:") != std::string::npos ||
                std::ranges::any_of(relative, [](const auto& part) { return part == "." || part == ".."; })) {
                return fail("Unsafe folder replacement path.");
            }
            auto checked = extractionPath(root, relative, folder, options);
            if (!checked) return Status::failure(checked.error().code, checked.error().message);
            const auto& target = *checked.value();
            if (!fs::is_directory(target)) return fail("The destination folder changed before extraction.");
            const auto archiveRelative = fs::weakly_canonical(original_.toStdString()).lexically_relative(target);
            if (!archiveRelative.empty() && *archiveRelative.begin() != "..") {
                return fail("Cannot replace the folder containing the open archive.");
            }
            replacements.push_back({target, stageRoot / "incoming" / relative,
                                    stageRoot / ("backup-" + std::to_string(replacements.size())),
                                    fs::last_write_time(target)});
        }

        auto staged = options;
        staged.replaceFolders.clear();
        staged.renameEntry = [rename = options.renameEntry, folders = options.replaceFolders, stageName](const std::string& path) {
            const auto name = rename ? rename(path) : path;
            for (const auto& folder : folders) {
                if (name == folder || name.starts_with(folder + '/')) return stageName + "/incoming/" + name;
            }
            return name;
        };
        const auto status = extract(destination, staged);
        if (!status) return status;

        std::vector<const Replacement*> moved;
        for (const auto& replacement : replacements) {
            if (!fs::is_directory(replacement.incoming)) continue;
            std::error_code error;
            if (fs::symlink_status(replacement.original, error).type() != fs::file_type::directory ||
                fs::last_write_time(replacement.original, error) != replacement.modified || error) {
                error = std::make_error_code(std::errc::device_or_resource_busy);
            } else {
                fs::rename(replacement.original, replacement.backup, error);
                if (!error) {
                    moved.push_back(&replacement);
                    fs::rename(replacement.incoming, replacement.original, error);
                }
            }
            if (!error) continue;
            for (auto it = moved.rbegin(); it != moved.rend(); ++it) {
                const auto& item = **it;
                std::error_code rollback;
                if (fs::exists(item.original, rollback)) fs::rename(item.original, item.incoming, rollback);
                if (!rollback) fs::rename(item.backup, item.original, rollback);
                if (rollback) {
                    stage.setAutoRemove(false);
                }
            }
            if (!stage.autoRemove()) return fail("Could not restore every original folder. Backups are in " + stage.path());
            return fail("Could not replace folder " + display(replacement.original) + ": " +
                        QString::fromStdString(error.message()));
        }
        return Status::ok();
    }
    if (!helper_) return native_->extract(destination, options);
    fs::create_directories(destination);
    const auto root = fs::canonical(destination);
    const auto original = fs::canonical(original_.toStdString());
    auto choose = [&](const ArchiveEntry& item) {
        return (options.onlyPaths.empty() || std::ranges::any_of(options.onlyPaths, [&](const auto& selected) {
            return item.path == selected || item.path.starts_with(selected + '/');
        })) && (!options.includeEntry || options.includeEntry(item));
    };
    std::uint64_t total = 0;
    for (const auto& item : entries_) if (choose(item)) total += item.size;
    std::uint64_t done = 0;
    for (const auto& item : entries_) {
        if (options.shouldCancel && options.shouldCancel()) return fail("Extraction cancelled.");
        if (!choose(item) || (item.isDirectory && (!options.keepDirectoryStructure || options.skipEmptyDirectories))) continue;
        const auto name = options.renameEntry ? options.renameEntry(item.path) : item.path;
        if (!safeEntry(QString::fromStdString(name))) return fail("Invalid extraction path.");
        const fs::path relative = options.keepDirectoryStructure ? fs::path(name) : fs::path(name).filename();
        const auto target = extractionPath(root, relative, item, options);
        if (!target) return Status::failure(target.error().code, target.error().message);
        if (!target.value()) {
            done += item.size;
            continue;
        }
        const auto& output = *target.value();
        std::error_code error;
        if (output == original || fs::equivalent(output, original, error)) return fail("Cannot overwrite the open archive.");
        if (item.isDirectory) {
            fs::create_directories(output);
            continue;
        }
        fs::create_directories(output.parent_path());
        QSaveFile file(display(output));
        if (!file.open(QIODevice::WriteOnly)) return fail(file.errorString());
        const auto status = streamEntry(*helper_, sevenZip_, path_, QString::fromStdString(item.path),
            options.password.empty() ? password_ : options.password, item.size, [&](const QByteArray& chunk) {
                if (file.write(chunk) != chunk.size()) return false;
                done += static_cast<std::uint64_t>(chunk.size());
                if (options.progress) options.progress(done, total);
                return true;
            }, options.shouldCancel);
        if (!status) return status;
        if (!file.commit()) return fail(file.errorString());
        if (item.modified > 0) {
            const auto time = std::chrono::sys_seconds(std::chrono::seconds(item.modified));
            fs::last_write_time(output, fs::file_time_type::clock::from_sys(time), error);
        }
    }
    if (options.progress) options.progress(total, total);
    return Status::ok();
} catch (const fs::filesystem_error& error) {
    return Status::failure(1, error.what());
}

Status createArchive(const fs::path& destination, const std::vector<fs::path>& inputs,
                     ArchiveFormat format, const AddOptions& options, ProgressCallback progress,
                     const ArchiveLayout& layout) try {
    const auto extra = QString::fromStdString(options.extraParameters).simplified().split(' ', Qt::SkipEmptyParts);
    if (!extra.isEmpty()) {
        if (format != ArchiveFormat::SevenZip || sevenZipExecutable().isEmpty()) {
            return fail("Extra compression parameters require the 7-Zip helper.");
        }
        static const QRegularExpression allowed(
            QStringLiteral(R"(\A-(?:m0=(?:LZMA2|LZMA|PPMd|BZip2|Copy)|mmt=(?:on|off|[1-9][0-9]?)|md=[1-9][0-9]*[kKmM])\z)"),
            QRegularExpression::CaseInsensitiveOption);
        for (const auto& argument : extra) {
            if (!allowed.match(argument).hasMatch()) return fail("Unsupported 7-Zip compression parameter: " + argument);
        }
    }
    if (layout.needsPreparation()) {
        auto prepared = prepareArchiveSources(destination, inputs, options, layout, format == ArchiveFormat::Zip);
        if (!prepared) return Status::failure(prepared.error().code, prepared.error().message);
        auto settings = options;
        settings.includeEntry = {};
        settings.includeHidden = true;
        settings.removeMacFiles = false;
        const auto result = createArchive(destination, prepared.value().inputs, format, settings, std::move(progress));
        if (!result || !prepared.value().newestFile) return result;
        std::error_code error;
        const auto modified = *prepared.value().newestFile;
        if (!settings.splitBytes) {
            fs::last_write_time(destination, modified, error);
        } else {
            for (int part = 1; part <= 999; ++part) {
                const auto suffix = QStringLiteral(".%1").arg(part, 3, 10, QLatin1Char('0')).toStdString();
                const auto volume = fs::path(destination.string() + suffix);
                if (!fs::exists(volume, error) || error) break;
                fs::last_write_time(volume, modified, error);
                if (error) break;
            }
        }
        if (error) {
            return Status::failure(1, "Archive created, but its modification date could not be set: " + error.message());
        }
        return result;
    }
    const auto sevenZip = format == ArchiveFormat::SevenZip ? sevenZipExecutable() : QString();
    if (sevenZip.isEmpty()) return createArchiveFile(destination, inputs, format, options, std::move(progress));
    if (inputs.empty()) return fail("Choose at least one input.");
    const auto target = fs::weakly_canonical(fs::absolute(destination).parent_path()) / destination.filename();
    const auto canonicalTarget = fs::weakly_canonical(target);
    auto temporary = TemporaryFolder::create(target.parent_path());
    if (!temporary) return Status::failure(temporary.error().code, temporary.error().message);
    const auto stage = temporary.value()->path;
    const auto sources = stage / "inputs";
    fs::create_directory(sources);
    std::set<fs::path> names;
    QStringList namesToAdd;
    for (const auto& input : inputs) {
        if (options.shouldCancel && options.shouldCancel()) return fail("Archive creation cancelled.");
        if (input.filename().empty() || fs::canonical(input) == canonicalTarget || !names.insert(input.filename()).second) {
            return fail("Choose distinct inputs and a different output path.");
        }
        copyInputs(input, sources, input.filename(), stage, canonicalTarget, options);
        if (fs::exists(sources / input.filename())) namesToAdd << display(input.filename());
    }
    if (namesToAdd.isEmpty()) return fail("No files or folders match the archive options.");
    const auto archive = stage / "archive.7z";
    QStringList flags{"-t7z", "-ms=off", "-bso0"};
    if (options.compressionLevel >= 0) flags << QStringLiteral("-mx=%1").arg(options.compressionLevel);
    flags << extra;
    if (!options.password.empty()) flags << "-p" << "-mhe=on";
    const auto status = run(sevenZip, sevenArguments("a", display(archive), namesToAdd, flags),
                            options.password, {}, options.shouldCancel, display(sources));
    if (!status) return status;
    if (options.splitBytes) return splitArchiveVolumes(archive, target, options.splitBytes);
    if (options.requireNew) fs::create_hard_link(archive, target);
    else fs::rename(archive, target);
    if (progress) progress(1, 1);
    return Status::ok();
} catch (const fs::filesystem_error& error) {
    return Status::failure(1, error.what());
}

Status runSevenZipEdit(const QString& archive, const QString& command, const QStringList& entries,
                       const QString& workingDirectory) {
    const auto tool = sevenZipExecutable();
    if (tool.isEmpty()) return fail("The 7-Zip helper is unavailable.");
    auto flags = QStringList{"-bso0"};
    if (command == "a") flags << "-ms=off";
    return run(tool, sevenArguments(command, archive, entries, flags), {}, {}, {}, workingDirectory);
}

} // namespace bs
