#include <windows.h>
#include <unknwn.h>

#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#include "PreviewSlide.h"

#include <algorithm>

namespace slides {

bool renderPdf(const std::vector<std::uint8_t>& bytes, std::vector<std::uint8_t>& image) {
    using namespace winrt::Windows::Data::Pdf;
    using namespace winrt::Windows::Storage::Streams;
    bool rendered = false;
    try {
        InMemoryRandomAccessStream input;
        DataWriter writer(input);
        writer.WriteBytes(bytes);
        writer.StoreAsync().get();
        writer.DetachStream();
        input.Seek(0);
        const auto document = PdfDocument::LoadFromStreamAsync(input).get();
        if (document.PageCount() > 0) {
            const auto page = document.GetPage(0);
            const auto size = page.Size();
            PdfPageRenderOptions options;
            const float longest = (std::max)(size.Width, size.Height);
            const float scale = longest > 0 ? 1600 / longest : 1;
            options.DestinationWidth(static_cast<std::uint32_t>((std::max)(1.0f, size.Width * scale)));
            options.DestinationHeight(static_cast<std::uint32_t>((std::max)(1.0f, size.Height * scale)));
            InMemoryRandomAccessStream output;
            page.RenderToStreamAsync(output, options).get();
            output.Seek(0);
            DataReader reader(output);
            const auto length = static_cast<std::uint32_t>(output.Size());
            reader.LoadAsync(length).get();
            image.resize(length);
            reader.ReadBytes(image);
            rendered = true;
        }
    } catch (...) {
        // Damaged, protected, or not a PDF.
    }
    winrt::clear_factory_cache(); // The DLL can unload after this.
    return rendered;
}

} // namespace slides
