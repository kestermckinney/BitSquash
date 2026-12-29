#include "engine/ArchiveReader.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <iostream>
#include <cstdlib>
#include <string_view>

namespace {

void writeString(std::ostream& output, std::string_view value) {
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

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    const std::string suffix = argc >= 2 ? argv[1] : "";
    const bool includeHidden = argc >= 3 && std::string_view(argv[2]) == "1";
    const std::uint64_t tarLimit = argc >= 4 ? std::strtoull(argv[3], nullptr, 10) : 0;
    if (suffix.size() > 12 || !std::ranges::all_of(suffix, [](unsigned char c) { return std::isalnum(c); })) return 2;
    auto stage = bs::TemporaryFolder::create(fs::temp_directory_path());
    if (!stage) return 2;
    auto source = stage.value()->path / ("archive." + suffix);
    std::ofstream input(source, std::ios::binary);
    if (!input) return 2;

    constexpr std::uint64_t maxPreviewSize = 128 * 1024 * 1024;
    std::uint64_t copied = 0;
    std::array<char, 64 * 1024> buffer;
    while (std::cin.read(buffer.data(), buffer.size()) || std::cin.gcount() > 0) {
        copied += static_cast<std::uint64_t>(std::cin.gcount());
        if (suffix == "tar" && tarLimit > 0 && copied > tarLimit) return 3;
        if (copied > maxPreviewSize || !input.write(buffer.data(), std::cin.gcount())) return 2;
    }
    input.close();
    if (!std::cin.eof() || !input) return 2;
    auto archive = bs::ArchiveReader::open(source.string());
    if (!archive) return 1;
    auto listed = archive.value().entries();
    if (!listed) return 1;

    const auto& entries = listed.value();
    std::uint64_t total = 0;
    std::size_t visibleCount = 0;
    for (const auto& item : entries) {
        if (!includeHidden && item.isHidden()) continue;
        total += item.size;
        ++visibleCount;
    }
    constexpr std::size_t maxRows = 500;
    std::cout << "{\"totalCount\":" << visibleCount << ",\"totalSize\":" << total << ",\"entries\":[";
    bool first = true;
    for (std::size_t index = 0; index < entries.size() && index < maxRows; ++index) {
        const auto& item = entries[index];
        if (!includeHidden && item.isHidden()) continue;
        if (!first) std::cout << ',';
        first = false;
        std::cout << "{\"path\":";
        writeString(std::cout, item.path);
        std::cout << ",\"size\":" << item.size << ",\"packedSize\":" << item.compressedSize
                  << ",\"modified\":" << item.modified << ",\"directory\":"
                  << (item.isDirectory ? "true" : "false") << ",\"attributes\":";
        writeString(std::cout, item.isDirectory ? "Directory" : "File");
        std::cout << '}';
    }
    std::cout << "]}\n";
    return std::cout ? 0 : 2;
}
