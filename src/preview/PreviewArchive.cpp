#include "PreviewArchive.h"

#include "engine/ArchiveEntry.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

namespace bs::preview {
namespace {

void writeString(std::ostringstream& output, std::string_view value) {
    constexpr char digits[] = "0123456789abcdef";
    output << '"';
    for (const unsigned char byte : value) {
        if (byte == '"' || byte == '\\') output << '\\' << byte;
        else if (byte < 0x20) output << "\\u00" << digits[byte >> 4] << digits[byte & 15];
        else output << byte;
    }
    output << '"';
}

} // namespace

std::optional<std::string> listingJson(ArchiveReader& archive, bool includeHidden, bool openPackages) {
    auto listed = archive.entries();
    if (!listed) return std::nullopt;

    auto entries = std::move(listed.value());
    if (!openPackages) {
        // Show each package as one item with the size of its contents.
        std::map<std::string, ArchiveEntry> packages;
        std::vector<ArchiveEntry> shown;
        for (auto& item : entries) {
            const auto name = enclosingPackage(item.path);
            // A plain file can share an extension with a package.
            if (name.empty() || (name == item.path && !item.isDirectory)) {
                shown.push_back(std::move(item));
                continue;
            }
            auto& package = packages[name];
            package.path = name;
            package.size += item.size;
            package.compressedSize += item.compressedSize;
            package.modified = std::max(package.modified, item.modified);
        }
        for (auto& [name, package] : packages) shown.push_back(std::move(package));
        entries = std::move(shown);
    }

    std::uint64_t total = 0;
    std::size_t visibleCount = 0;
    for (const auto& item : entries) {
        if (!includeHidden && item.isHidden()) continue;
        total += item.size;
        ++visibleCount;
    }
    constexpr std::size_t maxRows = 5000;
    std::ostringstream output;
    output << "{\"totalCount\":" << visibleCount << ",\"totalSize\":" << total << ",\"entries\":[";
    std::size_t rows = 0;
    for (const auto& item : entries) {
        if (rows == maxRows) break;
        if (!includeHidden && item.isHidden()) continue;
        if (rows++ > 0) output << ',';
        output << "{\"path\":";
        writeString(output, item.path);
        output << ",\"size\":" << item.size << ",\"packedSize\":" << item.compressedSize
               << ",\"modified\":" << item.modified << ",\"directory\":"
               << (item.isDirectory ? "true" : "false") << ",\"attributes\":";
        writeString(output, item.isDirectory ? "Directory" : "File");
        output << ",\"encrypted\":" << (item.isEncrypted ? "true" : "false");
        output << '}';
    }
    output << "]}\n";
    return output.str();
}

} // namespace bs::preview
