#include "water_rows.h"

#include <SDL2/SDL.h>

#include <algorithm>
#include <array>
#include <cstring>

#include "native_view.h"
#include "perf.h"
#include "water_offsets.h"

namespace {

using namespace PspWater;
constexpr int logicalWidth = 640;
static_assert(*std::max_element(waterOffsets.begin(), waterOffsets.end()) == maxShift);
static_assert(*std::min_element(waterOffsets.begin(), waterOffsets.end()) >= -maxShift);
constexpr Uint32 alphaMask = 0xff000000u;

Columns mapColumns(int shift, int frameWidth) {
    const int distance = shift < 0 ? -shift : shift;
    const auto source = PspView::map({std::max(-shift, 0), 0, logicalWidth - distance, 0});
    const auto destination = PspView::map({std::max(shift, 0), 0, logicalWidth - distance, 0});
    const auto edge = PspView::map({shift < 0 ? logicalWidth + shift : 0, 0, distance, 0});
    const int left = std::max(0, source.x);
    const int right = std::min(frameWidth, source.x + source.w);
    const int outputX = destination.x + left - source.x;
    const int skip = std::max(-outputX, 0);
    const int output = outputX + skip;
    return {left + skip, output, std::max(0, std::min(right - left - skip, frameWidth - output)),
            std::max(0, edge.x), std::max(0, std::min(frameWidth, edge.x + edge.w) - std::max(0, edge.x))};
}

// A two-row band at 3/4 scale ends on alternating 2- and 1-row intervals.
// The tie rounds up just like PspView::worldEdge() for nonnegative logical Y.
constexpr int bandEdge(int band) { return (3 * band + 1) / 2; }

}  // namespace

PspWater::Plan PspWater::makePlan(int width, int height, int phase) {
    Plan result;
    for (int shift = -maxShift; shift <= maxShift; ++shift)
        result.columns[shift + maxShift] = mapColumns(shift, width);

    const int top = PspView::worldEdge(PspView::cameraTop());
    const int firstBand = 2 * top / 3;
    const int phaseCount = static_cast<int>(waterOffsets.size());
    int wave = (phase + firstBand + 1) % phaseCount;
    unsigned count = 0;
    int band = firstBand;
    for (; band < logicalBands && bandEdge(band) - top < height; ++band) {
        const int index = waterOffsets[wave] + maxShift;
        const int lastRow = std::min(height, bandEdge(band + 1) - top);
        if (count && result.columns[result.spans[count - 1].columns] == result.columns[index]) {
            result.spans[count - 1].lastRow = lastRow;
        } else {
            result.spans[count++] = {std::max(0, bandEdge(band) - top), lastRow, index};
        }
        if (++wave == phaseCount) wave = 0;
    }
    result.count = count;
    result.visibleBands = band - firstBand;
    return result;
}

namespace {

// SDL 2.32.10's scalar 32-bit source-over path rounds the packed RGB
// components with a denominator of 256 and uses (255 - alpha) for destination alpha.
Uint32 blend(Uint32 source, Uint32 destination, Uint32 alpha) {
    constexpr Uint32 redBlue = 0x00ff00ffu;
    constexpr Uint32 green = 0x0000ff00u;
    const Uint32 inverse = 256 - alpha;
    const auto color = [&](Uint32 mask) {
        return ((((source & mask) * alpha + (destination & mask) * inverse) >> 8) & mask);
    };
    const Uint32 coverage = alpha + (((destination >> 24) * (inverse - 1)) >> 8);
    return color(redBlue) | color(green) | (coverage << 24);
}

template<bool sample, bool stationary>
void writePixel(Uint32& output, Uint32 input, WaterRowsWork& work, bool& opaque, bool& wrote) {
    const Uint32 alpha = input >> 24;
    if (alpha == 255) {
        if constexpr (!stationary) {
            output = input;
            if constexpr (sample) {
                ++work.copiedPixels;
                wrote = true;
            }
        }
    } else {
        if constexpr (sample) opaque = false;
        if (alpha) {
            if constexpr (stationary) {
                const Uint32 coverage = alpha + ((alpha * (255 - alpha)) >> 8);
                output = (input & ~alphaMask) | (coverage << 24);
            } else {
                output = blend(input, output, alpha);
                if constexpr (sample) ++work.destinationReads;
            }
            if constexpr (sample) {
                ++work.blendedPixels;
                wrote = true;
            }
        }
    }
}

// Traverse like memmove. Read the entire group before the first write, so both
// RGB inputs and the original destination alpha survive overlapping spans.
template<int step, bool sample, bool stationary = false>
void shiftRow(const Uint32* input, Uint32* output, int count, WaterRowsWork& work) {
    bool opaque = true;
    bool wrote = false;
    int i = 0;
    for (; i + 7 < count; i += 8) {
        const int x = step * i;
        const Uint32 a = input[x], b = input[x + step], c = input[x + 2 * step], d = input[x + 3 * step];
        const Uint32 e = input[x + 4 * step], f = input[x + 5 * step], g = input[x + 6 * step], h = input[x + 7 * step];
        if (((a & b & c & d & e & f & g & h) & alphaMask) == alphaMask) {
            if constexpr (!stationary) {
                output[x] = a;
                output[x + step] = b;
                output[x + 2 * step] = c;
                output[x + 3 * step] = d;
                output[x + 4 * step] = e;
                output[x + 5 * step] = f;
                output[x + 6 * step] = g;
                output[x + 7 * step] = h;
                if constexpr (sample) {
                    work.copiedPixels += 8;
                    wrote = true;
                }
            }
        } else {
            writePixel<sample, stationary>(output[x], a, work, opaque, wrote);
            writePixel<sample, stationary>(output[x + step], b, work, opaque, wrote);
            writePixel<sample, stationary>(output[x + 2 * step], c, work, opaque, wrote);
            writePixel<sample, stationary>(output[x + 3 * step], d, work, opaque, wrote);
            writePixel<sample, stationary>(output[x + 4 * step], e, work, opaque, wrote);
            writePixel<sample, stationary>(output[x + 5 * step], f, work, opaque, wrote);
            writePixel<sample, stationary>(output[x + 6 * step], g, work, opaque, wrote);
            writePixel<sample, stationary>(output[x + 7 * step], h, work, opaque, wrote);
        }
    }
    for (; i + 3 < count; i += 4) {
        const int x = step * i;
        const Uint32 a = input[x], b = input[x + step], c = input[x + 2 * step], d = input[x + 3 * step];
        if (((a & b & c & d) & alphaMask) == alphaMask) {
            if constexpr (!stationary) {
                output[x] = a;
                output[x + step] = b;
                output[x + 2 * step] = c;
                output[x + 3 * step] = d;
                if constexpr (sample) {
                    work.copiedPixels += 4;
                    wrote = true;
                }
            }
        } else {
            writePixel<sample, stationary>(output[x], a, work, opaque, wrote);
            writePixel<sample, stationary>(output[x + step], b, work, opaque, wrote);
            writePixel<sample, stationary>(output[x + 2 * step], c, work, opaque, wrote);
            writePixel<sample, stationary>(output[x + 3 * step], d, work, opaque, wrote);
        }
    }
    for (; i < count; ++i)
        writePixel<sample, stationary>(output[step * i], input[step * i], work, opaque, wrote);

    if constexpr (sample) {
        work.opaqueRows += opaque;
        work.skippedRows += !wrote;
    }
}

template<bool sample>
void paint(SDL_Surface& frame, const PspWater::Plan& plan, WaterRowsWork& work) {
    auto* const pixels = static_cast<Uint8*>(frame.pixels);
    for (unsigned i = 0; i < plan.count; ++i) {
        const auto [first, last, index] = plan.spans[i];
        const auto& c = plan.columns[index];
        if (!c.count) continue;
        if constexpr (sample) {
            work.rows += last - first;
            work.zeroShiftRows += c.input == c.output ? last - first : 0;
            work.pixels += c.count * (last - first);
        }
        for (int y = first; y < last; ++y) {
            auto* row = reinterpret_cast<Uint32*>(pixels + y * frame.pitch);
            auto* input = row + c.input;
            auto* output = row + c.output;
            if (c.input < c.output) {
                shiftRow<-1, sample>(input + c.count - 1, output + c.count - 1, c.count, work);
            } else if (c.input == c.output) {
                shiftRow<1, sample, true>(input, output, c.count, work);
            } else {
                shiftRow<1, sample>(input, output, c.count, work);
            }
        }
    }
}

}  // namespace

void drawWaterRows(SDL_Surface& frame, int phase) {
    WaterRowsWork work;
    const bool sample = PspPerf::sampleWaterRows();
    auto started = sample ? PspPerf::now() : 0;
    const auto plan = PspWater::makePlan(frame.w, frame.h, phase);
    work.logicalBands = PspWater::logicalBands;
    work.visibleBands = plan.visibleBands;
    work.mergedBands = plan.visibleBands - plan.count;
    if (sample) {
        PspPerf::record(PspPerf::Phase::WaterGeometry, started);
        started = PspPerf::now();
        paint<true>(frame, plan, work);
        PspPerf::record(PspPerf::Phase::WaterPixels, started);
        started = PspPerf::now();
    } else {
        paint<false>(frame, plan, work);
    }

    // Edges are cleared after processing the source on each line. Lines never
    // sample their neighbours, so all edge writes can share a single timer.
    auto* pixels = static_cast<Uint8*>(frame.pixels);
    for (unsigned i = 0; i < plan.count; ++i) {
        const auto [first, last, index] = plan.spans[i];
        const auto& c = plan.columns[index];
        if (!c.edgeWidth) continue;
        if (sample) work.clearedPixels += c.edgeWidth * (last - first);
        for (int y = first; y < last; ++y)
            std::memset(pixels + y * frame.pitch + c.edge * sizeof(Uint32), 0, c.edgeWidth * sizeof(Uint32));
    }
    if (sample) {
        PspPerf::record(PspPerf::Phase::WaterEdges, started);
        PspPerf::waterRows(work);
    }
}
