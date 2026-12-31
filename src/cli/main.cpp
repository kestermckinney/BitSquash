#include "core/ArchiveAccess.h"
#include "core/PresetRules.h"
#include "engine/NativeFile.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace bs;

namespace {

struct Args {
    std::string extraParameters;
    int zipEncoding = 0;
    ArchiveRename extractRename = ArchiveRename::Keep;
    std::string command;
    std::vector<std::string> positionals;
    std::vector<std::string> files;
    std::string to;
    std::string out;
    std::string password;
    std::string preset;
    std::string format;
    ArchiveLayout layout;
    AddOptions add;
    ExtractOptions extract;
    int extraFolder = 0;
    int archiveDisposition = 0;
    bool onePerFile = false;
    bool skipEmpty = false;
    bool passwordStdin = false;
    std::uint64_t splitBytes = 0;
    int level = -1;
    bool json = false;
    bool flat = false;
    bool noOverwrite = false;
    bool includeHidden = false;
    bool removeSystemClutter = false;
};

void printUsage() {
    std::cout <<
        "BitSquash command-line tool\n"
        "\n"
        "Usage:\n"
        "  bitsquash open <archive>\n"
        "  bitsquash list <archive> [--json] [--password P]\n"
        "  bitsquash info <archive> [--json] [--password P]\n"
        "  bitsquash test <archive> [--password P]\n"
        "  bitsquash extract <archive> --to <dir> [--files <path>...] [--password P]\n"
        "                    [--flat] [--no-overwrite] [--preset NAME]\n"
        "  bitsquash compress <path>... --out <archive> [--level 0-9]\n"
        "                    [--password P] [--include-hidden] [--preset NAME]\n"
        "                    [--remove-system-clutter-files]\n"
        "                    [--format FORMAT] [--one-per-file] [--split-size BYTES]\n"
        "  With --one-per-file, --out names an output folder.\n"
        "  Use --password-stdin to read a password from standard input.\n"
        "  bitsquash --version\n"
        "\n"
        "Examples:\n"
        "  bitsquash extract archive.zip --to ./out --files 'Photos/butternut.jpg'\n"
        "  bitsquash compress ./folder --out archive.zip --level 6\n"
        "  bitsquash list archive.zip --json\n";
}

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    return out;
}

std::string isoTime(std::int64_t epochSeconds) {
    if (epochSeconds <= 0) return {};
    std::time_t t = static_cast<std::time_t>(epochSeconds);
    std::tm tm{};
#ifdef Q_OS_WIN
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::string humanSize(std::uint64_t bytes) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < 4) {
        value /= 1024.0;
        ++unit;
    }
    char buf[32];
    if (unit == 0) {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f %s", value, units[unit]);
    }
    return buf;
}

int parseArgs(const std::vector<std::string>& tokens, Args& args) {
    if (tokens.empty()) return -1;

    std::size_t i = 0;
    if (tokens[0].rfind("--", 0) == 0) {
        // Flag-style compatibility: --list/--info/--test/--extract/--compress
        const std::string flag = tokens[0];
        if (flag == "--version" || flag == "-V") {
            args.command = "version";
            return 0;
        }
        if (flag == "--help" || flag == "-h") {
            args.command = "help";
            return 0;
        }
        if (flag == "--list") args.command = "list";
        else if (flag == "--info") args.command = "info";
        else if (flag == "--test") args.command = "test";
        else if (flag == "--extract") args.command = "extract";
        else if (flag == "--compress") args.command = "compress";
        else {
            std::cerr << "Unknown option: " << flag << "\n";
            return -2;
        }
        i = 1;
    } else {
        args.command = tokens[0];
        i = 1;
    }

    for (; i < tokens.size(); ++i) {
        const std::string& t = tokens[i];
        auto needValue = [&](const char* name) -> std::optional<std::string> {
            if (i + 1 >= tokens.size()) {
                std::cerr << "Missing value for " << name << "\n";
                return std::nullopt;
            }
            return tokens[++i];
        };
        if (t == "--json") {
            args.json = true;
        } else if (t == "--flat") {
            args.flat = true;
        } else if (t == "--no-overwrite") {
            args.noOverwrite = true;
        } else if (t == "--include-hidden") {
            args.includeHidden = true;
        } else if (t == "--remove-system-clutter-files" || t == "--remove-mac-only-files") {
            args.removeSystemClutter = true;
        } else if (t == "--one-per-file") {
            args.onePerFile = true;
        } else if (t == "--split-size") {
            auto v = needValue("--split-size");
            if (!v) return -2;
            const auto end = v->data() + v->size();
            const auto result = std::from_chars(v->data(), end, args.splitBytes);
            if (result.ec != std::errc{} || result.ptr != end || args.splitBytes == 0) {
                std::cerr << "--split-size requires a positive number of bytes\n";
                return -2;
            }
        } else if (t == "--preset") {
            auto v = needValue("--preset");
            if (!v) return -2;
            args.preset = *v;
        } else if (t == "--format") {
            auto v = needValue("--format");
            if (!v) return -2;
            args.format = *v;
        } else if (t == "--to" || t == "--destination") {
            auto v = needValue(t.c_str());
            if (!v) return -2;
            args.to = *v;
        } else if (t == "--out" || t == "-o") {
            auto v = needValue("--out");
            if (!v) return -2;
            args.out = *v;
        } else if (t == "--password-stdin") {
            args.passwordStdin = true;
        } else if (t == "--password" || t == "-p") {
            auto v = needValue("--password");
            if (!v) return -2;
            args.password = *v;
        } else if (t == "--level") {
            auto v = needValue("--level");
            if (!v) return -2;
            const auto end = v->data() + v->size();
            const auto result = std::from_chars(v->data(), end, args.level);
            if (result.ec != std::errc{} || result.ptr != end || args.level < 0 || args.level > 9) {
                std::cerr << "--level must be between 0 and 9\n";
                return -2;
            }
        } else if (t == "--files") {
            while (i + 1 < tokens.size() && tokens[i + 1].rfind("--", 0) != 0) {
                auto file = tokens[++i];
                while (file.starts_with("./")) file.erase(0, 2);
                while (file.size() > 1 && file.ends_with('/')) file.pop_back();
                args.files.push_back(std::move(file));
            }
        } else if (t.rfind("--", 0) == 0) {
            std::cerr << "Unknown option: " << t << "\n";
            return -2;
        } else {
            args.positionals.push_back(t);
        }
    }
    return 0;
}

int cmdList(const Args& args) {
    if (args.positionals.empty()) {
        std::cerr << "list requires an archive path\n";
        return 2;
    }
    auto archive = ArchiveAccess::open(args.positionals[0], args.password);
    if (!archive) {
        std::cerr << "Cannot open archive: " << archive.error().message << "\n";
        return 1;
    }
    auto entries = archive.value().entries();
    if (!entries) {
        std::cerr << "Cannot read archive: " << entries.error().message << "\n";
        return 1;
    }
    if (args.json) {
        std::cout << "{\"archive\":\"" << jsonEscape(args.positionals[0]) << "\",\"entries\":[";
        bool first = true;
        for (const auto& e : entries.value()) {
            if (!first) std::cout << ",";
            first = false;
            const double ratio = e.size > 0 ? (100.0 * static_cast<double>(e.compressedSize) /
                                               static_cast<double>(e.size))
                                            : 0.0;
            std::cout << "{\"path\":\"" << jsonEscape(e.path) << "\""
                      << ",\"directory\":" << (e.isDirectory ? "true" : "false")
                      << ",\"size\":" << e.size
                      << ",\"compressedSize\":" << e.compressedSize
                      << ",\"ratio\":" << ratio
                      << ",\"modified\":\"" << isoTime(e.modified) << "\""
                      << ",\"encrypted\":" << (e.isEncrypted ? "true" : "false")
                      << ",\"crc\":" << e.crc
                      << "}";
        }
        std::cout << "]}\n";
        return 0;
    }
    std::cout << "Archive: " << args.positionals[0] << "\n";
    std::cout << "  Size      Packed   Ratio  Modified             Path\n";
    for (const auto& e : entries.value()) {
        char ratio[16] = "-";
        if (!e.isDirectory && e.size > 0) {
            std::snprintf(ratio, sizeof(ratio), "%3.0f%%",
                          100.0 * static_cast<double>(e.compressedSize) /
                              static_cast<double>(e.size));
        }
        char mod[32] = "-";
        const std::string iso = isoTime(e.modified);
        if (!iso.empty()) std::snprintf(mod, sizeof(mod), "%s", iso.c_str());
        std::cout << "  " << humanSize(e.size) << "  " << humanSize(e.compressedSize) << "  "
                  << ratio << "  " << mod << "  " << e.path << (e.isDirectory ? "/" : "")
                  << (e.isEncrypted ? "  [encrypted]" : "") << "\n";
    }
    return 0;
}

int cmdInfo(const Args& args) {
    if (args.positionals.empty()) {
        std::cerr << "info requires an archive path\n";
        return 2;
    }
    auto archive = ArchiveAccess::open(args.positionals[0], args.password);
    if (!archive) {
        std::cerr << "Cannot open archive: " << archive.error().message << "\n";
        return 1;
    }
    auto stats = archive.value().stats();
    auto comment = archive.value().comment();
    if (!stats) {
        std::cerr << "Cannot read archive: " << stats.error().message << "\n";
        return 1;
    }
    const auto& s = stats.value();
    const double ratio = s.totalSize > 0
                             ? 100.0 * static_cast<double>(s.totalPacked) /
                                   static_cast<double>(s.totalSize)
                             : 0.0;
    if (args.json) {
        std::cout << "{\"archive\":\"" << jsonEscape(args.positionals[0]) << "\""
                  << ",\"format\":\"" << jsonEscape(archive.value().formatName().toStdString()) << "\""
                  << ",\"files\":" << s.fileCount
                  << ",\"folders\":" << s.folderCount
                  << ",\"size\":" << s.totalSize
                  << ",\"packed\":" << s.totalPacked
                  << ",\"ratio\":" << ratio
                  << ",\"comment\":\"" << jsonEscape(comment ? comment.value() : std::string()) << "\""
                  << "}\n";
        return 0;
    }
    std::cout << "Archive: " << args.positionals[0] << "\n"
              << "  Format:  " << archive.value().formatName().toStdString() << "\n"
              << "  Files:   " << s.fileCount << "\n"
              << "  Folders: " << s.folderCount << "\n"
              << "  Size:    " << humanSize(s.totalSize) << "\n"
              << "  Packed:  " << humanSize(s.totalPacked) << "\n";
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.0f%%", ratio);
    std::cout << "  Ratio:   " << buf << "\n";
    if (comment && !comment.value().empty()) std::cout << "  Comment: " << comment.value() << "\n";
    return 0;
}

int cmdTest(const Args& args) {
    if (args.positionals.empty()) {
        std::cerr << "test requires an archive path\n";
        return 2;
    }
    auto archive = ArchiveAccess::open(args.positionals[0], args.password);
    if (!archive) {
        std::cerr << "Cannot open archive: " << archive.error().message << "\n";
        return 1;
    }
    Status st = archive.value().test(args.password);
    if (!st) {
        std::cerr << "Test failed: " << st.error.message << "\n";
        return 1;
    }
    std::cout << "OK: archive passed the integrity test\n";
    return 0;
}

int cmdExtract(const Args& args) {
    if (args.positionals.empty()) {
        std::cerr << "extract requires an archive path\n";
        return 2;
    }
    if (args.to.empty()) {
        std::cerr << "extract requires --to <directory>\n";
        return 2;
    }
    auto archive = ArchiveAccess::open(args.positionals[0], args.password);
    if (!archive) {
        std::cerr << "Cannot open archive: " << archive.error().message << "\n";
        return 1;
    }
    const auto entries = archive.value().entries();
    if (!entries) {
        std::cerr << "Cannot read archive: " << entries.error().message << "\n";
        return 1;
    }
    for (const auto& file : args.files) {
        if (std::ranges::none_of(entries.value(), [&](const auto& entry) {
            return entry.path == file || entry.path.starts_with(file + '/');
        })) {
            std::cerr << "Not in the archive: " << file << "\n";
            return 1;
        }
    }
    auto opts = args.extract;
    opts.onlyPaths = args.files;
    opts.password = args.password;
    opts.overwrite = !args.noOverwrite;
    opts.skipEmptyDirectories |= args.skipEmpty;
    opts.keepDirectoryStructure = !args.flat;
    const int encoding = archive.value().isZip() ? zipTextEncoding(args.zipEncoding) : 0;
    if (encoding || args.extractRename != ArchiveRename::Keep) {
        opts.renameEntry = archivePathMapping(entries.value(), encoding, args.extractRename);
    }
    auto destination = args.to;
    const auto source = QString::fromStdString(args.positionals[0]);
    const auto folder = extraFolderName(args.extraFolder, source, entries.value(), opts);
    if (!folder.isEmpty()) destination = native::pathUtf8(fs::u8path(destination) / fs::u8path(folder.toStdString()));
    Status st = archive.value().extract(destination, opts);
    if (!st) {
        std::cerr << "Extract failed: " << st.error.message << "\n";
        return 1;
    }
    if (!st.warning.empty()) std::cerr << "Warning: " << st.warning << "\n";
    std::cout << "Extracted to " << destination << "\n";
    if (args.archiveDisposition) {
        const auto suffix = QFileInfo(source).suffix();
        const bool part = suffix.size() == 3 && suffix.toInt() > 0;
        // Only discard an archive whose contents were all extracted.
        if (args.archiveDisposition != 1 || part || !st.warning.empty() || !args.files.empty()) {
            std::cerr << "Warning: The archive was left in place\n";
        } else if (QFile file(source); !file.moveToTrash()) {
            std::cerr << "Cannot move the archive to the Trash: " << file.errorString().toStdString() << "\n";
            return 1;
        }
    }
    return 0;
}

int cmdCompress(const Args& args) {
    if (args.positionals.empty()) {
        std::cerr << "compress requires at least one input path\n";
        return 2;
    }
    if (args.out.empty()) {
        std::cerr << "compress requires --out <archive>\n";
        return 2;
    }
    const auto outPath = fs::u8path(args.out);
    if (outPath.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(outPath.parent_path(), ec);
    }
    std::string outputName = args.format.empty() && !args.onePerFile ? native::pathUtf8(outPath.filename())
        : "archive." + (args.format.empty() ? std::string("zip") : args.format);
    std::transform(outputName.begin(), outputName.end(), outputName.begin(),
                   [](unsigned char character) { return std::tolower(character); });
    if (outputName.ends_with(".rar") || outputName.ends_with(".cbr")) {
        std::cerr << "RAR is supported for reading only\n";
        return 2;
    }
    ArchiveFormat format = ArchiveFormat::Zip;
    if (outputName.ends_with(".7z")) format = ArchiveFormat::SevenZip;
    else if (outputName.ends_with(".tar")) format = ArchiveFormat::Tar;
    else if (outputName.ends_with(".tgz") || outputName.ends_with(".tar.gz")) format = ArchiveFormat::TarGzip;
    else if (outputName.ends_with(".tbz") || outputName.ends_with(".tbz2") ||
             outputName.ends_with(".tar.bz2")) format = ArchiveFormat::TarBzip2;
    else if (outputName.ends_with(".txz") || outputName.ends_with(".tar.xz")) format = ArchiveFormat::TarXz;
    else if (outputName.ends_with(".tz") || outputName.ends_with(".tar.z")) format = ArchiveFormat::TarCompress;
    else if (outputName.ends_with(".tzst") || outputName.ends_with(".tar.zst")) format = ArchiveFormat::TarZstd;
    else if (outputName.ends_with(".tbr") || outputName.ends_with(".tar.br")) format = ArchiveFormat::TarBrotli;
    else if (outputName.ends_with(".xar")) format = ArchiveFormat::Xar;
    else if (outputName.ends_with(".iso")) format = ArchiveFormat::Iso;
    else if (outputName.ends_with(".dmg")) format = ArchiveFormat::Dmg;
    else if (!outputName.ends_with(".zip")) {
        std::cerr << "Unsupported output extension\n";
        return 2;
    }

    auto add = args.add;
    add.compressionLevel = args.level;
    add.extraParameters = args.extraParameters;
    add.includeHidden |= args.includeHidden;
    add.removeSystemClutter |= args.removeSystemClutter;
    add.password = args.password;
    add.splitBytes = args.splitBytes;
    std::vector<fs::path> inputs;
    for (const auto& input : args.positionals) {
        auto path = fs::u8path(input).lexically_normal();
        if (path.filename().empty()) path = path.parent_path();
        if (path.filename() == ".") path = fs::absolute(path).parent_path();
        inputs.push_back(std::move(path));
    }
    if (args.onePerFile) {
        add.requireNew = true;
        std::error_code error;
        fs::create_directories(outPath, error);
        if (error) {
            std::cerr << "Cannot create output folder: " << error.message() << "\n";
            return 1;
        }
        std::vector<fs::path> outputs;
        std::string extension = args.format.empty() ? "zip" : args.format;
        if (!extension.empty() && extension.front() == '.') extension.erase(0, 1);
        for (const auto& input : inputs) {
            auto output = outPath / fs::u8path(native::pathUtf8(input.filename()) + "." + extension);
            if (fs::exists(output) || std::find(outputs.begin(), outputs.end(), output) != outputs.end()) {
                std::cerr << "An output already exists: " << output << "\n";
                return 1;
            }
            outputs.push_back(std::move(output));
        }
        for (std::size_t index = 0; index < inputs.size(); ++index) {
            const auto result = bs::createArchive(outputs[index], {inputs[index]}, format, add, {}, args.layout);
            if (!result) {
                std::cerr << "Cannot write archive: " << result.error.message << "\n";
                return 1;
            }
            std::cout << "Created " << native::pathUtf8(outputs[index]) << (args.splitBytes ? ".001" : "") << "\n";
        }
        return 0;
    }
    const auto saved = bs::createArchive(outPath, inputs, format, add, {}, args.layout);
    if (!saved) {
        std::cerr << "Cannot write archive: " << saved.error.message << "\n";
        return 1;
    }
    std::cout << "Created " << args.out << (args.splitBytes ? ".001" : "") << "\n";
    return 0;
}

int cmdOpen(const Args& args) {
    if (args.positionals.size() != 1) {
        std::cerr << "open requires one archive path\n";
        return 2;
    }
    std::error_code error;
    const auto archive = fs::absolute(fs::u8path(args.positionals[0]), error);
    if (error || !fs::is_regular_file(archive, error)) {
        std::cerr << "Archive not found\n";
        return 1;
    }
#ifdef Q_OS_MACOS
    const auto current = fs::canonical(QCoreApplication::applicationFilePath().toStdString(), error);
    const auto appDirectory = current.parent_path().parent_path().parent_path();
    const auto sibling = current.parent_path() / "BitSquash.app";
    QStringList command;
    if (!error && appDirectory.extension() == ".app") {
        command << "-a" << QString::fromStdString(appDirectory.string());
    } else if (!error && fs::is_directory(sibling, error)) {
        command << "-a" << QString::fromStdString(sibling.string());
    } else {
        command << "-b" << "org.bitsquash.BitSquash";
    }
    command << QString::fromStdString(archive.string());
    return QProcess::execute("/usr/bin/open", command) == 0 ? 0 : 1;
#elif defined(Q_OS_WIN)
    const auto gui = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("BitSquash.exe"));
    if (QProcess::startDetached(gui, {QString::fromStdString(native::pathUtf8(archive))})) return 0;
    std::cerr << "Cannot launch BitSquash.exe\n";
    return 1;
#else
    QStringList candidates;
    const auto sibling = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("bitsquash-gui"));
    if (QFileInfo(sibling).isExecutable()) candidates << sibling;
    const auto found = QStandardPaths::findExecutable(QStringLiteral("bitsquash-gui"));
    if (!found.isEmpty()) candidates << found;
    for (const auto& gui : candidates) {
        if (QProcess::startDetached(gui, {QString::fromStdString(native::pathUtf8(archive))})) return 0;
    }
    std::cerr << "Cannot launch bitsquash-gui\n";
    return 1;
#endif
}

bool applyPreset(Args& args) {
    if (args.preset.empty()) return true;
    if (args.command != "compress" && args.command != "extract") {
        std::cerr << "--preset requires compress or extract\n";
        return false;
    }
    const bool saving = args.command == "compress";
    const QString kind = saving ? "save" : "extract";
    const auto options = presets(kind);
    const auto name = QString::fromStdString(args.preset);
    const auto found = std::ranges::find_if(options, [&](const auto& item) {
        return item.name.compare(name, Qt::CaseInsensitive) == 0;
    });
    if (found == options.end()) {
        std::cerr << "Unknown " << kind.toStdString() << " preset: " << args.preset << "\n";
        return false;
    }
    const auto value = [&](const QString& key, const QVariant& fallback = {}) {
        return presetValue(kind, *found, key, fallback);
    };
    if (saving) {
        static const QStringList formats{"zip", "7z", "tar", "tar.gz", "tar.bz2", "tar.xz",
            "tar.zst", "tar.br", "dmg", "iso", "xar"};
        const auto format = value("format").toInt();
        if (args.format.empty() && format >= 0 && format < formats.size()) args.format = formats[format].toStdString();
        const auto encryption = value("encryption").toInt();
        if (encryption != 0 && (args.password.empty() ||
            !((args.format == "zip" && encryption == 2) || (args.format == "7z" && encryption == 3)))) {
            std::cerr << "This encryption preset requires a supported format and --password\n";
            return false;
        }
        if (args.level < 0 && args.format == "zip") {
            constexpr int levels[]{0, 1, -1, 6, 9};
            const int level = value("compression", 2).toInt();
            if (level >= 0 && level < 5) args.level = levels[level];
        }
        args.extraParameters = value("extra-parameters").toString().toStdString();
        args.layout.rename = static_cast<ArchiveRename>(std::clamp(value("rename-items", 0).toInt(), 0, 4));
        args.layout.omitRoot = value("leave-out-the-root-folder-if-there-is-only-one", false).toBool();
        args.layout.respectGitIgnore = value("follow-gitignore-files", false).toBool();
        args.layout.dateFromNewestFile = value("date-the-archive-like-its-newest-file", false).toBool();
        args.add.includeHidden = value("include-hidden-files", false).toBool();
        args.add.removeSystemClutter = value("remove-system-clutter-files").toBool();
        if (args.format == "zip") args.add.archiveComment = value("archive-comment").toString().toStdString();
        if (const auto index = presetFilterIndex(kind, *found)) {
            applySaveFilter(archiveFilters()[index - 1], args.add, args.layout);
        }
        args.onePerFile |= value("make-one-archive-per-item-in-the-queue").toBool();
        if (!args.splitBytes) {
            const auto count = value("split-into-parts-of").toULongLong();
            const auto unit = std::clamp(value("unit", 1).toInt(), 0, 2);
            const auto multiplier = std::uint64_t{1024} << (10 * unit);
            if (count <= UINT64_MAX / multiplier) args.splitBytes = count * multiplier;
        }
    } else {
        args.zipEncoding = value("windows-zip-text", 0).toInt();
        args.extractRename = static_cast<ArchiveRename>(std::clamp(value("rename-items", 0).toInt(), 0, 4));
        args.flat |= value("extract-flat").toBool();
        args.noOverwrite |= value("files", 0).toInt() != 1;
        const auto index = presetFilterIndex(kind, *found);
        applyExtractFilter(index ? archiveFilters()[index - 1] : SavedFilter{}, value("pattern").toString().trimmed(), args.extract);
        args.extraFolder = value("make-an-extra-folder").toInt();
        args.archiveDisposition = value("move-archive-to").toInt();
        args.skipEmpty = value("skip-empty-folders", false).toBool();
        if (args.to.empty() && !args.positionals.empty()) {
            const auto location = value("extract-to").toInt();
            if (location == 0) args.to = bs::native::pathUtf8(fs::absolute(fs::u8path(args.positionals.front())).parent_path());
            if (location == 1) args.to = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation).toStdString();
            if (location == 2) args.to = QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation).toStdString();
            if (location == 4) args.to = value("chosen-folder").toString().toStdString();
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    app.setOrganizationName("BitSquash");
    app.setApplicationName("BitSquash");
    // Lets scripts and tests use presets from a separate folder.
    if (const auto folder = qEnvironmentVariable("BITSQUASH_SETTINGS_DIR"); !folder.isEmpty()) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder);
    }
    Args args;
    std::vector<std::string> tokens;
#ifdef Q_OS_WIN
    for (const auto& argument : app.arguments().mid(1)) tokens.push_back(argument.toStdString());
#else
    for (int i = 1; i < argc; ++i) tokens.emplace_back(argv[i]);
#endif
    const int parseResult = parseArgs(tokens, args);
    if (parseResult == -1) {
        printUsage();
        return 2;
    }
    if (parseResult == -2) return 2;
    if (parseResult == -1 || args.command.empty() || args.command == "help") {
        printUsage();
        return 0;
    }
    if (args.command == "version") {
        std::cout << "bitsquash " BITSQUASH_VERSION "\n";
        return 0;
    }
    if (args.passwordStdin) {
        if (!args.password.empty() || !std::getline(std::cin, args.password)) {
            std::cerr << "Supply one password on standard input.\n";
            return 2;
        }
        if (!args.password.empty() && args.password.back() == '\r') args.password.pop_back();
    }
    if (!applyPreset(args)) return 2;
    if (args.command == "open") return cmdOpen(args);
    if (args.command == "list") return cmdList(args);
    if (args.command == "info") return cmdInfo(args);
    if (args.command == "test") return cmdTest(args);
    if (args.command == "extract") return cmdExtract(args);
    if (args.command == "compress") return cmdCompress(args);
    std::cerr << "Unknown command: " << args.command << "\n";
    printUsage();
    return 2;
}
