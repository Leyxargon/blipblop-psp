#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <zlib.h>

namespace PspTexture {
inline bool unpackRows(const unsigned char* compressed, unsigned length, void* pixels,
                       int pitch, int rowBytes, int rows) {
    if (rowBytes <= 0 || rows <= 0 || pitch < rowBytes) return false;

    z_stream stream{};
    stream.next_in = const_cast<Bytef*>(compressed);
    stream.avail_in = length;
    if (inflateInit(&stream) != Z_OK) return false;
    int result = Z_OK;
    auto* row = static_cast<Bytef*>(pixels);
    for (int y = 0; y < rows && result == Z_OK; ++y, row += pitch) {
        stream.next_out = row;
        stream.avail_out = rowBytes;
        result = inflate(&stream, Z_NO_FLUSH);
        if (stream.avail_out || (result == Z_STREAM_END && y + 1 != rows)) {
            result = Z_DATA_ERROR;
            break;
        }
    }
    if (result == Z_OK) {
        // Consume the checksum even when the last row fills the output exactly.
        Bytef extra = 0;
        stream.next_out = &extra;
        stream.avail_out = 1;
        result = inflate(&stream, Z_FINISH);
        if (stream.avail_out != 1) result = Z_DATA_ERROR;
    }
    const bool decoded = result == Z_STREAM_END &&
        stream.total_out == static_cast<unsigned long>(rowBytes) * rows;
    inflateEnd(&stream);
    return decoded;
}

namespace Detail {
template<class Refill>
bool inflateRows(z_stream& stream, void* pixels, int pitch, int rowBytes, int rows, Refill refill) {
    if (rowBytes <= 0 || rows <= 0 || pitch < rowBytes) return false;
    if (inflateInit(&stream) != Z_OK) return false;
    int result = Z_OK;
    const auto inflateOutput = [&] {
        while (stream.avail_out && result == Z_OK) {
            if (!stream.avail_in) refill(stream);
            result = inflate(&stream, Z_NO_FLUSH);
        }
    };
    auto* row = static_cast<Bytef*>(pixels);
    for (int y = 0; y < rows && result == Z_OK; ++y, row += pitch) {
        stream.next_out = row;
        stream.avail_out = rowBytes;
        inflateOutput();
        if (stream.avail_out || (result == Z_STREAM_END && y + 1 != rows)) {
            result = Z_DATA_ERROR;
            break;
        }
    }
    if (result == Z_OK) {
        // Consume the checksum even when the last row fills the output exactly.
        Bytef extra = 0;
        stream.next_out = &extra;
        stream.avail_out = 1;
        inflateOutput();
        if (stream.avail_out != 1) result = Z_DATA_ERROR;
    }
    const bool decoded = result == Z_STREAM_END &&
        stream.total_out == static_cast<unsigned long>(rowBytes) * rows;
    inflateEnd(&stream);
    return decoded;
}
} // namespace Detail

inline bool unpackFileRows(std::FILE* file, unsigned length, void* pixels, int pitch, int rowBytes, int rows) {
    std::array<Bytef, 4096> input;
    z_stream stream{};
    const auto refill = [&](z_stream& z) {
        const unsigned count = std::min<unsigned>(length, input.size());
        if (!count) return;
        const unsigned read = std::fread(input.data(), 1, count, file);
        length -= read;
        z.next_in = input.data();
        z.avail_in = read;
    };
    return Detail::inflateRows(stream, pixels, pitch, rowBytes, rows, refill) &&
        !length && !stream.avail_in && std::fgetc(file) == EOF && !std::ferror(file);
}
}
