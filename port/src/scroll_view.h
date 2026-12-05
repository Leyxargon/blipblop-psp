#pragma once

#include <SDL2/SDL_rect.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>

namespace PspScrollView {

inline constexpr int width = 480;
inline constexpr int height = 272;
inline constexpr int tile = 16;
inline constexpr int columns = width / tile;
inline constexpr int rows = height / tile;
inline constexpr SDL_Rect screen{0, 0, width, height};
static_assert(width % tile == 0 && height % tile == 0 && columns + 1 < 32);

struct TileRect {
    std::uint8_t left, top, right, bottom;

    operator SDL_Rect() const {
        return {left * tile, top * tile, (right - left) * tile, (bottom - top) * tile};
    }
};

enum class PlanKind : std::uint8_t { Exact, Bands, Box, FullArea, FullCost, FullBudget };

struct Repair {
    std::array<TileRect, rows> rectangles{};
    unsigned count = 0;
    unsigned pixels = 0;
    unsigned dirtyTiles = 0;
    unsigned oldRectangles = 0;
    unsigned exactRectangles = 0;
    unsigned candidates = 0;
    unsigned comparisons = 0;
    unsigned merges = 0;
    PlanKind kind = PlanKind::Exact;
    bool budgetExhausted = false;
};

namespace Detail {

inline constexpr unsigned oldLimit = 8;
inline constexpr unsigned maxSpans = 18;
inline constexpr unsigned areaLimit = rows * columns * 3 / 4;

// The weights are in equivalent pixels. Keep a margin for planning and
// differences in transfer cost across stride, alignment and cache state.
inline constexpr unsigned callCost = 1024;
inline constexpr unsigned rowCost = 8;

inline TileRect rectangle(int left, int top, int right, int bottom) {
    return {static_cast<std::uint8_t>(left), static_cast<std::uint8_t>(top),
            static_cast<std::uint8_t>(right), static_cast<std::uint8_t>(bottom)};
}

inline TileRect join(TileRect a, TileRect b) {
    return {std::min(a.left, b.left), std::min(a.top, b.top),
            std::max(a.right, b.right), std::max(a.bottom, b.bottom)};
}

inline unsigned area(TileRect rect) {
    return (rect.right - rect.left) * (rect.bottom - rect.top) * tile * tile;
}

inline unsigned spanCount(TileRect rect, int seam) {
    return 1u + (rect.left * tile < seam && seam < rect.right * tile);
}

inline unsigned cost(TileRect rect, int seam) {
    return area(rect) + spanCount(rect, seam) * (callCost + rowCost * (rect.bottom - rect.top) * tile);
}

inline std::uint32_t runBits(int left, int right) {
    return ((1u << (right - left)) - 1u) << left;
}

struct Candidate {
    std::array<TileRect, rows> rectangles{};
    unsigned count = 0;
    unsigned pixels = 0;
    unsigned spans = 0;
    unsigned cost = 0;
    unsigned merges = 0;

    bool append(TileRect rect, int seam) {
        if (count == rectangles.size()) return false;
        rectangles[count++] = rect;
        pixels += area(rect);
        spans += spanCount(rect, seam);
        cost += Detail::cost(rect, seam);
        return spans <= maxSpans;
    }
};

struct Bands {
    Candidate plan;
    TileRect pending{};
    int seam;

    bool add(TileRect rect, unsigned& comparisons) {
        if (pending.right) {
            ++comparisons;
            const auto merged = join(pending, rect);
            if (cost(merged, seam) < cost(pending, seam) + cost(rect, seam)) {
                pending = merged;
                ++plan.merges;
                return true;
            }
            if (!plan.append(pending, seam)) return false;
        }
        pending = rect;
        return true;
    }

    bool finish() { return plan.append(pending, seam); }
};

} // namespace Detail

class Damage {
public:
    // Mark whole tiles so many small writes need only a few masks.
    void mark(SDL_Rect rect) {
        const int left = std::max(0, rect.x);
        const int top = std::max(0, rect.y);
        const int right = std::min(width, rect.x + rect.w);
        const int bottom = std::min(height, rect.y + rect.h);
        if (left >= right || top >= bottom) return;
        const auto mask = Detail::runBits(left / tile, (right + tile - 1) / tile);
        for (int row = top / tile; row <= (bottom - 1) / tile; ++row)
            rows_[row] |= mask;
    }

    Repair plan(int ringWidth = width, int originX = 0) const {
        Repair repair;
        for (int row = 0; row < rows;) {
            const auto bits = rows_[row];
            int end = row + 1;
            while (end < rows && rows_[end] == bits) ++end;
            for (auto remaining = bits; remaining;) {
                if (repair.count == Detail::oldLimit) return aggregate(ringWidth - originX);
                const int left = std::countr_zero(remaining);
                const int right = left + std::countr_one(remaining >> left);
                const auto rect = Detail::rectangle(left, row, right, end);
                repair.rectangles[repair.count++] = rect;
                repair.pixels += Detail::area(rect);
                remaining &= ~Detail::runBits(left, right);
            }
            row = end;
        }
        repair.dirtyTiles = repair.pixels / (tile * tile);
        repair.oldRectangles = repair.exactRectangles = repair.count;
        if (repair.dirtyTiles > Detail::areaLimit) selectFull(repair, PlanKind::FullArea);
        return repair;
    }

    // Bring the damage of the prior screen into the newly biased viewport.
    // A sub-tile displacement can make one damaged tile cover two new tiles.
    Damage biased(int dx) const {
        Damage result;
        constexpr auto visible = (std::uint32_t(1) << columns) - 1;
        const int distance = dx < 0 ? -dx : dx;
        const int tiles = distance / tile;
        const bool partial = distance % tile != 0;
        const auto exposed = dx > 0 ? visible & ~((std::uint32_t(1) << (columns - tiles - partial)) - 1)
                                   : (std::uint32_t(1) << (tiles + partial)) - 1;
        for (int y = 0; y < rows; ++y) {
            const auto bits = rows_[y];
            const auto shifted = dx > 0 ? (bits >> tiles) | (partial ? bits >> (tiles + 1) : 0u)
                                        : (bits << tiles) | (partial ? bits << (tiles + 1) : 0u);
            result.rows_[y] = (shifted | exposed) & visible;
        }
        return result;
    }

    static Repair full() {
        Repair repair;
        selectFull(repair, PlanKind::FullCost);
        return repair;
    }

private:
    std::array<std::uint32_t, rows> rows_{};

    static void selectFull(Repair& repair, PlanKind kind) {
        repair.rectangles[0] = Detail::rectangle(0, 0, columns, rows);
        repair.count = 1;
        repair.pixels = width * height;
        repair.kind = kind;
    }

    // Extend an identical horizontal run even when other parts of two rows differ.
    bool exact(Detail::Candidate& plan, int seam) const {
        auto pending = rows_;
        for (int y = 0; y < rows; ++y) {
            while (pending[y]) {
                const int left = std::countr_zero(pending[y]);
                const int right = left + std::countr_one(pending[y] >> left);
                const auto bits = Detail::runBits(left, right);
                const auto runAndEdges = bits | (1u << right) | (left ? 1u << (left - 1) : 0);
                int end = y + 1;
                while (end < rows && (rows_[end] & runAndEdges) == bits) {
                    pending[end] &= ~bits;
                    ++end;
                }
                if (!plan.append(Detail::rectangle(left, y, right, end), seam)) return false;
                pending[y] &= ~bits;
            }
        }
        return true;
    }

    static void consider(Repair& result, unsigned& limit, const Detail::Candidate& candidate,
                         bool complete, PlanKind kind) {
        if (!complete) {
            result.budgetExhausted = true;
            return;
        }
        ++result.candidates;
        if (candidate.cost >= limit) return;
        result.rectangles = candidate.rectangles;
        result.count = candidate.count;
        result.pixels = candidate.pixels;
        result.merges = candidate.merges;
        result.kind = kind;
        limit = candidate.cost;
    }

    [[gnu::noinline]] Repair aggregate(int seam) const {
        Repair result;
        std::uint32_t activeColumns = 0, previous = 0;
        for (auto bits : rows_) {
            activeColumns |= bits;
            result.dirtyTiles += std::popcount(bits);
            if (bits != previous) result.oldRectangles += std::popcount(bits & ~(bits << 1));
            previous = bits;
        }
        if (result.dirtyTiles > Detail::areaLimit) {
            selectFull(result, PlanKind::FullArea);
            return result;
        }
        selectFull(result, PlanKind::FullCost);
        unsigned limit = Detail::cost(result.rectangles[0], seam) * 7 / 8;

        Detail::Candidate candidate;
        const bool exactComplete = exact(candidate, seam);
        if (exactComplete) result.exactRectangles = candidate.count;
        consider(result, limit, candidate, exactComplete, PlanKind::Exact);
        // An exact plan close to the area floor leaves little room for a better plan.
        if (exactComplete && result.kind == PlanKind::Exact &&
            limit <= result.pixels + 2048) return result;

        Detail::Bands horizontal{{}, {}, seam};
        TileRect box{};
        bool horizontalComplete = true;
        for (int y = 0; y < rows; ++y) {
            const auto bits = rows_[y];
            if (!bits) continue;
            const auto strip = Detail::rectangle(std::countr_zero(bits), y, std::bit_width(bits), y + 1);
            box = box.right ? Detail::join(box, strip) : strip;
            if (horizontalComplete) horizontalComplete = horizontal.add(strip, result.comparisons);
        }
        if (horizontalComplete) horizontalComplete = horizontal.finish();
        consider(result, limit, horizontal.plan, horizontalComplete, PlanKind::Bands);

        std::array<std::uint8_t, columns> top{}, bottom{};
        auto unassigned = activeColumns;
        for (int y = 0; y < rows && unassigned; ++y) {
            const auto hits = rows_[y] & unassigned;
            for (auto bits = hits; bits; bits &= bits - 1)
                top[std::countr_zero(bits)] = y;
            unassigned &= ~hits;
        }
        unassigned = activeColumns;
        for (int y = rows - 1; y >= 0 && unassigned; --y) {
            const auto hits = rows_[y] & unassigned;
            for (auto bits = hits; bits; bits &= bits - 1)
                bottom[std::countr_zero(bits)] = y + 1;
            unassigned &= ~hits;
        }
        Detail::Bands vertical{{}, {}, seam};
        bool verticalComplete = true;
        for (auto bits = activeColumns; bits && verticalComplete; bits &= bits - 1) {
            const int x = std::countr_zero(bits);
            verticalComplete = vertical.add(Detail::rectangle(x, top[x], x + 1, bottom[x]),
                                            result.comparisons);
        }
        if (verticalComplete) verticalComplete = vertical.finish();
        consider(result, limit, vertical.plan, verticalComplete, PlanKind::Bands);

        Detail::Candidate bounding;
        const bool boxComplete = bounding.append(box, seam);
        consider(result, limit, bounding, boxComplete, PlanKind::Box);
        if (result.kind == PlanKind::FullCost && !exactComplete && !horizontalComplete && !verticalComplete)
            result.kind = PlanKind::FullBudget;
        return result;
    }
};

// The SDL source is the same circular surface used for the old full copy.
template<class Copy>
void spans(int ringWidth, int x, int y, SDL_Rect region, Copy&& copy) {
    int sourceX = x + region.x;
    if (sourceX >= ringWidth) sourceX -= ringWidth;
    const int first = std::min(region.w, ringWidth - sourceX);
    copy(region.x, region.y, SDL_Rect{sourceX, y + region.y, first, region.h});
    if (first < region.w)
        copy(region.x + first, region.y, SDL_Rect{0, y + region.y, region.w - first, region.h});
}

} // namespace PspScrollView
