#include "engine/NativeFile.h"
#include "ArchiveLayout.h"

#include "engine/SourceFilter.h"

#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>

#include <algorithm>
#include <chrono>
#include <map>
#include <set>

namespace bs {
namespace {

namespace fs = std::filesystem;

QString text(const fs::path& path) { return QString::fromStdString(native::pathUtf8(path)); }

struct Source {
    fs::path file;
    fs::path originalName;
    fs::path outputName;
    fs::path selectedParent;
    bool directory;
    std::optional<fs::path> link; // Target to store when the source is a symbolic link.
};

bool outputVolume(const fs::path& path, const fs::path& output) {
    if (path.parent_path() != output.parent_path()) return false;
    const auto name = native::pathUtf8(path.filename());
    const auto prefix = native::pathUtf8(output.filename()) + '.';
    return name.starts_with(prefix) && name.size() == prefix.size() + 3 &&
        std::ranges::all_of(name.substr(prefix.size()), [](char byte) { return byte >= '0' && byte <= '9'; });
}

ArchiveEntry metadata(const Source& source) {
    ArchiveEntry entry;
    entry.path = native::pathUtf8(source.originalName);
    entry.isDirectory = source.directory;
    entry.isSymlink = source.link.has_value();
    if (entry.isSymlink) return entry;
    if (!source.directory) entry.size = fs::file_size(source.file);
    const auto time = native::systemTime(fs::last_write_time(source.file));
    entry.modified = std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count();
    return entry;
}

fs::path renamedLink(const fs::path& target, ArchiveRename mode) {
    fs::path result;
    for (const auto& part : target) {
        result /= part == ".." || part == "." ? part : fs::u8path(renameArchivePath(text(part), mode).toStdString());
    }
    return result;
}

fs::path repositoryRoot(const fs::path& directory, std::map<fs::path, fs::path>& roots) {
    if (const auto cached = roots.find(directory); cached != roots.end()) return cached->second;
    fs::path root;
    if (fs::exists(directory / ".git")) {
        root = directory;
    } else if (directory != directory.root_path()) {
        root = repositoryRoot(directory.parent_path(), roots);
    }
    roots.emplace(directory, root);
    return root;
}

struct CommandResult {
    int code;
    QByteArray data;
};

Result<CommandResult> executeGit(const QString& tool, const QStringList& arguments,
                                 const fs::path& workingDirectory, const QByteArray& input,
                                 const AddOptions& options) {
    QProcess process;
    process.setWorkingDirectory(text(workingDirectory));
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto& key : environment.keys()) {
        if (key.startsWith("GIT_")) environment.remove(key);
    }
    // Git accepts this name on every platform, but not the Windows device path that Qt returns.
    environment.insert("GIT_CONFIG_NOSYSTEM", "1");
    environment.insert("GIT_CONFIG_GLOBAL", "/dev/null");
    process.setProcessEnvironment(environment);
    process.start(tool, arguments);
    if (!process.waitForStarted()) return Error{1, process.errorString().toStdString()};
    if (!input.isEmpty() && process.write(input) != input.size()) return Error{1, "Cannot send paths to Git"};
    process.closeWriteChannel();
    QByteArray output;
    while (process.state() != QProcess::NotRunning) {
        if (options.shouldCancel && options.shouldCancel()) {
            process.kill();
            process.waitForFinished();
            return Error{1, "Archive creation cancelled"};
        }
        process.waitForReadyRead(80);
        output += process.readAllStandardOutput();
    }
    output += process.readAllStandardOutput();
    if (process.exitStatus() != QProcess::NormalExit) return Error{1, "Git stopped before checking ignored paths"};
    if (process.exitCode() > 1) {
        return Error{1, "Cannot apply .gitignore rules: " + process.readAllStandardError().trimmed().toStdString()};
    }
    return CommandResult{process.exitCode(), std::move(output)};
}

Result<std::set<fs::path>> ignoredPaths(const std::vector<Source>& sources, const fs::path& stage,
                                        const AddOptions& options) {
    const auto git = QStandardPaths::findExecutable("git");
    if (git.isEmpty()) return Error{1, "Git is required to apply .gitignore rules"};
    const auto metadata = stage / "ignore-repository";
    const auto init = executeGit(git, {"init", "--quiet", "--bare", "--template=", text(metadata)}, stage, {}, options);
    if (!init) return init.error();
    if (init.value().code != 0) return Error{1, "Cannot initialize the temporary ignore checker"};

    std::map<fs::path, QByteArray> checks;
    std::map<fs::path, fs::path> worktrees;
    for (const auto& item : sources) {
        auto root = repositoryRoot(item.file.parent_path(), worktrees);
        if (root.empty()) root = item.selectedParent;
        auto& paths = checks[root];
        paths += QByteArray::fromStdString(native::pathUtf8(item.file.lexically_relative(root)));
        if (item.directory) paths += '/';
        paths += '\0';
    }

    std::set<fs::path> ignored;
    for (const auto& [root, paths] : checks) {
        const auto result = executeGit(git, {"--git-dir=" + text(metadata), "--work-tree=" + text(root),
            "-c", "core.excludesFile=/dev/null", "check-ignore", "--no-index", "-z", "--stdin"},
            root, paths, options);
        if (!result) return result.error();
        for (const auto& match : result.value().data.split('\0')) {
            if (match.isEmpty()) continue;
            fs::path path = root / fs::u8path(match.toStdString());
            if (path.filename().empty()) path = path.parent_path();
            ignored.insert(path);
        }
    }
    return ignored;
}

} // namespace

Result<PreparedArchiveSources> prepareArchiveSources(
    const fs::path& output, const std::vector<fs::path>& inputs, const AddOptions& options,
    const ArchiveLayout& layout) try {
    if (inputs.empty()) return Error{1, "Choose at least one input"};
    const auto outputParent = fs::weakly_canonical(fs::absolute(output).parent_path());
    const auto target = fs::weakly_canonical(outputParent / output.filename());
    auto temporary = TemporaryFolder::create(outputParent);
    if (!temporary) return temporary.error();
    const auto stage = temporary.value()->path;
    const auto inputRoot = stage / "inputs";
    fs::create_directory(inputRoot);

    std::vector<Source> sources;
    auto collect = [&](auto&& self, const fs::path& source, const fs::path& original,
                       const fs::path& outputParentPath, const fs::path& selectedParent, const fs::path& linkRoot,
                       bool includeHidden) -> Status {
        if (options.shouldCancel && options.shouldCancel()) return Status::failure(1, "Archive creation cancelled");
        const auto canonical = fs::weakly_canonical(source);
        if (canonical == stage || canonical == target || outputVolume(canonical, target) ||
            (!options.excludedOutput.empty() && canonical == options.excludedOutput)) return Status::ok();
        const auto filename = native::pathUtf8(source.filename());
        if ((!includeHidden && filename.starts_with('.')) ||
            (layout.respectGitIgnore && filename == ".git") || !includeSource(options, source, native::pathUtf8(original))) {
            return Status::ok();
        }

        const auto link = sourceLink(source, linkRoot);
        if (link == SourceLink::Skip) return Status::ok();
        const bool keepLink = link == SourceLink::Keep;
        const bool directory = !keepLink && fs::is_directory(source);
        if (!keepLink && !directory && !fs::is_regular_file(source)) return Status::ok();
        const auto renamed = renameArchivePath(text(source.filename()), layout.rename).toStdString();
        if (renamed.empty() || renamed == "." || renamed == ".." || renamed.find_first_of("/\\:") != std::string::npos) {
            return Status::failure(1, "Invalid archive entry name: " + renamed);
        }
        const auto destination = outputParentPath / fs::u8path(renamed);
        sources.push_back({source, original, destination, selectedParent, directory,
            keepLink ? std::optional(renamedLink(fs::read_symlink(source), layout.rename)) : std::nullopt});
        if (directory) {
            for (const auto& child : fs::directory_iterator(source)) {
                const auto status = self(self, child.path(), original / child.path().filename(), destination,
                                         selectedParent, linkRoot, options.includeHidden);
                if (!status) return status;
            }
        }
        return Status::ok();
    };

    for (const auto& input : inputs) {
        const auto absolute = fs::absolute(input).lexically_normal();
        const auto source = fs::weakly_canonical(absolute.parent_path()) / absolute.filename();
        if (!fs::exists(source)) return Error{1, "Input was not found: " + native::pathUtf8(source)};
        if (fs::weakly_canonical(source) == target) return Error{1, "Choose a different path for the archive"};
        if (layout.omitRoot && inputs.size() == 1 && fs::is_directory(source) && !fs::is_symlink(source)) {
            for (const auto& child : fs::directory_iterator(source)) {
                const auto status = collect(collect, child.path(), source.filename() / child.path().filename(), {},
                                            source.parent_path(), source, options.includeHidden);
                if (!status) return status.error;
            }
        } else {
            const auto status = collect(collect, source, source.filename(), {}, source.parent_path(), source, true);
            if (!status) return status.error;
        }
    }

    std::set<fs::path> ignored;
    if (layout.respectGitIgnore && !sources.empty()) {
        auto found = ignoredPaths(sources, stage, options);
        if (!found) return found.error();
        ignored = std::move(found.value());
    }
    auto excluded = [&](const fs::path& path) {
        for (auto current = path; !current.empty();) {
            if (ignored.contains(current)) return true;
            const auto parent = current.parent_path();
            if (parent == current) break;
            current = parent;
        }
        return false;
    };

    // Keep ancestors of matching files even when a keep-only filter excludes the folder itself.
    std::set<fs::path> kept;
    for (auto item = sources.rbegin(); item != sources.rend(); ++item) {
        if (excluded(item->file)) continue;
        if (kept.contains(item->file)) {
            kept.insert(item->file.parent_path());
            continue;
        }
        if (layout.pruneEmptyFolders && item->directory) continue;
        if (layout.keepEntry && !layout.keepEntry(metadata(*item))) continue;
        kept.insert(item->file);
        kept.insert(item->file.parent_path());
    }

    std::set<fs::path> top;
    std::optional<fs::file_time_type> newestFile;
    std::vector<std::pair<fs::path, fs::path>> links; // Created last, when their targets exist.
    for (const auto& item : sources) {
        if (!kept.contains(item.file) || excluded(item.file)) continue;
        if (options.shouldCancel && options.shouldCancel()) return Error{1, "Archive creation cancelled"};
        const auto path = inputRoot / item.outputName;
        if (fs::exists(fs::symlink_status(path))) return Error{1, "Two inputs would use the archive path " + native::pathUtf8(item.outputName)};
        if (item.directory) {
            fs::create_directory(path);
        } else if (item.link) {
            links.emplace_back(*item.link, path);
        } else {
            if (layout.dateFromNewestFile) {
                const auto modified = fs::last_write_time(item.file);
                if (!newestFile || modified > *newestFile) newestFile = modified;
            }
            // Only link regular files. Copy link targets and files on a different volume.
            std::error_code error;
            if (!fs::is_symlink(item.file)) fs::create_hard_link(item.file, path, error);
            else error = std::make_error_code(std::errc::operation_not_supported);
            if (error) {
                fs::copy_file(item.file, path);
                fs::last_write_time(path, fs::last_write_time(item.file));
            }
        }
        top.insert(inputRoot / *item.outputName.begin());
    }
    for (const auto& [linkTarget, path] : links) {
        std::error_code error;
        native::createLink(linkTarget, path, error);
        if (error) return Error{1, "Cannot create link " + native::pathUtf8(path.filename()) + ": " + error.message()};
    }
    for (auto item = sources.rbegin(); item != sources.rend(); ++item) {
        if (item->directory && kept.contains(item->file) && !excluded(item->file)) {
            fs::last_write_time(inputRoot / item->outputName, fs::last_write_time(item->file));
        }
    }
    if (top.empty()) return Error{1, "No inputs match the save options"};
    return PreparedArchiveSources{std::move(temporary.value()), inputRoot, {top.begin(), top.end()}, newestFile};
} catch (const fs::filesystem_error& error) {
    return Error{1, error.what()};
}

} // namespace bs
