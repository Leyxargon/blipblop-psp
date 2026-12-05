#pragma once

#include <array>

struct SDL_Surface;

struct WaterRowsWork {
    unsigned logicalBands = 0;
    unsigned visibleBands = 0;
    unsigned mergedBands = 0;
    unsigned rows = 0;
    unsigned opaqueRows = 0;
    unsigned zeroShiftRows = 0;
    unsigned skippedRows = 0;
    unsigned pixels = 0;
    unsigned destinationReads = 0;
    unsigned copiedPixels = 0;
    unsigned blendedPixels = 0;
    unsigned clearedPixels = 0;
};

namespace PspWater {

constexpr int logicalBands = 240;
constexpr int maxShift = 5;

struct Columns {
    int input, output, count, edge, edgeWidth;
    bool operator==(const Columns&) const = default;
};

struct Span {
    int firstRow, lastRow, columns;
};

struct Plan {
    std::array<Columns, 2 * maxShift + 1> columns;
    std::array<Span, logicalBands> spans;
    unsigned count;
    unsigned visibleBands;
};

Plan makePlan(int width, int height, int phase);

}  // namespace PspWater

// Applies the world-layer effect to the unlocked full-viewport ABGR8888 frame.
void drawWaterRows(SDL_Surface& frame, int phase);
