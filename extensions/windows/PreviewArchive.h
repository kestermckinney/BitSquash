#pragma once

#include "PreviewSlide.h"

#include <objidl.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct PreviewRow {
    std::wstring path; // Without a closing slash.
    std::wstring name;
    std::wstring size;
    std::wstring modified;
    std::uint64_t bytes = 0;
    std::uint64_t index = 0; // Place in the archive.
    slides::Kind kind = slides::Kind::None;
    int depth = 0;
    int icon = -1; // Found when the row is first drawn.
    bool directory = false;
    bool encrypted = false;
};

constexpr std::uint64_t maxFileBytes = 50 * 1024 * 1024;
constexpr std::uint64_t maxTextBytes = 256 * 1024;

std::wstring sizeText(std::uint64_t bytes);

// The thread that reads updates the progress. Another thread can cancel.
struct PreviewState {
    std::atomic<bool> cancelled = false;
    std::atomic<unsigned> progress = 0; // Entries found so far.
};

// Reads an archive from a stream, on one thread.
class PreviewArchive {
public:
    virtual ~PreviewArchive() = default;
    // Lists the entries in folder order. False when this is not a readable archive.
    virtual bool list(std::vector<PreviewRow>& rows) = 0;
    // Reads the first bytes of an entry.
    virtual bool read(std::uint64_t index, std::size_t count, std::vector<std::uint8_t>& bytes) = 0;

    static std::unique_ptr<PreviewArchive> open(IStream* stream, PreviewState& state);
};
