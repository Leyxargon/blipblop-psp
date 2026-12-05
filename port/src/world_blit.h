#pragma once

#include <SDL2/SDL.h>

#include <cstdint>

namespace PspWorldBlit {

// The Allegrex SDL2 renderer uses the generic scaled source-over path when a
// destination fits, and scales to an intermediate surface before rendering a
// clipped destination. Their integer rounding rules are different.
template<bool clipped>
std::uint32_t blend(std::uint32_t source, std::uint32_t destination, unsigned alpha) {
    const unsigned inverse = 255 - alpha;
    if constexpr (clipped) {
        const auto pair = [&](std::uint32_t mask) {
            return (((source & mask) * alpha + (destination & mask) * (inverse + 1)) >> 8) & mask;
        };
        return pair(0x00ff00ff) | pair(0x0000ff00) | ((alpha + (((destination >> 24) * inverse) >> 8)) << 24);
    } else {
        const auto channel = [&](unsigned shift) {
            const unsigned s = (source >> shift) & 255;
            const unsigned d = (destination >> shift) & 255;
            return (s * alpha / 255 + d * inverse / 255) << shift;
        };
        return channel(0) | channel(8) | channel(16) | ((alpha + (destination >> 24) * inverse / 255) << 24);
    }
}

template<bool clipped>
void write(std::uint32_t source, std::uint32_t& destination) {
    const auto alpha = source >> 24;
    if (alpha == 255) destination = source;
    else if (alpha) destination = blend<clipped>(source, destination, alpha);
}

template<bool clipped, bool unitScale = false, bool binaryAlpha = false>
void paint(const SDL_Surface& source, SDL_Surface& frame,
           SDL_Rect input, SDL_Rect output, SDL_Rect visible) {
    using Pixel = std::uint32_t;
    const unsigned stepX = unitScale ? 65536 : (static_cast<unsigned>(input.w) << 16) / output.w;
    const unsigned stepY = unitScale ? 65536 : (static_cast<unsigned>(input.h) << 16) / output.h;
    const unsigned firstX = stepX / 2 + (visible.x - output.x) * stepX;
    unsigned sourceY = stepY / 2 + (visible.y - output.y) * stepY;

    const auto* image = static_cast<const Uint8*>(source.pixels) + input.y * source.pitch + input.x * sizeof(Pixel);
    auto* screen = static_cast<Uint8*>(frame.pixels) + visible.y * frame.pitch + visible.x * sizeof(Pixel);
    for (int y = 0; y < visible.h; ++y, sourceY += stepY) {
        const auto* src = reinterpret_cast<const Pixel*>(image + (sourceY >> 16) * source.pitch);
        auto* dst = reinterpret_cast<Pixel*>(screen + y * frame.pitch);
        if constexpr (binaryAlpha) {
            src += firstX >> 16;
            for (int x = 0; x < visible.w; ++x) {
                const auto pixel = src[x];
                if (pixel >> 24) dst[x] = pixel;
            }
            continue;
        }
        unsigned x = firstX;
        int column = 0;
        for (; column + 3 < visible.w; column += 4, x += 4 * stepX) {
            const Pixel a = src[x >> 16], b = src[(x + stepX) >> 16];
            const Pixel c = src[(x + 2 * stepX) >> 16], d = src[(x + 3 * stepX) >> 16];
            constexpr Pixel alphaMask = 0xff000000u;
            if (((a & b & c & d) & alphaMask) == alphaMask) {
                dst[column] = a;
                dst[column + 1] = b;
                dst[column + 2] = c;
                dst[column + 3] = d;
            } else if ((a | b | c | d) & alphaMask) {
                write<clipped>(a, dst[column]);
                write<clipped>(b, dst[column + 1]);
                write<clipped>(c, dst[column + 2]);
                write<clipped>(d, dst[column + 3]);
            }
        }
        for (; column < visible.w; ++column, x += stepX)
            write<clipped>(src[x >> 16], dst[column]);
    }
}

} // namespace PspWorldBlit
