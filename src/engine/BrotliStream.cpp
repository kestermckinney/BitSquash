#include "BrotliStream.h"

#include <archive.h>
#include <brotli/decode.h>
#include <brotli/encode.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <memory>
#include "NativeFile.h"

namespace bs {
namespace {

constexpr std::size_t bufferSize = 65536;
using Buffer = std::array<std::uint8_t, bufferSize>;

struct Decoder {
    std::unique_ptr<FILE, decltype(&std::fclose)> file{nullptr, std::fclose};
    std::unique_ptr<BrotliDecoderState, decltype(&BrotliDecoderDestroyInstance)> state{
        BrotliDecoderCreateInstance(nullptr, nullptr, nullptr), BrotliDecoderDestroyInstance};
    Buffer input;
    Buffer output;
    const std::uint8_t* next = nullptr;
    std::size_t remaining = 0;
    bool finished = false;
};

int streamError(archive* stream, const char* message) {
    archive_set_error(stream, EIO, "%s", message);
    return ARCHIVE_FATAL;
}

la_ssize_t readBrotli(archive* stream, void* context, const void** buffer) {
    auto& decoder = *static_cast<Decoder*>(context);
    *buffer = decoder.output.data();
    while (!decoder.finished) {
        if (!decoder.remaining && !BrotliDecoderHasMoreOutput(decoder.state.get())) {
            decoder.remaining = std::fread(decoder.input.data(), 1, decoder.input.size(),
                                           decoder.file.get());
            decoder.next = decoder.input.data();
        }
        auto* nextOutput = decoder.output.data();
        auto availableOutput = decoder.output.size();
        const auto result = BrotliDecoderDecompressStream(decoder.state.get(), &decoder.remaining,
            &decoder.next, &availableOutput, &nextOutput, nullptr);
        if (result == BROTLI_DECODER_RESULT_ERROR ||
            (result == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT && std::feof(decoder.file.get())) ||
            std::ferror(decoder.file.get())) {
            return streamError(stream, "Invalid or truncated Brotli stream");
        }
        decoder.finished = result == BROTLI_DECODER_RESULT_SUCCESS;
        if (decoder.finished && (decoder.remaining || std::fgetc(decoder.file.get()) != EOF ||
                                 std::ferror(decoder.file.get()))) {
            return streamError(stream, "Unexpected data after Brotli stream");
        }
        if (availableOutput != decoder.output.size()) return decoder.output.size() - availableOutput;
    }
    return 0;
}

int closeBrotliReader(archive*, void* context) {
    delete static_cast<Decoder*>(context);
    return ARCHIVE_OK;
}

struct Encoder {
    std::unique_ptr<BrotliEncoderState, decltype(&BrotliEncoderDestroyInstance)> state{
        BrotliEncoderCreateInstance(nullptr, nullptr, nullptr), BrotliEncoderDestroyInstance};
    int descriptor;
    Buffer output;
};

bool encode(Encoder& encoder, BrotliEncoderOperation operation,
            const std::uint8_t* input, std::size_t length) {
    do {
        auto available = encoder.output.size();
        auto* next = encoder.output.data();
        if (!BrotliEncoderCompressStream(encoder.state.get(), operation, &length, &input,
                                         &available, &next, nullptr)) return false;
        auto remaining = encoder.output.size() - available;
        const auto* data = encoder.output.data();
        while (remaining) {
            const auto written = native::writeFile(encoder.descriptor, data, remaining);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) return false;
            data += written;
            remaining -= written;
        }
    } while (length || BrotliEncoderHasMoreOutput(encoder.state.get()) ||
             (operation == BROTLI_OPERATION_FINISH && !BrotliEncoderIsFinished(encoder.state.get())));
    return true;
}

la_ssize_t writeBrotli(archive* stream, void* context, const void* buffer, std::size_t length) {
    auto& encoder = *static_cast<Encoder*>(context);
    if (!encode(encoder, BROTLI_OPERATION_PROCESS, static_cast<const std::uint8_t*>(buffer), length)) {
        return streamError(stream, "Cannot write Brotli stream");
    }
    return length;
}

int closeBrotliWriter(archive* stream, void* context) {
    return encode(*static_cast<Encoder*>(context), BROTLI_OPERATION_FINISH, nullptr, 0)
        ? ARCHIVE_OK : streamError(stream, "Cannot finish Brotli stream");
}

int freeBrotliWriter(archive*, void* context) {
    delete static_cast<Encoder*>(context);
    return ARCHIVE_OK;
}

} // namespace

int openBrotliReader(archive* reader, const std::filesystem::path& path) {
    auto decoder = std::make_unique<Decoder>();
#ifdef _WIN32
    decoder->file.reset(_wfopen(path.c_str(), L"rb"));
#else
    decoder->file.reset(std::fopen(path.c_str(), "rb"));
#endif
    if (!decoder->file || !decoder->state) return streamError(reader, "Cannot open Brotli stream");
    return archive_read_open(reader, decoder.release(), nullptr, readBrotli, closeBrotliReader);
}

int openBrotliWriter(archive* writer, int descriptor) {
    auto encoder = std::make_unique<Encoder>();
    encoder->descriptor = descriptor;
    if (!encoder->state) return streamError(writer, "Cannot initialize Brotli encoder");
    BrotliEncoderSetParameter(encoder->state.get(), BROTLI_PARAM_QUALITY, 6);
    archive_write_set_bytes_per_block(writer, 0);
    return archive_write_open2(writer, encoder.release(), nullptr, writeBrotli,
                               closeBrotliWriter, freeBrotliWriter);
}

} // namespace bs
