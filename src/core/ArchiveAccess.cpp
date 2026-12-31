#include "ArchiveAccess.h"

#include "PresetRules.h"
#include "engine/ExtractionPath.h"
#include "engine/ExtractionWriter.h"
#include "engine/NativeFile.h"
#include "engine/SourceFilter.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>

#include <algorithm>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#endif
#include <optional>
#include <set>
#include <unordered_set>

namespace bs {
namespace {

namespace fs = std::filesystem;
using Sink = std::function<bool(const QByteArray&)>;

QString display(const fs::path& path) { return QString::fromStdString(native::pathUtf8(path)); }

Status fail(const QString& message, int code = 1) {
    return Status::failure(code, message.toStdString());
}

bool safeEntry(QStringView path) {
    if (path.isEmpty() || path.startsWith('/') || path.contains('\\') || path.contains(':') ||
        path.contains(QChar::Null) || path.contains('\n') || path.contains('\r')) return false;
    for (const auto& component : path.split('/')) {
        if (component.isEmpty() || component == QLatin1String(".") || component == QLatin1String("..")) return false;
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
    if (preference("prefs-advanced", "run-at-low-priority", false).toBool()) {
#ifdef Q_OS_WIN
        process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
            args->flags |= BELOW_NORMAL_PRIORITY_CLASS;
        });
#else
        process.setChildProcessModifier([] { setpriority(PRIO_PROCESS, 0, 10); });
#endif
    }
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

QStringList sevenArguments(const QString& command, const QString& archive, QStringList extra = {}) {
    QStringList arguments{command, "-sccUTF-8", "-scsUTF-8", "-bse2", "-bsp0", "-spd"};
    arguments << extra << "--" << archive;
    return arguments;
}

// Entry names go through a list file. QProcess decomposes accented characters in
// arguments on macOS, and 7-Zip then finds no entry with the composed name.
class EntryList {
public:
    explicit EntryList(const QStringList& entries) {
        if (!directory_.isValid()) return;
        QFile file(directory_.filePath("entries.txt"));
        if (!file.open(QIODevice::WriteOnly)) return;
        QByteArray content;
        for (const auto& entry : entries) content += '"' + entry.toUtf8() + "\"\n";
        valid_ = file.write(content) == content.size() && file.flush();
    }

    bool valid() const { return valid_; }
    // The list must come before "--", which turns off the @ prefix.
    QStringList arguments(const QString& command, const QString& archive, const QStringList& extra) const {
        QStringList result{command, "-sccUTF-8", "-scsUTF-8", "-bse2", "-bsp0", "-spd"};
        result << extra << archive << '@' + directory_.filePath("entries.txt");
        return result;
    }

private:
    QTemporaryDir directory_;
    bool valid_ = false;
};

Result<QByteArray> capture(const QString& tool, const QStringList& arguments, const std::string& password = {},
                           bool sevenZip = false) {
    // 7-Zip prints about 400 bytes for each entry, so this allows several hundred thousand entries
    // and still stops a hostile archive from using all memory.
    constexpr qsizetype limit = 256 * 1024 * 1024;
    QByteArray bytes;
    bool tooLarge = false;
    const auto status = run(tool, arguments, password, [&](const QByteArray& chunk) {
        tooLarge = chunk.size() > limit - bytes.size();
        if (!tooLarge) bytes += chunk;
        return !tooLarge;
    }, {}, {}, sevenZip);
    if (tooLarge) return Error{1, "The archive has too many entries to list."};
    if (!status) return status.error;
    return bytes;
}

struct Listing {
    std::vector<ArchiveEntry> entries;
    bool editable = false;
};

Result<Listing> listing(const QByteArray& bytes) {
    Listing result;
    std::unordered_set<std::string> names;
    auto add = [&](ArchiveEntry entry) {
        if (!safeEntry(QString::fromStdString(entry.path)) || !names.insert(entry.path).second) return false;
        result.entries.push_back(std::move(entry));
        return true;
    };
    auto text = QString::fromUtf8(bytes);
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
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
        if (fields.contains(u"Symbolic Link") || fields.contains(u"Hard Link")) continue;
#ifdef Q_OS_WIN
        const auto path = QDir::fromNativeSeparators(fields.value(u"Path").toString());
#else
        const auto path = fields.value(u"Path");
#endif
        bool sizeValid = false;
        ArchiveEntry entry;
        entry.size = fields.value(u"Size").toULongLong(&sizeValid);
        if (!sizeValid || !safeEntry(path)) return Error{1, "Unsafe or ambiguous entry in 7-Zip listing"};
        entry.path = QStringView(path).toString().toStdString();
        if (!names.insert(entry.path).second) return Error{1, "Unsafe or ambiguous entry in 7-Zip listing"};
        entry.isDirectory = attributes.startsWith(u'D') || fields.value(u"Folder") == u"+";
        entry.isReparsePoint = !entry.isDirectory && attributes.left(attributes.indexOf(u' ')).contains(u'L');
        const auto permissions = attributes.mid(attributes.lastIndexOf(u' ') + 1);
        if (permissions.size() == 10) {
            entry.isSymlink = permissions.front() == u'l';
            for (int bit = 0; bit < 9; ++bit) {
                const auto flag = permissions[bit + 1];
                // Uppercase S and T mark a special bit without execute permission.
                if (flag != u'-' && flag != u'S' && flag != u'T') entry.mode |= 0400u >> bit;
            }
        }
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

Status streamEntry(const QString& tool, const QString& archive, const QString& entry,
                   const std::string& password, std::uint64_t expected, const Sink& sink,
                   const std::function<bool()>& cancel = {}) {
    auto received = std::uint64_t{0};
    const EntryList names({entry});
    if (!names.valid()) return fail("Cannot prepare the entry list for 7-Zip.");
    const auto status = run(tool, names.arguments("x", archive, {"-so", "-bso0"}), password, [&](const QByteArray& chunk) {
        const auto size = static_cast<std::uint64_t>(chunk.size());
        if (size > expected - received || !sink(chunk)) return false;
        received += size;
        return true;
    }, cancel, {}, true);
    if (!status) return status;
    return received == expected ? Status::ok() : fail("The helper returned an unexpected entry size.");
}

// 7-Zip on Windows stores the reparse data of a link as the contents of the entry.
// Other files can have the same attribute, for example files from OneDrive.
std::optional<std::string> windowsLinkTarget(const QByteArray& data) {
    constexpr qsizetype header = 20;
    if (data.size() < header) return std::nullopt;
    const auto number = [&data](qsizetype offset) { return qFromLittleEndian<quint16>(data.constData() + offset); };
    constexpr quint32 symbolicLink = 0xA000000C;
    if (qFromLittleEndian<quint32>(data.constData()) != symbolicLink || number(4) + 8 != data.size()) return std::nullopt;
    const bool printName = number(14) > 0;
    const qsizetype offset = header + number(printName ? 12 : 8);
    const qsizetype length = number(printName ? 14 : 10);
    if (length == 0 || length % 2 || offset + length > data.size()) return std::nullopt;
    QString target;
    for (qsizetype index = 0; index < length; index += 2) target += QChar(number(offset + index));
    target.replace('\\', '/');
    const bool relative = qFromLittleEndian<quint32>(data.constData() + 16) & 1;
    // An absolute target always points outside the extracted folder and is skipped later.
    return (relative ? target : '/' + target).toStdString();
}

bool suffixMatches(const QString& path, const QString& suffix) {
    return path.endsWith('.' + suffix, Qt::CaseInsensitive);
}

void copyInputs(const fs::path& source, const fs::path& root, const fs::path& relative,
                const fs::path& stagePath, const fs::path& outputPath, const AddOptions& options,
                const fs::path& linkRoot) {
    if (options.shouldCancel && options.shouldCancel()) return; // The caller stops before running 7-Zip.
    const auto link = sourceLink(source, linkRoot);
    if (link == SourceLink::Skip) return;
    const auto type = link == SourceLink::Follow ? fs::status(source) : fs::symlink_status(source);
    const auto canonical = fs::weakly_canonical(source);
    if (canonical == stagePath || canonical == outputPath || !includeSource(options, source, native::pathUtf8(relative))) return;
    if (link == SourceLink::Keep) {
        native::copyLinkForSevenZip(source, root / relative);
    } else if (fs::is_directory(type)) {
        fs::create_directory(root / relative);
        for (const auto& child : fs::directory_iterator(source)) {
            if (!options.includeHidden && native::pathUtf8(child.path().filename()).starts_with('.')) continue;
            copyInputs(child.path(), root, relative / child.path().filename(), stagePath, outputPath, options, linkRoot);
        }
    } else if (fs::is_regular_file(type)) {
        fs::copy_file(source, root / relative);
        fs::last_write_time(root / relative, fs::last_write_time(source));
    }
}

} // namespace

QString sevenZipExecutable() {
    const QDir directory(QCoreApplication::applicationDirPath());
#ifdef Q_OS_WIN
    for (const auto& name : {QStringLiteral("7z.exe"), QStringLiteral("7zz.exe")}) {
        const auto candidate = directory.filePath(name);
        if (QFileInfo(candidate).isExecutable()) return QDir::cleanPath(candidate);
    }
    return QStandardPaths::findExecutable(QStringLiteral("7z.exe"));
#else
    for (const auto& candidate : {directory.filePath("7zz"), directory.filePath("../Helpers/7zz"),
                                  directory.filePath("../libexec/bitsquash/7zz")}) {
        if (QFileInfo(candidate).isExecutable()) return QDir::cleanPath(candidate);
    }
    for (const auto& name : {QStringLiteral("7zz"), QStringLiteral("7z")}) {
        const auto found = QStandardPaths::findExecutable(name);
        if (!found.isEmpty()) return found;
    }
    return {};
#endif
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
    }
    if (result.sevenZip_) {
        QFile probe(result.path_);
        if (!probe.open(QIODevice::ReadOnly)) return Error{1, probe.errorString().toStdString()};
        static const auto signature = QByteArray::fromHex("377abcaf271c");
        if (probe.peek(signature.size()) != signature) {
            result.sevenZip_ = false;
        }
    }
    if (!result.sevenZip_) {
        auto native = ArchiveReader::open(source);
        if (!native) return native.error();
        result.native_.emplace(std::move(native.value()));
        return result;
    }
    if (!QFileInfo(result.path_).isFile()) return Error{1, "The archive does not exist"};
    result.password_ = password;
    result.sevenZipTool_ = sevenZip;
    const auto args = sevenArguments("l", result.path_, {"-slt"});
    auto raw = capture(sevenZip, args, password, true);
    if (!raw) return raw.error();
    auto parsed = listing(raw.value());
    if (!parsed) return parsed.error();
    result.editableSevenZip_ = parsed.value().editable && !result.volumeStorage_;
    result.entries_ = std::move(parsed.value().entries);
    return result;
}

QString ArchiveAccess::formatName() const {
    return sevenZip_ ? QStringLiteral("7-Zip") : isZip() ? QStringLiteral("ZIP archive") : QStringLiteral("Archive");
}

Result<std::vector<ArchiveEntry>> ArchiveAccess::entries() const {
    return sevenZip_ ? Result<std::vector<ArchiveEntry>>(entries_) : native_->entries();
}

Result<ArchiveStats> ArchiveAccess::stats() const {
    if (!sevenZip_) return native_->stats();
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
    if (native_) return native_->readEntry(entry, limit);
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
    auto status = streamEntry(sevenZipTool_, path_, QString::fromStdString(entry), password_, item->size,
        [&](const QByteArray& chunk) { bytes.insert(bytes.end(), chunk.begin(), chunk.end()); return true; });
    if (!status) return status.error;
    return bytes;
}

Status ArchiveAccess::test(const std::string& password, ProgressCallback progress,
                           std::function<bool()> shouldCancel) const {
    if (!sevenZip_) return native_->test(password, std::move(progress), std::move(shouldCancel));
    const auto args = sevenArguments("t", path_, {"-bso0"});
    const auto status = run(sevenZipTool_, args, password.empty() ? password_ : password, {}, shouldCancel, {}, true);
    if (status && progress) progress(1, 1);
    return status;
}

Status ArchiveAccess::extract(const std::string& destination, const ExtractOptions& options) const try {
    if (options.quarantine.empty()) {
        // Read the archive itself. Split volumes are joined into an unmarked temporary file.
        const auto value = readQuarantine(fs::u8path(original_.toStdString()));
        if (!value.empty()) {
            auto marked = options;
            marked.quarantine = inheritedQuarantine(value);
            marked.quarantineApps = !preference("prefs-advanced", "do-not-quarantine-extracted-apps", false).toBool();
            return extract(destination, marked);
        }
    }
    if (!options.renameEntry && isZip() && zipTextEncoding(0) != 0) {
        const auto listing = entries();
        if (!listing) return Status::failure(listing.error().code, listing.error().message);
        auto renamed = options;
        renamed.renameEntry = archivePathMapping(listing.value(), zipTextEncoding(0), ArchiveRename::Keep);
        if (renamed.renameEntry) return extract(destination, renamed);
    }
    if (!options.replaceFolders.empty()) {
        const auto root = fs::canonical(fs::u8path(destination));
        QTemporaryDir stage(display(root / ".bitsquash-extract-XXXXXX"));
        if (!stage.isValid()) return fail(stage.errorString());
        const auto stageRoot = fs::u8path(stage.path().toStdString());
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
            const auto relative = fs::u8path(name);
            if (!relative.is_relative() || name.empty() || name.find_first_of("\\:") != std::string::npos ||
                std::ranges::any_of(relative, [](const auto& part) { return part == "." || part == ".."; })) {
                return fail("Unsafe folder replacement path.");
            }
            auto checked = extractionPath(root, relative, folder, options);
            if (!checked) return Status::failure(checked.error().code, checked.error().message);
            const auto& target = *checked.value();
            if (!fs::is_directory(target)) return fail("The destination folder changed before extraction.");
            const auto archiveRelative = fs::weakly_canonical(fs::u8path(original_.toStdString())).lexically_relative(target);
            if (!archiveRelative.empty() && *archiveRelative.begin() != "..") {
                return fail("Cannot replace the folder containing the open archive.");
            }
            replacements.push_back({target, stageRoot / "incoming" / relative,
                                    stageRoot / ("backup-" + std::to_string(replacements.size())),
                                    fs::last_write_time(target)});
        }

        auto staged = options;
        staged.replaceFolders.clear();
        staged.publishedName = [rename = options.renameEntry](const std::string& path) { return rename ? rename(path) : path; };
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
        return status;
    }
    if (!sevenZip_) return native_->extract(destination, options);
    fs::create_directories(fs::u8path(destination));
    const auto root = fs::canonical(fs::u8path(destination));
    const auto original = fs::canonical(fs::u8path(original_.toStdString()));
    auto choose = [&](const ArchiveEntry& item) {
        return !isZoneIdentifierPath(item.path) &&
            (options.onlyPaths.empty() || std::ranges::any_of(options.onlyPaths, [&](const auto& selected) {
                return item.path == selected || item.path.starts_with(selected + '/');
            })) && (!options.includeEntry || options.includeEntry(item));
    };
    std::uint64_t total = 0;
    for (const auto& item : entries_) if (choose(item)) total += item.size;
    std::uint64_t done = 0;
    LinkWriter links;
    for (const auto& item : entries_) {
        if (options.shouldCancel && options.shouldCancel()) return fail("Extraction cancelled.");
        if (!choose(item) || (item.isDirectory && (!options.keepDirectoryStructure || options.skipEmptyDirectories))) continue;
        const auto name = options.renameEntry ? options.renameEntry(item.path) : item.path;
        if (!safeEntry(QString::fromStdString(name))) return fail("Invalid extraction path.");
        const fs::path relative = options.keepDirectoryStructure ? fs::u8path(name) : fs::u8path(name).filename();
        const auto& secret = options.password.empty() ? password_ : options.password;
        if (item.isSymlink) {
            done += item.size;
            if (!options.keepDirectoryStructure) continue;
            if (item.size > 4096) return fail("Invalid link: " + QString::fromStdString(item.path));
            std::string destinationName;
            const auto status = streamEntry(sevenZipTool_, path_, QString::fromStdString(item.path), secret, item.size,
                [&](const QByteArray& chunk) { destinationName.append(chunk.constData(), chunk.size()); return true; },
                options.shouldCancel);
            if (!status) return status;
            links.add(item, relative, std::move(destinationName));
            continue;
        }
        if (item.isReparsePoint && item.size <= 16384) {
            QByteArray contents;
            const auto status = streamEntry(sevenZipTool_, path_, QString::fromStdString(item.path), secret, item.size,
                [&](const QByteArray& chunk) { contents += chunk; return true; }, options.shouldCancel);
            if (!status) return status;
            if (auto linkTarget = windowsLinkTarget(contents)) {
                done += item.size;
                if (!options.keepDirectoryStructure) continue;
                auto link = item;
                link.isSymlink = true;
                links.add(std::move(link), relative, std::move(*linkTarget));
                continue;
            }
        }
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
            const auto folder = createFolders(root, output, options);
            if (!folder) return folder;
            continue;
        }
        const auto folder = createFolders(root, output.parent_path(), options);
        if (!folder) return folder;
        auto file = StagedFile::create(output, item.mode, quarantineFor(options, root, output));
        if (!file) return Status::failure(file.error().code, file.error().message);
        Status written;
        const auto status = streamEntry(sevenZipTool_, path_, QString::fromStdString(item.path),
            secret, item.size, [&](const QByteArray& chunk) {
                written = file.value().write(chunk.constData(), static_cast<std::size_t>(chunk.size()));
                if (!written) return false;
                done += static_cast<std::uint64_t>(chunk.size());
                if (options.progress) options.progress(done, total);
                return true;
            }, options.shouldCancel);
        if (!written) return written;
        if (!status) return status;
        const auto committed = file.value().commit(item.modified);
        if (!committed) return committed;
    }
    const auto linked = links.finish(root, original, options);
    if (!linked) return linked;
    if (options.progress) options.progress(total, total);
    return linked;
} catch (const fs::filesystem_error& error) {
    return Status::failure(1, error.what());
}

Status createArchive(const fs::path& destination, const std::vector<fs::path>& inputs,
                     ArchiveFormat format, const AddOptions& options, ProgressCallback progress,
                     const ArchiveLayout& layout) try {
    if (const int threads = preference("prefs-advanced", "threads-per-job", 0).toInt(); threads > 0 && options.threads == 0) {
        auto settings = options;
        settings.threads = std::min(threads, 64);
        return createArchive(destination, inputs, format, settings, std::move(progress), layout);
    }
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
        auto prepared = prepareArchiveSources(destination, inputs, options, layout);
        if (!prepared) return Status::failure(prepared.error().code, prepared.error().message);
        auto settings = options;
        settings.includeEntry = {};
        settings.includeHidden = true;
        settings.removeSystemClutter = false;
        settings.linkRoot = prepared.value().root;
        const auto result = createArchive(destination, prepared.value().inputs, format, settings, std::move(progress));
        if (!result || !prepared.value().newestFile) return result;
        std::error_code error;
        const auto modified = *prepared.value().newestFile;
        if (!settings.splitBytes) {
            fs::last_write_time(destination, modified, error);
        } else {
            for (int part = 1; part <= 999; ++part) {
                const auto suffix = QStringLiteral(".%1").arg(part, 3, 10, QLatin1Char('0')).toStdString();
                const auto volume = fs::u8path(native::pathUtf8(destination) + suffix);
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
        if (input.filename().empty() || fs::weakly_canonical(input) == canonicalTarget || !names.insert(input.filename()).second) {
            return fail("Choose distinct inputs and a different output path.");
        }
        if (!fs::exists(fs::symlink_status(input))) return fail("Input was not found: " + display(input));
        copyInputs(input, sources, input.filename(), stage, canonicalTarget, options,
                   options.linkRoot.empty() ? input : options.linkRoot);
        if (fs::exists(fs::symlink_status(sources / input.filename()))) namesToAdd << display(input.filename());
    }
    if (options.shouldCancel && options.shouldCancel()) return fail("Archive creation cancelled.");
    if (namesToAdd.isEmpty()) return fail("No files or folders match the archive options.");
    const auto archive = stage / "archive.7z";
    QStringList flags{"-t7z", "-ms=off", "-snl", "-bso0"};
    if (options.compressionLevel >= 0) flags << QStringLiteral("-mx=%1").arg(options.compressionLevel);
    if (options.threads > 0 && extra.filter("-mmt").isEmpty()) flags << QStringLiteral("-mmt=%1").arg(options.threads);
    flags << extra;
    if (!options.password.empty()) flags << "-p" << "-mhe=on";
    const EntryList list(namesToAdd);
    if (!list.valid()) return fail("Cannot prepare the entry list for 7-Zip.");
    const auto status = run(sevenZip, list.arguments("a", display(archive), flags),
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
    if (command == "a") flags << "-ms=off" << "-snl";
    const EntryList list(entries);
    if (!list.valid()) return fail("Cannot prepare the entry list for 7-Zip.");
    return run(tool, list.arguments(command, archive, flags), {}, {}, {}, workingDirectory);
}

} // namespace bs
