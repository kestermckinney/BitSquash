#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

// Turns the bytes of one archive entry into something the preview can draw.
namespace slides {

enum class Kind { None, Image, Pdf, Text };

struct Picture {
    int width = 0;
    int height = 0;
    std::vector<std::uint32_t> pixels; // Top row first, 0x00RRGGBB.
};

enum class Outcome { Ready, TooLarge, Unreadable };

Kind kindOf(const std::wstring& name);
Outcome readPicture(std::vector<std::uint8_t>& bytes, COLORREF background, Picture& picture);
bool readText(const std::vector<std::uint8_t>& bytes, bool cut, std::wstring& text);
// Draws the first page as an encoded image. The calling thread must be in the multithreaded apartment.
bool renderPdf(const std::vector<std::uint8_t>& bytes, std::vector<std::uint8_t>& image);

} // namespace slides
