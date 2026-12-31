#include "PreviewArchive.h"

#include <shlwapi.h>

#include <archive.h>
#include <archive_entry.h>
#include <zip.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string_view>

std::wstring sizeText(std::uint64_t bytes) {
    wchar_t text[32]{};
    StrFormatByteSizeW(static_cast<LONGLONG>(bytes), text, static_cast<UINT>(std::size(text)));
    return text;
}

namespace {

std::wstring dateText(time_t time) {
    ULARGE_INTEGER ticks{};
    ticks.QuadPart = (static_cast<ULONGLONG>(time) + 11644473600ULL) * 10000000ULL;
    const FILETIME file{ticks.LowPart, ticks.HighPart};
    SYSTEMTIME utc{};
    SYSTEMTIME local{};
    wchar_t date[64]{};
    wchar_t clock[64]{};
    if (!FileTimeToSystemTime(&file, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local) ||
        !GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, date, static_cast<int>(std::size(date)), nullptr) ||
        !GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr, clock, static_cast<int>(std::size(clock)))) return {};
    return std::wstring(date) + L' ' + clock;
}

// Lets the readers fetch only the parts of the file that it needs, whatever its size.
struct StreamSource {
    IStream* stream;
    const PreviewState& state;
    zip_uint64_t size = 0;
    zip_uint64_t position = 0;
    zip_uint64_t bufferStart = 0;
    size_t bufferLength = 0;
    std::vector<unsigned char> buffer = std::vector<unsigned char>(64 * 1024);
    std::vector<unsigned char> block = std::vector<unsigned char>(64 * 1024); // Lent to libarchive.
    zip_error_t error{};
};

zip_int64_t readStream(StreamSource& source, unsigned char* target, zip_uint64_t length) {
    zip_uint64_t done = 0;
    while (done < length && source.position < source.size) {
        if (source.state.cancelled) break;
        if (source.position < source.bufferStart || source.position >= source.bufferStart + source.bufferLength) {
            LARGE_INTEGER place{};
            place.QuadPart = static_cast<LONGLONG>(source.position);
            ULONG received = 0;
            if (FAILED(source.stream->Seek(place, STREAM_SEEK_SET, nullptr)) ||
                FAILED(source.stream->Read(source.buffer.data(), static_cast<ULONG>(source.buffer.size()), &received)) || !received) break;
            source.bufferStart = source.position;
            source.bufferLength = received;
        }
        const auto offset = static_cast<size_t>(source.position - source.bufferStart);
        const auto count = static_cast<size_t>((std::min<zip_uint64_t>)(length - done, source.bufferLength - offset));
        std::memcpy(target + done, source.buffer.data() + offset, count);
        done += count;
        source.position += count;
    }
    if (done < length && source.position < source.size) {
        zip_error_set(&source.error, ZIP_ER_READ, 0);
        return -1;
    }
    return static_cast<zip_int64_t>(done);
}

zip_int64_t sourceCommand(void* context, void* data, zip_uint64_t length, zip_source_cmd_t command) {
    auto& source = *static_cast<StreamSource*>(context);
    switch (command) {
    case ZIP_SOURCE_OPEN:
        source.position = 0;
        return 0;
    case ZIP_SOURCE_READ:
        return readStream(source, static_cast<unsigned char*>(data), length);
    case ZIP_SOURCE_CLOSE:
    case ZIP_SOURCE_FREE:
        return 0;
    case ZIP_SOURCE_STAT: {
        auto* details = static_cast<zip_stat_t*>(data);
        zip_stat_init(details);
        details->size = source.size;
        details->valid = ZIP_STAT_SIZE;
        return sizeof(*details);
    }
    case ZIP_SOURCE_ERROR:
        return zip_error_to_data(&source.error, data, length);
    case ZIP_SOURCE_SEEK: {
        const auto position = zip_source_seek_compute_offset(source.position, source.size, data, length, &source.error);
        if (position < 0) return -1;
        source.position = static_cast<zip_uint64_t>(position);
        return 0;
    }
    case ZIP_SOURCE_TELL:
        return static_cast<zip_int64_t>(source.position);
    case ZIP_SOURCE_SUPPORTS:
        return zip_source_make_command_bitmap(ZIP_SOURCE_OPEN, ZIP_SOURCE_READ, ZIP_SOURCE_CLOSE, ZIP_SOURCE_STAT, ZIP_SOURCE_ERROR,
                                              ZIP_SOURCE_FREE, ZIP_SOURCE_SEEK, ZIP_SOURCE_TELL, ZIP_SOURCE_SUPPORTS, -1);
    default:
        zip_error_set(&source.error, ZIP_ER_OPNOTSUPP, 0);
        return -1;
    }
}

// Puts each folder before its contents, and folders before files, as Explorer does.
bool comesBefore(const PreviewRow& left, const PreviewRow& right) {
    size_t start = 0;
    for (;;) {
        const auto leftEnd = left.path.find(L'/', start);
        const auto rightEnd = right.path.find(L'/', start);
        const bool leftLast = leftEnd == left.path.npos;
        const bool rightLast = rightEnd == right.path.npos;
        const auto leftPart = left.path.substr(start, leftLast ? leftEnd : leftEnd - start);
        const auto rightPart = right.path.substr(start, rightLast ? rightEnd : rightEnd - start);
        if (leftPart != rightPart) {
            const bool leftFolder = !leftLast || left.directory;
            const bool rightFolder = !rightLast || right.directory;
            if (leftFolder != rightFolder) return leftFolder;
            const int order = StrCmpLogicalW(leftPart.c_str(), rightPart.c_str());
            return order ? order < 0 : leftPart < rightPart;
        }
        if (leftLast || rightLast) return leftLast && !rightLast;
        start = leftEnd + 1;
    }
}

PreviewRow makeRow(std::wstring path, bool directory) {
    PreviewRow row;
    row.directory = directory;
    row.depth = static_cast<int>(std::count(path.begin(), path.end(), L'/'));
    row.name = path.substr(path.rfind(L'/') + 1);
    row.path = std::move(path);
    return row;
}

// Collects rows, with the folders that the archive does not list.
class RowList {
public:
    // Null when the entry has no usable name or repeats a folder.
    PreviewRow* add(std::wstring path, bool directory) {
        std::replace(path.begin(), path.end(), L'\\', L'/');
        while (path.starts_with(L"./")) path.erase(0, 2);
        while (path.starts_with(L'/')) path.erase(0, 1);
        for (auto& character : path) {
            if (character < L' ') character = L' ';
        }
        directory = directory || path.ends_with(L'/');
        while (path.ends_with(L'/')) path.pop_back();
        if (path.empty() || path == L"." || path.size() > 4096) return nullptr;
        for (auto slash = path.find(L'/'); slash != path.npos; slash = path.find(L'/', slash + 1)) {
            auto folder = path.substr(0, slash);
            if (!folder.empty() && folders_.insert(folder).second) rows_.push_back(makeRow(std::move(folder), true));
        }
        if (directory && !folders_.insert(path).second) return nullptr;
        rows_.push_back(makeRow(std::move(path), directory));
        return &rows_.back();
    }

    std::vector<PreviewRow> take() {
        std::sort(rows_.begin(), rows_.end(), comesBefore);
        return std::move(rows_);
    }

private:
    std::vector<PreviewRow> rows_;
    std::set<std::wstring> folders_;
};

std::wstring wideName(const char* name) {
    if (!name) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, name, -1, nullptr, 0);
    if (length <= 1) return {};
    std::wstring wide(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, name, -1, wide.data(), length);
    wide.pop_back();
    return wide;
}

class ZipReader final : public PreviewArchive {
public:
    ZipReader(IStream* stream, zip_uint64_t size, PreviewState& state) : state_(state), source_{stream, state, size} {
        zip_error_init(&source_.error);
        zip_error_t error;
        zip_error_init(&error);
        auto* input = zip_source_function_create(sourceCommand, &source_, &error);
        if (input) archive_.reset(zip_open_from_source(input, ZIP_RDONLY, &error));
        if (input && !archive_) zip_source_free(input);
        zip_error_fini(&error);
    }

    bool list(std::vector<PreviewRow>& rows) override {
        if (!archive_) return false;
        RowList found;
        const auto count = zip_get_num_entries(archive_.get(), 0);
        for (zip_int64_t index = 0; index < count && !state_.cancelled; ++index) {
            ++state_.progress;
            zip_stat_t details;
            if (zip_stat_index(archive_.get(), index, 0, &details) != 0) continue;
            auto* row = found.add(wideName(zip_get_name(archive_.get(), index, 0)), false);
            if (!row) continue;
            row->index = static_cast<std::uint64_t>(index);
            if ((details.valid & ZIP_STAT_MTIME) && details.mtime > 0) row->modified = dateText(details.mtime);
            if (row->directory) continue;
            if (details.valid & ZIP_STAT_SIZE) row->bytes = details.size;
            row->size = sizeText(row->bytes);
            row->encrypted = (details.valid & ZIP_STAT_ENCRYPTION_METHOD) && details.encryption_method != ZIP_EM_NONE;
            row->kind = slides::kindOf(row->name);
        }
        rows = found.take();
        return true;
    }

    bool read(std::uint64_t index, std::size_t count, std::vector<std::uint8_t>& bytes) override {
        const std::unique_ptr<zip_file_t, decltype(&zip_fclose)> file(zip_fopen_index(archive_.get(), index, 0), zip_fclose);
        if (!file) return false;
        bytes.resize(count);
        std::size_t done = 0;
        while (done < count && !state_.cancelled) {
            const auto received = zip_fread(file.get(), bytes.data() + done, (std::min<std::size_t>)(count - done, 256 * 1024));
            if (received <= 0) return false;
            done += static_cast<std::size_t>(received);
        }
        return !state_.cancelled;
    }

private:
    PreviewState& state_;
    StreamSource source_;
    std::unique_ptr<zip_t, decltype(&zip_discard)> archive_{nullptr, zip_discard};
};

// 7z and TAR. These have no direct way to a file, so the reader only moves forward and starts again to go back.
class ForwardReader final : public PreviewArchive {
public:
    ForwardReader(IStream* stream, zip_uint64_t size, std::wstring fileName, PreviewState& state)
        : state_(state), source_{stream, state, size}, fileName_(std::move(fileName)) {}

    bool list(std::vector<PreviewRow>& rows) override {
        if (!restart()) return false;
        RowList found;
        int result = ARCHIVE_OK;
        while (!state_.cancelled && (result = next()) >= ARCHIVE_WARN) {
            const bool raw = archive_format(archive_.get()) == ARCHIVE_FORMAT_RAW;
            // Any file at all passes as raw data, so it must at least be compressed.
            if (raw && archive_filter_code(archive_.get(), 0) == ARCHIVE_FILTER_NONE) return false;
            ++state_.progress;
            const auto type = archive_entry_filetype(entry_);
            const auto* wide = archive_entry_pathname_w(entry_);
            auto* row = found.add(raw ? innerName() : wide ? wide : wideName(archive_entry_pathname(entry_)), type == AE_IFDIR);
            if (!row) continue;
            row->index = *position_;
            if (archive_entry_mtime_is_set(entry_) && archive_entry_mtime(entry_) > 0) row->modified = dateText(archive_entry_mtime(entry_));
            if (row->directory) continue;
            row->encrypted = archive_entry_is_encrypted(entry_) > 0;
            const bool regular = raw || (type == AE_IFREG && !archive_entry_hardlink(entry_));
            if (regular) row->kind = slides::kindOf(row->name);
            if (archive_entry_size_is_set(entry_)) row->bytes = static_cast<std::uint64_t>((std::max<la_int64_t>)(0, archive_entry_size(entry_)));
            if (raw) {
                // The size is only known after unpacking. One more byte than the limit is enough to tell.
                std::vector<std::uint8_t> bytes;
                if (!unpack(static_cast<std::size_t>(maxFileBytes) + 1, bytes, true)) return false;
                row->bytes = bytes.size();
                if (row->bytes <= maxFileBytes) row->size = sizeText(row->bytes);
                keep(position_, std::move(bytes));
                continue;
            }
            row->size = sizeText(row->bytes);
            // Finding the next entry of a compressed TAR unpacks this one anyway.
            const bool compressed = archive_filter_code(archive_.get(), 0) != ARCHIVE_FILTER_NONE;
            if (compressed && !row->encrypted && row->kind != slides::Kind::None && row->bytes > 0 && row->bytes <= maxFileBytes) {
                const auto wanted = static_cast<std::size_t>(row->kind == slides::Kind::Text ? (std::min)(row->bytes, maxTextBytes) : row->bytes);
                std::vector<std::uint8_t> bytes;
                if (kept_ + wanted <= maxKept && unpack(wanted, bytes, false)) keep(position_, std::move(bytes));
            }
        }
        rows = found.take();
        // A damaged archive still shows what was found before the damage.
        return result == atEnd || !rows.empty();
    }

    bool read(std::uint64_t index, std::size_t count, std::vector<std::uint8_t>& bytes) override {
        const auto known = files_.find(index);
        if (known != files_.end() && known->second.size() >= count) {
            bytes.assign(known->second.begin(), known->second.begin() + static_cast<std::ptrdiff_t>(count));
            return true;
        }
        if ((!position_ || *position_ >= index) && !restart()) return false;
        while (!position_ || *position_ < index) {
            if (state_.cancelled || next() < ARCHIVE_WARN) {
                archive_.reset();
                position_.reset();
                return false;
            }
        }
        return unpack(count, bytes, false);
    }

private:
    static constexpr std::size_t maxKept = 128 * 1024 * 1024;
    static constexpr int atEnd = -1000; // ARCHIVE_EOF is positive, which would pass for a good result.

    bool restart() {
        position_.reset();
        source_.position = 0;
        archive_.reset(archive_read_new());
        auto* reader = archive_.get();
        if (!reader) return false;
        for (const auto enable : {archive_read_support_filter_gzip, archive_read_support_filter_bzip2, archive_read_support_filter_xz,
                                  archive_read_support_filter_lzma, archive_read_support_filter_zstd, archive_read_support_filter_compress,
                                  archive_read_support_format_7zip, archive_read_support_format_tar, archive_read_support_format_raw}) {
            if (enable(reader) < ARCHIVE_WARN) return false;
        }
        archive_read_set_format_option(reader, "tar", "hdrcharset", "UTF-8");
        archive_read_set_seek_callback(reader, seek);
        archive_read_set_skip_callback(reader, skip);
        return archive_read_open(reader, &source_, nullptr, receive, nullptr) == ARCHIVE_OK;
    }

    int next() {
        const int result = archive_read_next_header(archive_.get(), &entry_);
        if (result >= ARCHIVE_WARN) position_ = position_ ? *position_ + 1 : 0;
        return result == ARCHIVE_EOF ? atEnd : result;
    }

    bool unpack(std::size_t count, std::vector<std::uint8_t>& bytes, bool mayEnd) {
        bytes.clear();
        while (bytes.size() < count) {
            if (state_.cancelled) return false;
            const auto done = bytes.size();
            bytes.resize((std::min)(count, done + 256 * 1024));
            const auto received = archive_read_data(archive_.get(), bytes.data() + done, bytes.size() - done);
            bytes.resize(done + static_cast<std::size_t>((std::max<la_ssize_t>)(0, received)));
            if (received < 0 || (!received && !mayEnd)) return false;
            if (!received) break;
        }
        return true;
    }

    void keep(const std::optional<std::uint64_t>& index, std::vector<std::uint8_t> bytes) {
        kept_ += bytes.size();
        files_[*index] = std::move(bytes);
    }

    // A compressed file without a name inside is named after the archive.
    std::wstring innerName() const {
        auto name = fileName_.substr(fileName_.find_last_of(L"\\/") + 1);
        const auto dot = name.rfind(L'.');
        if (dot != name.npos && dot > 0) name.erase(dot);
        return name.empty() ? L"Contents" : name;
    }

    static la_ssize_t receive(archive*, void* context, const void** data) {
        auto& source = *static_cast<StreamSource*>(context);
        const auto length = (std::min<zip_uint64_t>)(source.size - source.position, source.block.size());
        *data = source.block.data();
        return length ? static_cast<la_ssize_t>(readStream(source, source.block.data(), length)) : 0;
    }

    static la_int64_t seek(archive*, void* context, la_int64_t offset, int origin) {
        auto& source = *static_cast<StreamSource*>(context);
        const auto size = static_cast<la_int64_t>(source.size);
        const auto base = origin == SEEK_SET ? 0 : origin == SEEK_CUR ? static_cast<la_int64_t>(source.position) : size;
        if (offset < -base || offset > size - base) return ARCHIVE_FATAL;
        source.position = static_cast<zip_uint64_t>(base + offset);
        return base + offset;
    }

    static la_int64_t skip(archive*, void* context, la_int64_t count) {
        auto& source = *static_cast<StreamSource*>(context);
        const auto moved = (std::min)(static_cast<zip_uint64_t>((std::max<la_int64_t>)(0, count)), source.size - source.position);
        source.position += moved;
        return static_cast<la_int64_t>(moved);
    }

    PreviewState& state_;
    StreamSource source_;
    std::wstring fileName_;
    std::unique_ptr<archive, decltype(&archive_read_free)> archive_{nullptr, archive_read_free};
    archive_entry* entry_ = nullptr;
    std::optional<std::uint64_t> position_; // Entry that the reader is at.
    std::map<std::uint64_t, std::vector<std::uint8_t>> files_;
    std::size_t kept_ = 0;
};

} // namespace

std::unique_ptr<PreviewArchive> PreviewArchive::open(IStream* stream, PreviewState& state) {
    STATSTG information{};
    if (FAILED(stream->Stat(&information, STATFLAG_DEFAULT))) return {};
    std::wstring name = information.pwcsName ? information.pwcsName : L"";
    CoTaskMemFree(information.pwcsName);
    char start[2]{};
    ULONG received = 0;
    const LARGE_INTEGER beginning{};
    if (FAILED(stream->Seek(beginning, STREAM_SEEK_SET, nullptr)) || FAILED(stream->Read(start, sizeof(start), &received))) return {};
    const auto suffix = PathFindExtensionW(name.c_str());
    if ((start[0] == 'P' && start[1] == 'K') || _wcsicmp(suffix, L".zip") == 0) {
        return std::make_unique<ZipReader>(stream, information.cbSize.QuadPart, state);
    }
    return std::make_unique<ForwardReader>(stream, information.cbSize.QuadPart, std::move(name), state);
}
