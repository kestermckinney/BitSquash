#pragma once

#include <filesystem>

struct archive;

namespace bs {

int openBrotliReader(archive* reader, const std::filesystem::path& path);
int openBrotliWriter(archive* writer, int descriptor);

} // namespace bs
