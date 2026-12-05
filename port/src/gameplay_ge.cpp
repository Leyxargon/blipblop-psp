#include "gameplay_ge.h"

#include <pspgu.h>
#include <psputils.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include "core/debug.h"
#include "engine/graphics.h"
#include "ge_profile.h"
#include "native_view.h"
#include "perf.h"
#include "rotated_sprite.h"
#include "world_profile.h"
#include "water_rows.h"

namespace PspGameplayGe {
namespace {

namespace profile = PspGeProfile;

constexpr SDL_Rect screen{0, 0, 480, 272};
constexpr int maxPageSize = 512;
constexpr int cellWidth = 8;
constexpr int cellHeight = 2;
constexpr int maxSprites = 1024;
constexpr int atlasEntries = 1024;
constexpr unsigned bucketCount = 2048;
constexpr int vertexType = GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D;

struct Vertex {
    std::uint16_t u, v;
    std::int16_t x, y, z;
};
static_assert(sizeof(Vertex) == 10);

using Row = std::uint64_t;
using Rows = std::array<Row, maxPageSize / cellHeight>;
static_assert(maxPageSize / cellWidth == sizeof(Row) * 8);

struct Page {
    int width, height;
    std::uint32_t* pixels = nullptr;
    Rows occupied{};
    Rows pinned{};
    Rows recent{};
    std::uint16_t* owners = nullptr;
    unsigned usedCells = 0, payload = 0;
    int dirtyTop = maxPageSize, dirtyBottom = 0;
};

struct Entry {
    std::uint32_t identity = 0;
    std::uint32_t lastFrame;
    SDL_Rect source, sampling;
    std::uint32_t hash;
    std::int16_t width, height;
    std::uint16_t bucket, next;
    std::uint8_t page, column, row;
    bool linear;
};

struct Sprite {
    std::uint16_t firstVertex;
    std::uint8_t page;
    bool blend, triangles, linear;

    Sprite() = default;
    Sprite(std::uint8_t pageIndex, int first, SDL_BlendMode mode, bool rotated, bool filtered = false)
        : firstVertex(static_cast<std::uint16_t>(first)), page(pageIndex),
          blend(mode == SDL_BLENDMODE_BLEND), triangles(rotated), linear(filtered) {}
};
static_assert(maxSprites * 6 <= UINT16_MAX);

SDL_Renderer* renderer = nullptr;
int framebufferBytes = 0;
constexpr int waterPitch = 512;
constexpr int waterBlockRows = 32;
constexpr unsigned waterScratchBytes = waterPitch * waterBlockRows * sizeof(std::uint32_t);
std::uint8_t* edramBase = nullptr;
std::uint8_t* waterScratch = nullptr;
bool guReady = false;
bool enabled = true;
bool capturing = false;
std::uint32_t nextIdentity = 0;
std::uint32_t frameNumber = 0, captureNumber = 0;

// 896 KiB in total. The tall page accommodates narrow foregrounds such as the pipe in Lem.
std::array<Page, 3> pages{{{128, 256}, {128, 512}, {512, 256}}};
constexpr int atlasPixels = 128 * 256 + 128 * 512 + 512 * 256;
std::array<std::uint16_t, atlasPixels / (cellWidth * cellHeight)> ownerCells{};
struct Evicted { std::uint32_t hash, frame; };
std::array<Evicted, 512> history{};
std::array<Entry, atlasEntries> entries;
std::array<std::uint16_t, bucketCount> buckets;
std::array<std::uint16_t, atlasEntries> freeSlots;
int freeCount = 0;

std::array<Sprite, maxSprites> sprites;
alignas(64) std::array<Vertex, maxSprites * 6> vertices;
// The largest batch setup uses at most 16 words (texture, blend, vertices and PRIM).
alignas(64) std::array<std::uint32_t, 16 * maxSprites + 1024> commands;
int count = 0, vertexCount = 0;
unsigned uploads = 0, uploadBytes = 0, batches = 0, rotated = 0, spritesDrawn = 0;

bool canFit(const Page& page, int width, int height) {
    return width <= page.width && height <= page.height;
}

int columnsFor(int width) { return (width + cellWidth - 1) / cellWidth; }
int rowsFor(int height) { return (height + cellHeight - 1) / cellHeight; }

Row cellMask(int column, int columns) {
    return (~Row{0} >> (64 - columns)) << column;
}

void mark(Rows& rows, int column, int row, int width, int height, bool inUse) {
    const Row mask = cellMask(column, columnsFor(width));
    for (int y = row; y < row + rowsFor(height); ++y) {
        if (inUse) rows[y] |= mask;
        else rows[y] &= ~mask;
    }
}

void touch(Entry& entry) {
    if (entry.lastFrame == frameNumber) return;
    entry.lastFrame = frameNumber;
    mark(pages[entry.page].pinned, entry.column, entry.row, entry.width, entry.height, true);
}

void markOwners(const Entry& entry, std::uint16_t owner) {
    auto& page = pages[entry.page];
    const int stride = page.width / cellWidth;
    const int columns = columnsFor(entry.width);
    const int rows = rowsFor(entry.height);
    for (int y = entry.row; y < entry.row + rows; ++y)
        std::fill_n(page.owners + y * stride + entry.column, columns, owner);
    if (owner) {
        page.usedCells += columns * rows;
        page.payload += entry.width * entry.height * 4;
    } else {
        page.usedCells -= columns * rows;
        page.payload -= entry.width * entry.height * 4;
    }
}

void evict(std::uint16_t slot) {
    auto& entry = entries[slot - 1];
    auto* link = &buckets[entry.bucket];
    while (*link != slot) link = &entries[*link - 1].next;
    *link = entry.next;
    mark(pages[entry.page].occupied, entry.column, entry.row, entry.width, entry.height, false);
    mark(pages[entry.page].recent, entry.column, entry.row, entry.width, entry.height, false);
    markOwners(entry, 0);
    history[entry.hash % history.size()] = {entry.hash, captureNumber};
    entry.identity = 0;
    freeSlots[freeCount++] = slot;
    PspPerf::geEviction();
    if constexpr (PSP_LOGGING) ++profile::stats.eviction;
}

struct Placement {
    int page = -1, column = 0, row = 0;
};

int firstRun(Row free, int columns) {
    // Intersect the shifted masks for runs of powers of two, then join them.
    for (int run = 1; run < columns && free; run *= 2)
        free &= free >> std::min(run, columns - run);
    return std::countr_zero(free);
}

enum class Reuse { Free, Cold, Unpinned };

Placement findSpace(int width, int height, Reuse reuse) {
    profile::Scope timer(profile::Space);
    if constexpr (PSP_LOGGING) {
        if (reuse == Reuse::Free) ++profile::stats.free;
    else if (reuse == Reuse::Cold) ++profile::stats.cold;
    else ++profile::stats.unpinned;
    }
    const int columns = columnsFor(width), rows = rowsFor(height);
    for (unsigned index = 0; index < pages.size(); ++index) {
        const auto& page = pages[index];
        if (!canFit(page, width, height)) continue;
        const int stride = page.width / cellWidth;
        const int capacity = stride * (page.height / cellHeight);
        if (reuse == Reuse::Free && capacity - static_cast<int>(page.usedCells) < rows * columns) continue;
        const Row usable = cellMask(0, stride);
        for (int y = 0; y + rows <= page.height / cellHeight; ++y) {
            Row free = usable;
            int column = 64;
            for (int bottom = y; bottom < y + rows; ++bottom) {
                const Row occupied = reuse == Reuse::Free ? page.occupied[bottom] :
                    page.pinned[bottom] | (reuse == Reuse::Cold ? page.recent[bottom] : 0);
                const Row next = free & ~occupied;
                if (bottom == y || next != free) column = firstRun(next, columns);
                if (column == 64) {
                    // If this row alone cannot fit, every window that still
                    // includes it also fails, independently of the other rows.
                    if (firstRun(usable & ~occupied, columns) == 64) y = bottom;
                    break;
                }
                free = next;
            }
            if (column != 64) return {static_cast<int>(index), column, y};
        }
        if (PSP_LOGGING && reuse == Reuse::Free) ++profile::stats.fragmented;
    }
    return {};
}

void reclaim(const Placement& place, int width, int height) {
    profile::Scope timer(profile::Reclaim);
    if constexpr (PSP_LOGGING) ++profile::stats.reclaim;
    const auto& page = pages[place.page];
    const int stride = page.width / cellWidth;
    const int right = place.column + columnsFor(width), bottom = place.row + rowsFor(height);
    for (int y = place.row; y < bottom; ++y) {
        for (int x = place.column; x < right; ++x) {
            const auto owner = page.owners[y * stride + x];
            if (!owner) continue;
            if (entries[owner - 1].lastFrame == frameNumber)
                throw std::runtime_error("PSP GE reclamation overlaps a pinned texture");
            evict(owner);
        }
    }
}

void upload(Page& page, const Entry& entry, const SDL_Surface& pixels) {
    const auto& source = entry.source;
    const auto& sampling = entry.sampling;
    const int width = entry.width, height = entry.height;
    const bool direct = source.w == sampling.w && source.h == sampling.h;
    profile::Scope timer(direct ? profile::Copy : profile::Resize);
    const int x = entry.column * cellWidth, y = entry.row * cellHeight;
    const auto* origin = static_cast<const std::uint8_t*>(pixels.pixels) + source.y * pixels.pitch + source.x * 4;
    auto* output = page.pixels + y * page.width + x;
    if (entry.linear) {
        // Replicate edge texels so filtering cannot sample another atlas entry.
        for (int row = 0; row < height; ++row) {
            const auto* input = reinterpret_cast<const std::uint32_t*>(
                origin + std::clamp(row - 1, 0, source.h - 1) * pixels.pitch);
            auto* dst = output + row * page.width;
            dst[0] = input[0];
            std::memcpy(dst + 1, input, source.w * sizeof(std::uint32_t));
            dst[width - 1] = input[source.w - 1];
        }
    } else if (direct) {
        origin += sampling.y * pixels.pitch + sampling.x * 4;
        for (int row = 0; row < height; ++row)
            std::memcpy(output + row * page.width, origin + row * pixels.pitch, width * sizeof(std::uint32_t));
    } else {
        // Nearest-neighbor with the same 16.16 sampling as the software copy.
        const unsigned dx = (static_cast<unsigned>(source.w) << 16) / sampling.w;
        const unsigned dy = (static_cast<unsigned>(source.h) << 16) / sampling.h;
        const unsigned startX = dx / 2 + sampling.x * dx;
        unsigned sampleY = dy / 2 + sampling.y * dy;
        for (int row = 0; row < height; ++row, sampleY += dy) {
            const auto* input = reinterpret_cast<const std::uint32_t*>(origin + (sampleY >> 16) * pixels.pitch);
            unsigned sampleX = startX;
            for (int col = 0; col < width; ++col, sampleX += dx) output[col] = input[sampleX >> 16];
            output += page.width;
        }
    }
    page.dirtyTop = std::min(page.dirtyTop, y);
    page.dirtyBottom = std::max(page.dirtyBottom, y + height);
    ++uploads;
    uploadBytes += width * height * 4;
    if constexpr (PSP_LOGGING) ++profile::stats.upload;
    if constexpr (PSP_LOGGING) profile::stats.bytes += width * height * 4;
    PspWorldProfile::upload(width * height * 4);
}

bool sameRect(SDL_Rect a, SDL_Rect b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

struct Request {
    SDL_Rect source, sampling;
    int width, height;
    bool linear = false;
    std::uint32_t hash(std::uint32_t identity) const {
        unsigned result = identity ^ (linear ? 0x9e3779b9u : 0u);
        for (int value : {source.x, source.y, source.w, source.h, sampling.w, sampling.h})
            result = (result ^ static_cast<unsigned>(value)) * 16777619u;
        if (sampling.x || sampling.y || width != sampling.w || height != sampling.h) {
            for (int value : {sampling.x, sampling.y, width, height})
                result = (result ^ static_cast<unsigned>(value)) * 16777619u;
        }
        return result;
    }
};

Entry* lookup(std::uint32_t identity, const Request& request, unsigned hash) {
    profile::Scope timer(profile::Lookup);
    for (auto slot = buckets[hash % bucketCount]; slot; slot = entries[slot - 1].next) {
        auto& entry = entries[slot - 1];
        if (entry.hash == hash && entry.identity == identity && entry.width == request.width &&
            entry.height == request.height && entry.linear == request.linear && sameRect(entry.source, request.source) &&
            sameRect(entry.sampling, request.sampling)) return &entry;
    }
    return nullptr;
}

const Entry* allocate(std::uint32_t identity, const SDL_Surface& pixels, const Request& request, unsigned hash) {
    const int width = request.width, height = request.height;
    auto place = findSpace(width, height, Reuse::Free);
    if (place.page < 0) {
        place = findSpace(width, height, Reuse::Cold);
        if (place.page < 0) place = findSpace(width, height, Reuse::Unpinned);
        if (place.page < 0) return nullptr;
        reclaim(place, width, height);
    }
    if (!freeCount) {
        profile::Scope timer(profile::Reclaim);
        std::uint16_t oldest = 0;
        for (unsigned i = 0; i < entries.size(); ++i) {
            if (entries[i].lastFrame == frameNumber) continue;
            if (!oldest || entries[i].lastFrame < entries[oldest - 1].lastFrame) oldest = i + 1;
        }
        if (!oldest) return nullptr;
        evict(oldest);
    }
    const auto old = history[hash % history.size()];
    if (old.frame && old.hash == hash && captureNumber - old.frame <= 4)
        if constexpr (PSP_LOGGING) ++profile::stats.reload;
    const auto bucket = static_cast<std::uint16_t>(hash % bucketCount);
    const auto slot = freeSlots[--freeCount];
    auto& entry = entries[slot - 1];
    entry = {identity, 0, request.source, request.sampling, hash,
             static_cast<std::int16_t>(width), static_cast<std::int16_t>(height),
             bucket, buckets[bucket], static_cast<std::uint8_t>(place.page),
             static_cast<std::uint8_t>(place.column), static_cast<std::uint8_t>(place.row), request.linear};
    buckets[bucket] = slot;
    auto& page = pages[place.page];
    mark(page.occupied, place.column, place.row, width, height, true);
    markOwners(entry, slot);
    touch(entry);
    upload(page, entry, pixels);
    if constexpr (PSP_LOGGING) profile::stats.peakEntries = std::max(profile::stats.peakEntries, static_cast<unsigned>(atlasEntries - freeCount));
    return &entry;
}

bool cpuOperation(profile::Reject reason) {
    if (capturing) profile::reject(reason);
    return false;
}

bool sourceBlend(const Image& image, SDL_Rect source, SDL_BlendMode& blend) {
    if (image.load) {
        blend = SDL_BLENDMODE_BLEND;
        if (source.x < 0 || source.y < 0 || source.w <= 0 || source.h <= 0 ||
            source.x + source.w > image.width || source.y + source.h > image.height)
            return cpuOperation(profile::Transform);
        return true;
    }
    const auto* pixels = image.pixels;
    if (!pixels) return cpuOperation(profile::MissingPixels);
    if (pixels->format->format != SDL_PIXELFORMAT_ABGR8888) return cpuOperation(profile::Format);
    if (SDL_MUSTLOCK(pixels)) return cpuOperation(profile::Dynamic);
    if (source.x < 0 || source.y < 0 || source.w <= 0 || source.h <= 0 ||
        source.x + source.w > pixels->w || source.y + source.h > pixels->h)
        return cpuOperation(profile::Transform);
    profile::Scope timer(profile::Sdl);
    SDL_ScaleMode scale;
    Uint8 r, g, b, a;
    if (SDL_GetTextureBlendMode(image.texture, &blend) < 0 ||
        (blend != SDL_BLENDMODE_BLEND && blend != SDL_BLENDMODE_NONE)) return cpuOperation(profile::Blend);
    if (SDL_GetTextureScaleMode(image.texture, &scale) < 0 ||
        scale != SDL_ScaleModeNearest) return cpuOperation(profile::Scale);
    if (SDL_GetTextureColorMod(image.texture, &r, &g, &b) < 0 ||
        r != 255 || g != 255 || b != 255) return cpuOperation(profile::Colour);
    if (SDL_GetTextureAlphaMod(image.texture, &a) < 0 || a != 255) return cpuOperation(profile::Alpha);
    return true;
}

bool atlasSize(int width, int height) {
    return std::any_of(pages.begin(), pages.end(), [&](const Page& page) { return canFit(page, width, height); });
}

bool nativeScale(int source, int destination) {
    return destination % source == 0 && std::has_single_bit(static_cast<unsigned>(destination / source));
}

bool supportsTarget() {
    const auto status = graphics.BackTargetStatus();
    if (status == Graphics::TargetStatus::Native) return true;
    return cpuOperation(status == Graphics::TargetStatus::Clipped ? profile::ClipState : profile::Viewport);
}

void report() {
    std::array<unsigned, 3> used{};
    unsigned cells = 0, payload = 0, sizes = 0;
    for (unsigned i = 0; i < pages.size(); ++i) {
        used[i] = pages[i].usedCells * cellWidth * cellHeight * 4;
        cells += pages[i].usedCells;
        payload += pages[i].payload;
    }
    // Sample extra sampled sizes of the same source among resident entries.
    // A direct-mapped representative makes this a lower bound.
    std::array<std::uint16_t, atlasEntries> seen{};
    for (unsigned i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        if (!entry.identity) continue;
        unsigned key = entry.identity;
        for (int value : {entry.source.x, entry.source.y, entry.source.w, entry.source.h})
            key = (key ^ static_cast<unsigned>(value)) * 16777619u;
        auto& slot = seen[key % seen.size()];
        if (slot) {
            const auto& other = entries[slot - 1];
            sizes += other.identity == entry.identity && sameRect(other.source, entry.source) &&
                     (other.sampling.w != entry.sampling.w || other.sampling.h != entry.sampling.h);
        }
        slot = i + 1;
    }
    profile::report(atlasEntries - freeCount, cells, cells * 64 - payload, sizes, used);
}

Vertex vertex(int x, int y, int u, int v) {
    return {static_cast<std::uint16_t>(u), static_cast<std::uint16_t>(v),
            static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), 0};
}

void startList(int frame, int pitch) {
    sceGuDrawBufferList(GU_PSM_8888, reinterpret_cast<void*>(frame * framebufferBytes), pitch);
    sceGuOffset(2048 - screen.w / 2, 2048 - screen.h / 2);
    sceGuViewport(2048, 2048, screen.w, screen.h);
    sceGuScissor(0, 0, screen.w, screen.h);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_STENCIL_TEST);
    sceGuDisable(GU_CULL_FACE);
    sceGuDepthMask(GU_TRUE);

    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, GU_FALSE);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
    sceGuAlphaFunc(GU_GREATER, 0, 0xff);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
}

void drawSprites() {
    profile::Scope timer(profile::Batches);
    int page = -1;
    int blend = -1;
    bool linear = false;
    for (int first = 0; first < count;) {
        const auto& sprite = sprites[first];
        if (page != sprite.page) {
            page = sprite.page;
            const auto& texture = pages[page];
            sceGuTexImage(0, texture.width, texture.height, texture.width, texture.pixels);
        }
        if (blend != sprite.blend) {
            blend = sprite.blend;
            sceGuSetStatus(GU_ALPHA_TEST, blend);
            sceGuSetStatus(GU_BLEND, blend);
            // For source-over drawing on an opaque world, keep the composed alpha
            // for later CPU effects. SDL handles operations with other blend modes.
            sceGuPixelMask(blend ? 0xff000000u : 0);
        }
        if (linear != sprite.linear) {
            linear = sprite.linear;
            sceGuTexFilter(linear ? GU_LINEAR : GU_NEAREST, linear ? GU_LINEAR : GU_NEAREST);
        }
        int end = first + 1;
        const bool triangles = sprite.triangles;
        while (end < count && sprites[end].page == page && sprites[end].blend == blend &&
               sprites[end].triangles == triangles && sprites[end].linear == linear) ++end;
        const int size = (triangles ? 6 : 2) * (end - first);
        sceGuDrawArray(triangles ? GU_TRIANGLES : GU_SPRITES, vertexType, size, nullptr,
                       vertices.data() + sprite.firstVertex);
        ++batches;
        first = end;
    }
}

}  // namespace

void configure(SDL_Renderer* softwareRenderer, std::uint8_t* vram, unsigned edramBytes, int frameBytes) {
    renderer = softwareRenderer;
    edramBase = vram;
    framebufferBytes = frameBytes;
    unsigned offset = 2 * framebufferBytes;
    for (const auto& page : pages) offset += page.width * page.height * sizeof(std::uint32_t);
    if (edramBytes < offset) throw std::runtime_error("Not enough PSP EDRAM for sprite atlas");
    offset = 2 * framebufferBytes;
    auto* owners = ownerCells.data();
    for (auto& page : pages) {
        page.pixels = reinterpret_cast<std::uint32_t*>(vram + offset);
        page.owners = owners;
        owners += page.width * page.height / (cellWidth * cellHeight);
        offset += page.width * page.height * sizeof(std::uint32_t);
    }
    waterScratch = edramBytes - offset >= waterScratchBytes ? vram + offset : nullptr;
}

void invalidateAtlas() {
    entries.fill({});
    buckets.fill(0);
    ownerCells.fill(0);
    history.fill({});
    freeCount = atlasEntries;
    for (int i = 0; i < atlasEntries; ++i) freeSlots[i] = atlasEntries - i;
    for (auto& page : pages) {
        page.occupied.fill(0);
        page.pinned.fill(0);
        page.recent.fill(0);
        page.usedCells = page.payload = 0;
        // Retain dirty ranges until the GE consumes the updated pixels.
    }
}

void toggle() {
    enabled = !enabled;
    debug << "PSP gameplay GE " << (enabled ? "enabled" : "software diagnostic") << '\n';
}

void nextSegment() {
    if (++frameNumber == 0) {
        invalidateAtlas();
        frameNumber = 1;
    }
    for (auto& page : pages) {
        page.recent = page.pinned;
        page.pinned.fill(0);
    }
    count = vertexCount = 0;
}

void begin() {
    if (!enabled) return;
    capturing = true;
    ++captureNumber;
    profile::begin();
    uploads = uploadBytes = batches = rotated = spritesDrawn = 0;
    nextSegment();
}

bool pending() { return count != 0; }

void discardPending() {
    if (pending()) nextSegment();
}

bool active() { return capturing; }

bool ensurePixels(Image& image) {
    if (image.pixels) return true;
    if (image.load) {
        if constexpr (PSP_LOGGING) ++profile::stats.materialize;
        image.pixels = image.load(image.owner);
    }
    return image.pixels && image.pixels->w == image.width && image.pixels->h == image.height &&
           image.pixels->format->format == SDL_PIXELFORMAT_ABGR8888 && !SDL_MUSTLOCK(image.pixels);
}

const Entry* reserve(Image& image, const Request& request) {
    if (count == maxSprites) {
        PspPerf::geSplit(false);
        graphics.SubmitGameplayBatch();
    }
    if (!image.identity) image.identity = ++nextIdentity;
    const unsigned hash = request.hash(image.identity);
    if (auto* entry = lookup(image.identity, request, hash)) {
        if constexpr (PSP_LOGGING) ++profile::stats.hit;
        if (PSP_LOGGING && image.load) ++profile::stats.geOnly;
        touch(*entry);
        return entry;
    }
    if constexpr (PSP_LOGGING) ++profile::stats.miss;
    if (!ensurePixels(image)) return nullptr;
    if (const auto* entry = allocate(image.identity, *image.pixels, request, hash)) return entry;
    if (!pending()) throw std::runtime_error("PSP GE atlas cannot reserve a fitting texture");
    PspPerf::geSplit(true);
    graphics.SubmitGameplayBatch();
    const auto* entry = allocate(image.identity, *image.pixels, request, hash);
    if (!entry) throw std::runtime_error("PSP GE atlas reservation failed after releasing the segment");
    return entry;
}

void appendCopy(const Entry& entry, SDL_Rect actual, SDL_Rect uv, SDL_BlendMode blend) {
    profile::Scope timer(profile::Vertices);
    PspWorldProfile::ge();
    const int u = entry.column * cellWidth + uv.x, v = entry.row * cellHeight + uv.y;
    sprites[count++] = {entry.page, vertexCount, blend, false, entry.linear};
    vertices[vertexCount++] = vertex(actual.x, actual.y, u, v);
    vertices[vertexCount++] = vertex(actual.x + actual.w, actual.y + actual.h, u + uv.w, v + uv.h);
}

bool recordCopy(Image& image, SDL_Rect source, SDL_Rect destination) {
    SDL_Rect visible;
    {
        profile::Scope timer(profile::Clip);
        if (!SDL_IntersectRect(&screen, &destination, &visible)) return true;
    }
    SDL_BlendMode blend;
    if (!sourceBlend(image, source, blend)) return false;
    if (PspView::layer() == PspView::Layer::FilteredUi) {
        const auto* entry = reserve(image, {source, {0, 0, source.w, source.h}, source.w + 2, source.h + 2, true});
        if (!entry) return cpuOperation(profile::MissingPixels);
        appendCopy(*entry, destination, {1, 1, source.w, source.h}, blend);
        return true;
    }
    const bool fullyVisible = sameRect(visible, destination);
    const bool safeScissor = destination.x >= INT16_MIN && destination.y >= INT16_MIN &&
        destination.x + destination.w <= INT16_MAX && destination.y + destination.h <= INT16_MAX;
    const bool fitsScaled = atlasSize(destination.w, destination.h);
    const bool native = (fullyVisible || (safeScissor && fitsScaled)) && atlasSize(source.w, source.h) &&
                        nativeScale(source.w, destination.w) && nativeScale(source.h, destination.h);
    if (!graphics.InterfaceGe() && !native && !fitsScaled) return cpuOperation(profile::Size);
    const int width = native ? source.w : destination.w, height = native ? source.h : destination.h;
    const int sourceWidth = image.load ? image.width : image.pixels->w;
    const int sourceHeight = image.load ? image.height : image.pixels->h;
    const bool unitScale = source.w == destination.w && source.h == destination.h;
    // Large 1:1 crops use tiles of the image, so overlapping crops reuse
    // the same texels. Small crops keep their more compact atlas entries.
    const bool screenTile = graphics.InterfaceGe() && !fitsScaled;
    const bool sharedCrop = unitScale && source.w >= 128 && source.h >= 64 &&
        (screenTile || !sameRect(source, {0, 0, sourceWidth, sourceHeight}));
    if (!sharedCrop) {
        if (!native && !fitsScaled) return cpuOperation(profile::Size);
        const auto* entry = reserve(image, {source, {0, 0, width, height}, width, height});
        if (!entry) return cpuOperation(profile::MissingPixels);
        if (native && !fullyVisible && (width != destination.w || height != destination.h))
            if constexpr (PSP_LOGGING) ++profile::stats.scaledClips;
        if (native && (width != destination.w || height != destination.h)) {
            appendCopy(*entry, destination, {0, 0, width, height}, blend);
        } else {
            appendCopy(*entry, visible, {visible.x - destination.x, visible.y - destination.y, visible.w, visible.h}, blend);
        }
        return true;
    }
    // Draw only visible pieces of the canonical source grid.
    constexpr int tileWidth = 128, tileHeight = 64;
    const int originX = destination.x - source.x;
    const int originY = destination.y - source.y;
    source = {0, 0, sourceWidth, sourceHeight};
    const int left = visible.x - originX, top = visible.y - originY;
    const auto tiles = [&](auto&& tile) {
        for (int y = top / tileHeight * tileHeight; y < top + visible.h; y += tileHeight) {
            for (int x = left / tileWidth * tileWidth; x < left + visible.w; x += tileWidth) {
                const int w = std::min(tileWidth, sourceWidth - x), h = std::min(tileHeight, sourceHeight - y);
                if (!tile(Request{source, {x, y, sourceWidth, sourceHeight}, w, h})) return false;
            }
        }
        return true;
    };
    if (!image.pixels) {
        // Preflight only while the SDL pixels are absent. A miss must decode
        // before any tile is submitted, so the operation can still use SDL.
        const bool allResident = image.identity && tiles([&](const Request& request) {
            return lookup(image.identity, request, request.hash(image.identity)) != nullptr;
        });
        if (!allResident && !ensurePixels(image)) return cpuOperation(profile::MissingPixels);
    }
    if constexpr (PSP_LOGGING) ++profile::stats.tiled;
    return tiles([&](const Request& request) {
            const auto* entry = reserve(image, request);
            const auto& sample = request.sampling;
            const SDL_Rect tile{originX + sample.x, originY + sample.y, request.width, request.height};
            SDL_Rect clipped;
            if (!entry || !SDL_IntersectRect(&visible, &tile, &clipped))
                throw std::runtime_error("Invalid tiled PSP sprite");
            appendCopy(*entry, clipped, {clipped.x - tile.x, clipped.y - tile.y, clipped.w, clipped.h}, blend);
            return true;
    });
}

bool record(Image image, SDL_Rect source, SDL_Rect destination) {
    if (!capturing) return false;
    if constexpr (PSP_LOGGING) ++profile::stats.draws;
    return supportsTarget() && recordCopy(image, source, destination);
}

bool recordRotated(Image image, SDL_Rect source, SDL_Rect destination,
                   SDL_Point pivot, float clockwiseDegrees) {
    if (!capturing) return false;
    if constexpr (PSP_LOGGING) ++profile::stats.draws;
    if (!supportsTarget()) return false;
    if (destination.w <= 0 || destination.h <= 0) return true;
    if (!std::isfinite(clockwiseDegrees)) return cpuOperation(profile::Transform);
    SDL_Rect bounds{0, 0, image.width, image.height};
    if (!image.load) {
        profile::Scope timer(profile::Sdl);
        if (SDL_QueryTexture(image.texture, nullptr, nullptr, &bounds.w, &bounds.h) < 0)
            return cpuOperation(profile::Transform);
    }
    if (!SDL_IntersectRect(&bounds, &source, &source)) return true;
    const float angle = std::fmod(clockwiseDegrees, 360.0f);
    if (angle == 0.0f) return recordCopy(image, source, destination);

    const auto corners = [&] {
        profile::Scope timer(profile::Rotation);
        return rotatedSpriteCorners(destination, pivot, angle);
    }();
    const auto [left, right] = std::minmax_element(corners.begin(), corners.end(),
                                                [](auto a, auto b) { return a.x < b.x; });
    const auto [top, bottom] = std::minmax_element(corners.begin(), corners.end(),
                                                [](auto a, auto b) { return a.y < b.y; });
    if (right->x <= 0 || bottom->y <= 0 || left->x >= screen.w || top->y >= screen.h) return true;
    // GU_TRANSFORM_2D receives signed short coordinates.
    if (left->x < INT16_MIN || right->x > INT16_MAX || top->y < INT16_MIN || bottom->y > INT16_MAX) {
        return cpuOperation(profile::Transform);
    }
    // SDL treats this axis-aligned quad as a copy. With reversed endpoints,
    // truncating the signed size from the normalized UV drops the first texel.
    const bool rectangular = corners[0].y == corners[1].y && corners[2].y == corners[3].y &&
                             corners[0].x == corners[3].x && corners[1].x == corners[2].x;
    SDL_Rect atlasSource = source;
    int width = source.w, height = source.h;
    if (rectangular) {
        const bool reverseX = corners[0].x > corners[1].x;
        const bool reverseY = corners[0].y > corners[3].y;
        atlasSource.x += reverseX;
        atlasSource.y += reverseY;
        atlasSource.w -= reverseX;
        atlasSource.h -= reverseY;
        width = static_cast<int>(right->x - left->x);
        height = static_cast<int>(bottom->y - top->y);
        if (width <= 0 || height <= 0) return true;
        if (atlasSource.w <= 0 || atlasSource.h <= 0) {
            return cpuOperation(profile::Transform);
        }
    }
    SDL_BlendMode blend;
    if (!sourceBlend(image, source, blend)) return false;
    if (!atlasSize(width, height)) return cpuOperation(profile::Size);
    const auto* entry = reserve(image, {atlasSource, {0, 0, width, height}, width, height});
    if (!entry) return cpuOperation(profile::MissingPixels);
    profile::Scope timer(profile::Vertices);
    const int u = entry->column * cellWidth, v = entry->row * cellHeight;
    // SDL's triangle rasterizer uses the last texel as the far endpoint.
    const int endU = u + width - !rectangular, endV = v + height - !rectangular;
    const std::array uv{SDL_Point{u, v}, SDL_Point{endU, v}, SDL_Point{endU, endV}, SDL_Point{u, endV}};
    sprites[count++] = {entry->page, vertexCount, blend, true};
    for (int i : rotatedSpriteIndices)
        vertices[vertexCount++] = vertex(static_cast<int>(corners[i].x), static_cast<int>(corners[i].y), uv[i].x, uv[i].y);
    ++rotated;
    PspWorldProfile::ge();
    return true;
}

[[noreturn]] void submissionError(const char* stage) {
    PspPerf::geSubmissionError();
    debug << "PSP GE submission error: " << stage << '\n';
    throw std::runtime_error(stage);
}

void submit(int frame, int pitch) {
    const PspPerf::Scope time(PspPerf::Phase::GameplayGe);
    if (!guReady) {
        if (sceGuInit() < 0) submissionError("sceGuInit");
        guReady = true;
    }
    {
    profile::Scope stream(profile::Writeback);
    for (auto& page : pages) {
        if (page.dirtyTop >= page.dirtyBottom) continue;
        sceKernelDcacheWritebackRange(page.pixels + page.dirtyTop * page.width,
                                     (page.dirtyBottom - page.dirtyTop) * page.width * sizeof(std::uint32_t));
        page.dirtyTop = maxPageSize;
        page.dirtyBottom = 0;
    }
    sceKernelDcacheWritebackRange(vertices.data(), vertexCount * sizeof(Vertex));
    }
    {
        const PspPerf::Scope elapsed(PspPerf::Phase::GeSubmit);
        profile::Scope commandsTime(profile::Submit);
        if (sceGuStart(GU_DIRECT, commands.data()) < 0) submissionError("sceGuStart");
        startList(frame, pitch);
        drawSprites();
        if (sceGuFinish() < 0) submissionError("sceGuFinish");
    }
    {
        const PspPerf::Scope elapsed(PspPerf::Phase::GeWait);
        profile::Scope wait(profile::Sync);
        if (sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE) < 0) submissionError("sceGuSync");
    }
    spritesDrawn += count;
    PspPerf::geSegment();
    nextSegment();
}

void prepareOskTarget(int frame, int pitch) {
    if (!guReady) {
        if (sceGuInit() < 0) submissionError("sceGuInit OSK");
        guReady = true;
    }
    if (sceGuStart(GU_DIRECT, commands.data()) < 0) submissionError("sceGuStart OSK");
    // The utility submits its own list using the current output geometry.
    sceGuDrawBuffer(GU_PSM_8888, reinterpret_cast<void*>(frame * framebufferBytes), pitch);
    startList(frame, pitch);
    sceGuPixelMask(0);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuDisable(GU_BLEND);
    if (sceGuFinish() < 0 || sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE) < 0)
        submissionError("Prepare OSK target");
}

bool canWarpWater() { return capturing && waterScratch; }

void warpWater(int frame, int pitch, int phase, bool basePreserved) {
    const auto planStarted = PspPerf::measure();
    const auto plan = PspWater::makePlan(screen.w, screen.h, phase);
    PspPerf::record(PspPerf::Phase::WaterGeometry, planStarted);
    if (!guReady) {
        if (sceGuInit() < 0) submissionError("sceGuInit water");
        guReady = true;
    }
    unsigned blocks = 0, strips = 0, copiedPixels = 0, shadedPixels = 0, clearedPixels = 0;
    const auto commandStarted = PspPerf::measure();
    if (sceGuStart(GU_DIRECT, commands.data()) < 0) submissionError("sceGuStart water");
    startList(frame, pitch);

    // A full source block is preserved before any destination row is changed.
    // Both the copy and the texture reads are commands in this same ordered list.
    sceGuSetStatus(GU_ALPHA_TEST, GU_TRUE);
    sceGuSetStatus(GU_BLEND, GU_TRUE);
    sceGuPixelMask(0xff000000u);
    sceGuTexImage(0, waterPitch, waterBlockRows, waterPitch, waterScratch);

    unsigned firstSpan = 0;
    for (int top = 0; top < screen.h; top += waterBlockRows) {
        const int bottom = std::min(top + waterBlockRows, screen.h);
        auto* batch = static_cast<Vertex*>(sceGuGetMemory(2 * waterBlockRows * sizeof(Vertex)));
        int used = 0;
        int firstRow = bottom, lastRow = top;
        for (unsigned i = firstSpan; i < plan.count; ++i) {
            const auto& span = plan.spans[i];
            if (span.firstRow >= bottom) break;
            if (span.lastRow <= bottom) firstSpan = i + 1;
            const auto& c = plan.columns[span.columns];
            if (!c.count || c.input == c.output) continue;
            const int y0 = std::max(top, span.firstRow);
            const int y1 = std::min(bottom, span.lastRow);
            firstRow = std::min(firstRow, y0);
            lastRow = std::max(lastRow, y1);
            batch[used++] = vertex(c.output, y0, c.input, y0 - top);
            batch[used++] = vertex(c.output + c.count, y1, c.input + c.count, y1 - top);
            shadedPixels += c.count * (y1 - y0);
        }
        if (!used) continue;
        sceGuCopyImage(GU_PSM_8888, 0, firstRow, screen.w, lastRow - firstRow, pitch,
                       edramBase + frame * framebufferBytes, 0, firstRow - top, waterPitch, waterScratch);
        sceGuTexSync();
        sceGuTexFlush();
        sceGuDrawArray(GU_SPRITES, vertexType, used, nullptr, batch);
        copiedPixels += screen.w * (lastRow - firstRow);
        strips += used / 2;
        ++blocks;
    }

    struct ClearVertex {
        std::uint32_t color;
        std::int16_t x, y, z, padding;
    };
    static_assert(sizeof(ClearVertex) == 12);
    auto* edges = static_cast<ClearVertex*>(sceGuGetMemory(2 * plan.count * sizeof(ClearVertex)));
    int used = 0;
    for (unsigned i = 0; i < plan.count; ++i) {
        const auto& span = plan.spans[i];
        const auto& c = plan.columns[span.columns];
        if (!c.edgeWidth) continue;
        edges[used++] = {0, static_cast<std::int16_t>(c.edge), static_cast<std::int16_t>(span.firstRow), 0, 0};
        edges[used++] = {0, static_cast<std::int16_t>(c.edge + c.edgeWidth), static_cast<std::int16_t>(span.lastRow), 0, 0};
        clearedPixels += c.edgeWidth * (span.lastRow - span.firstRow);
    }
    if (used) {
        sceGuDisable(GU_TEXTURE_2D);
        sceGuDisable(GU_BLEND);
        sceGuDisable(GU_ALPHA_TEST);
        sceGuPixelMask(0);
        // In PSM_8888 the GE uses the alpha channel as stencil. Clear both RGBA components.
        sceGuStencilFunc(GU_ALWAYS, 0, 0xff);
        sceGuStencilOp(GU_KEEP, GU_KEEP, GU_REPLACE);
        sceGuEnable(GU_STENCIL_TEST);
        sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, used, nullptr, edges);
        sceGuDisable(GU_STENCIL_TEST);
    }
    if (sceGuFinish() < 0) submissionError("sceGuFinish water");
    PspPerf::record(PspPerf::Phase::WaterGeCommands, commandStarted);
    {
        const PspPerf::Scope wait(PspPerf::Phase::WaterGeWait);
        if (sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE) < 0) submissionError("sceGuSync water");
    }
    PspPerf::frameCopy(PspPerf::FrameCopyPath::GeWater, blocks, copiedPixels * sizeof(std::uint32_t));
    PspPerf::waterGe(plan.visibleBands, strips + used / 2, blocks, copiedPixels, shadedPixels,
                     clearedPixels, basePreserved);
    PspPerf::geSegment();
}

void endFrame(bool present) {
    if (capturing && present && profile::finish()) report();
    if (present && spritesDrawn) PspPerf::geFrame(spritesDrawn, uploads, uploadBytes, batches, rotated);
    capturing = false;
    count = vertexCount = 0;
    spritesDrawn = 0;
}

}  // namespace PspGameplayGe
