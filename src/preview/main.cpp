#include "PreviewArchive.h"
#include "engine/ArchiveReader.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    const std::string suffix = argc >= 2 ? argv[1] : "";
    const bool includeHidden = argc >= 3 && std::string_view(argv[2]) == "1";
    const bool openPackages = argc >= 5 && std::string_view(argv[4]) == "1";
    // With an entry name, the helper prints that file instead of the listing.
    const std::string entry = argc >= 6 ? argv[5] : "";
    const std::uint64_t entryLimit = argc >= 7 ? std::strtoull(argv[6], nullptr, 10) : 0;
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
    auto archive = bs::ArchiveReader::open(bs::native::pathUtf8(source));
    if (!archive) return 1;
    if (!entry.empty()) {
        const auto data = archive.value().readEntry(entry, entryLimit);
        if (!data) return 1;
        std::cout.write(reinterpret_cast<const char*>(data.value().data()), static_cast<std::streamsize>(data.value().size()));
        return std::cout.flush() ? 0 : 2;
    }
    auto listed = bs::preview::listingJson(archive.value(), includeHidden, openPackages);
    if (!listed) return 1;
    std::cout << listed.value();
    return std::cout ? 0 : 2;
}
