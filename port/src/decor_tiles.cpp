#include "resources.h"

#include "decor_tiles.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <zlib.h>

#include "asset_io.h"
#include "core/debug.h"
#include "engine/music_bank.h"
#include "perf.h"

namespace PspDecor {
namespace {

using PspAssets::State;
using PspAssets::Step;

constexpr int tileWidth = 24;
constexpr int width = 480;
constexpr int height = 360;
constexpr int tileCount = width / tileWidth;
constexpr unsigned tilesPerSlice = 4;
constexpr std::size_t tileBytes = tileWidth * height * 4;
constexpr std::size_t frameBytes = tileCount * tileBytes;
constexpr unsigned emergencyUs = 2000000;
constexpr unsigned musicServiceUs = 25000;
constexpr char prefix[] = "assets/gfx/";

enum class Error { None, Missing, Read, Header, Decode };

struct Slot : PspAssets::Job {
    const void* key = nullptr;
    SDL_Rect crop{};
    std::array<char, 160> path{};
    std::unique_ptr<void, decltype(&std::free)> pixels{nullptr, std::free};
    std::FILE* file = nullptr;
    std::array<std::uint32_t, tileCount + 1> offsets{};
    unsigned tile = 0, id = 0;
    std::uint64_t due = 0, readFinished = 0, decodeFinished = 0, firstUse = 0;
    Error error = Error::None;
    bool retried = false;
};

struct Trace {
    unsigned generation, id, slot;
    State state;
    unsigned tile, error;
    int x, y;
    std::uint64_t queued, started, read, decoded, published, due, used;
    const char* event;
    std::array<char, 160> path;
};

std::array<Slot, capacity> slots;
std::array<Trace, 12> history{};
unsigned traceCount = 0, generation = 0, sequence = 0;
const void* textureKey = nullptr;
std::array<unsigned char, tileBytes + 128> compressed{};
unsigned residentBytes = 0;
unsigned noSlot = 0, coalesced = 0, abandons = 0, occupancyPeak = 0;
unsigned usedOnTime = 0, usedAfterDue = 0, delayed = 0, retryCount = 0, recoveryCount = 0, uploadUs = 0, publishUs = 0;
unsigned recoverUs = 0, recoverMax = 0;
int marginMin = 640;
bool lastLock = false;
std::uint64_t lockAt = 0;
unsigned lastCapacityMiss = 0;

// The initial allowance is based on the measured open/read/decode wall time
// on PSP-1000. Include queue contention in subsequent estimates.
unsigned preparationUs = 750000;

std::uint32_t word(const unsigned char* p) {
    return p[0] | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

bool running(State state) { return state == State::Queued || state == State::Running; }

Slot* find(Source wanted) {
    for (auto& slot : slots) {
        if (slot.key == wanted.key && slot.state.load(std::memory_order_acquire) != State::Idle &&
            !slot.cancel.load(std::memory_order_acquire)) return &slot;
    }
    return nullptr;
}

void trace(const Slot& slot, const char* event) {
    if constexpr (!PSP_LOGGING) return;
    const auto state = slot.state.load(std::memory_order_acquire);
    const bool done = !running(state);
    history[traceCount++ % history.size()] = {generation, slot.id, static_cast<unsigned>(&slot - slots.data()),
        state, done ? slot.tile : 0, done ? static_cast<unsigned>(slot.error) : 0,
        slot.crop.x, slot.crop.y, slot.queuedAt, done ? slot.startedAt : 0, done ? slot.readFinished : 0,
        done ? slot.decodeFinished : 0, done ? slot.endedAt : 0, slot.due, slot.firstUse, event, slot.path};
}

void dump() {
    if constexpr (!PSP_LOGGING) return;
    const unsigned start = traceCount > history.size() ? traceCount - history.size() : 0;
    char line[520];
    for (unsigned i = start; i < traceCount; ++i) {
        const auto& t = history[i % history.size()];
        std::snprintf(line, sizeof(line),
            "PSP decor trace gen=%u id=%u slot=%u %s state=%u error=%u crop=%d,%d tiles=%u "
            "queued=%llu start=%llu read_end=%llu decode_end=%llu ready_at=%llu deadline=%llu use=%llu %s\n",
            t.generation, t.id, t.slot, t.event, static_cast<unsigned>(t.state), t.error, t.x, t.y, t.tile,
            t.queued, t.started, t.read, t.decoded, t.published, t.due, t.used, t.path.data());
        debug << line;
    }
}

void releaseFile(PspAssets::Job& job) {
    auto& slot = static_cast<Slot&>(job);
    if (slot.file) std::fclose(slot.file);
    slot.file = nullptr;
}

Step reject(Slot& slot, Error error) {
    slot.error = error;
    return Step::Failed;
}

Step readSlice(PspAssets::Job& job) {
    auto& slot = static_cast<Slot&>(job);
    if (!slot.file) {
        const auto started = PspPerf::measure();
        ++job.opens;
        slot.file = pspOpenResource(slot.path.data());
        if (!slot.file) {
            const int reason = errno;
            if constexpr (PSP_LOGGING) job.readUs += PspPerf::now() - started;
            return reject(slot, reason == ENOENT ? Error::Missing : Error::Read);
        }
        std::array<unsigned char, 4 + 4 * (tileCount + 1)> header{};
        const auto bytes = std::fread(header.data(), 1, header.size(), slot.file);
        if constexpr (PSP_LOGGING) job.readUs += PspPerf::now() - started;
        if (bytes != header.size()) return reject(slot, std::ferror(slot.file) ? Error::Read : Error::Header);
        if (std::equal(header.begin(), header.begin() + 4, "BBD3") && word(header.data() + 4) == header.size()) {
            for (int i = 0; i <= tileCount; ++i) slot.offsets[i] = word(header.data() + 4 + 4 * i);
        } else {
            return reject(slot, Error::Header);
        }
        job.bytes += bytes;
    }
    const unsigned end = std::min<unsigned>(slot.tile + tilesPerSlice, tileCount);
    for (; slot.tile < end; ++slot.tile) {
        if (job.cancel.load(std::memory_order_acquire)) return Step::Failed;
        const auto start = slot.offsets[slot.tile], next = slot.offsets[slot.tile + 1];
        if (next <= start || next - start > compressed.size()) return reject(slot, Error::Header);
        const auto started = PspPerf::measure();
        const unsigned length = next - start;
        const auto bytes = std::fread(compressed.data(), 1, length, slot.file);
        if constexpr (PSP_LOGGING) slot.readFinished = PspPerf::now();
        job.readUs += slot.readFinished - started;
        if (bytes != length) return reject(slot, std::ferror(slot.file) ? Error::Read : Error::Header);
        job.bytes += bytes;
        uLongf size = tileBytes;
        const auto result = uncompress(static_cast<unsigned char*>(slot.pixels.get()) + slot.tile * tileBytes,
                                       &size, compressed.data(), length);
        if constexpr (PSP_LOGGING) slot.decodeFinished = PspPerf::now();
        job.decodeUs += slot.decodeFinished - slot.readFinished;
        if (result != Z_OK || size != tileBytes) return reject(slot, Error::Decode);
    }
    if (slot.tile < tileCount) return Step::More;
    const auto started = PspPerf::measure();
    const int trailing = std::fgetc(slot.file);
    if constexpr (PSP_LOGGING) job.readUs += PspPerf::now() - started;
    if (std::ferror(slot.file)) return reject(slot, Error::Read);
    if (trailing != EOF) return reject(slot, Error::Header);
    return Step::Done;
}

bool enqueue(Slot& slot, std::uint64_t due) {
    slot.state.store(State::Idle, std::memory_order_release);
    slot.tile = 0;
    slot.readFinished = slot.decodeFinished = slot.firstUse = 0;
    slot.error = Error::None;
    slot.due = due;
    if (!PspAssets::submit(slot, due)) return false;
    trace(slot, slot.retried ? "retry" : "queued");
    return true;
}

void reclaim(Slot& slot, const char* reason) {
    trace(slot, reason);
    slot.state.store(State::Idle, std::memory_order_release);
    slot.key = nullptr;
    residentBytes -= frameBytes;
    PspAssets::resident(PspAssets::Kind::Decor, residentBytes);
}

void assign(Slot& slot, const Request& request) {
    const auto& source = request.source;
    const auto extension = source.path.find_last_of('.');
    const auto& crop = source.crop;
    const auto prefixLength = sizeof(prefix) - 1;
    if (!source.path.starts_with(prefix) || extension <= prefixLength || extension == source.path.npos ||
        (crop.w != 640 && crop.w != 641) || crop.h != 480)
        throw std::runtime_error("PSP invalid BGD source");
    const auto length = std::snprintf(slot.path.data(), slot.path.size(), "assets/psp-cache/gfx/%.*s.%d-%d-%d-%d.bgd",
        static_cast<int>(extension - prefixLength), source.path.data() + prefixLength, crop.x, crop.y, crop.w, crop.h);
    if (length < 0 || static_cast<unsigned>(length) >= slot.path.size())
        throw std::runtime_error("PSP BGD path exceeds slot size");
    slot.crop = crop;
    slot.key = source.key;
    slot.id = ++sequence;
    slot.retried = false;
}

[[noreturn]] void unavailable(Source source, const char* reason) {
    PspAssets::usage(PspAssets::Kind::Decor, false, true);
    dump();
    char line[320];
    std::snprintf(line, sizeof(line), "PSP background %s %.*s crop %d,%d",
                  reason, static_cast<int>(source.path.size()), source.path.data(), source.crop.x, source.crop.y);
    throw std::runtime_error(line);
}

} // namespace

void reserve() {
    for (auto& slot : slots) {
        slot.pixels.reset(PspAssets::allocatePool(PspAssets::Kind::Decor, "decor screen", frameBytes));
        slot.prepare = readSlice;
        slot.retire = releaseFile;
    }
}

bool staged(Source source) { return source.key && source.key == textureKey; }
void invalidateTexture() { textureKey = nullptr; }

bool ready(Source source) {
    const auto* slot = find(source);
    return staged(source) || (slot && slot->state.load(std::memory_order_acquire) == State::Ready);
}

unsigned leadTime() { return preparationUs * capacity + 250000; }
unsigned recoveries() { return recoveryCount; }

void prefetch(std::span<const Request> desired) {
    for (auto& slot : slots) {
        const auto state = slot.state.load(std::memory_order_acquire);
        if (state == State::Idle) continue;
        const bool needed = std::any_of(desired.begin(), desired.end(), [&](const auto& request) {
            return request.source.key == slot.key;
        });
        if (needed && !slot.cancel.load(std::memory_order_acquire)) continue;
        if (running(state)) {
            if (!slot.cancel.exchange(true, std::memory_order_acq_rel)) {
                ++abandons;
                trace(slot, "obsolete");
            }
        } else {
            PspAssets::evicted(PspAssets::Kind::Decor);
            reclaim(slot, "outside-horizon");
        }
    }
    for (const auto& request : desired) {
        if (auto* slot = find(request.source)) {
            ++coalesced;
            if (slot->state.load(std::memory_order_acquire) == State::Failed &&
                slot->error == Error::Read && !slot->retried) {
                trace(*slot, "read-failed");
                slot->retried = true;
                ++retryCount;
                if (!enqueue(*slot, request.deadline)) {
                    slot->error = Error::Read;
                    slot->state.store(State::Failed, std::memory_order_release);
                }
            } else if (request.deadline < slot->due) {
                slot->due = request.deadline;
                PspAssets::expedite(*slot, slot->due);
            }
            continue;
        }
        const auto free = std::find_if(slots.begin(), slots.end(), [](const auto& slot) {
            return slot.state.load(std::memory_order_acquire) == State::Idle;
        });
        if (free == slots.end()) {
            if (lastCapacityMiss != sequence) {
                ++noSlot;
                lastCapacityMiss = sequence;
            }
            return;
        }
        assign(*free, request);
        if (!enqueue(*free, request.deadline)) return;
        residentBytes += frameBytes;
        occupancyPeak = std::max(occupancyPeak, static_cast<unsigned>(residentBytes / frameBytes));
        PspAssets::resident(PspAssets::Kind::Decor, residentBytes);
    }
}

void stage(SDL_Texture* texture, Source source) {
    Slot* slot = find(source);
    const bool gameplay = PspAssets::inGameplay();
    const bool immediate = slot && slot->state.load(std::memory_order_acquire) == State::Ready;
    if (gameplay) PspAssets::deadline(immediate);
    const auto start = PspPerf::now();
    if (!immediate && gameplay) ++delayed;
    const auto limit = start + emergencyUs;
    bool waited = false;

    // A request can be excluded for one frame if its previous owner is still
    // retiring. Either reclaim it after the worker publishes, or diagnose the owner.
    if (!slot) {
        const std::array urgent{Request{source, start}};
        prefetch(urgent);
        slot = find(source);
        if (!slot) {
            for (auto& previous : slots) {
                if (!previous.cancel.load(std::memory_order_acquire) ||
                    !running(previous.state.load(std::memory_order_acquire))) continue;
                waited = true;
                while (PspPerf::now() < limit &&
                       !PspAssets::waitUntil(previous, std::min(limit, PspPerf::now() + musicServiceUs)))
                    servicePspMusic();
                break;
            }
            prefetch(urgent);
            slot = find(source);
        }
    }
    if (!slot) unavailable(source, "request has no slot");
    PspAssets::expedite(*slot, start);
    while (true) {
        const auto state = slot->state.load(std::memory_order_acquire);
        if (state == State::Ready) break;
        if (state == State::Cancelled || state == State::Idle) unavailable(source, "request lost");
        if (state == State::Failed) {
            trace(*slot, "failed");
            if (slot->error != Error::Read || slot->retried ||
                PspPerf::now() >= limit) unavailable(source,
                    slot->error == Error::Missing ? "file missing" : slot->error == Error::Decode ?
                    "decompression failed" : slot->error == Error::Read ? "read failed" : "invalid BBD3 format");
            slot->retried = true;
            ++retryCount;
            if (!enqueue(*slot, start)) unavailable(source, "retry queue full");
        }
        if (PspPerf::now() >= limit) {
            trace(*slot, "timeout");
            unavailable(source, "worker deadline exceeded");
        }
        waited = true;
        PspAssets::waitUntil(*slot, std::min(limit, PspPerf::now() + musicServiceUs));
        servicePspMusic();
    }

    if constexpr (PSP_LOGGING) slot->firstUse = PspPerf::now();
    if constexpr (PSP_LOGGING) {
        if (slot->endedAt <= slot->due) ++usedOnTime;
        else ++usedAfterDue;
    }
    if (gameplay && waited) {
        ++recoveryCount;
        if constexpr (PSP_LOGGING) {
            const unsigned elapsed = slot->firstUse - start;
            recoverUs += elapsed;
            recoverMax = std::max(recoverMax, elapsed);
        }
        trace(*slot, "recovered");
        dump();
    }
    PspAssets::usage(PspAssets::Kind::Decor, immediate);
    const unsigned elapsed = slot->endedAt - slot->queuedAt;
    const unsigned sampleUs = std::clamp(elapsed + 100000, 500000u, 1500000u);
    preparationUs = std::max(sampleUs, (preparationUs * 7 + sampleUs) / 8);
    if constexpr (PSP_LOGGING) publishUs += slot->firstUse - slot->endedAt;

    PspPerf::Scope sample(PspPerf::Phase::Tiles);
    PspPerf::Scope time(PspPerf::Phase::DecorUpload);
    const auto uploadStart = PspPerf::measure();
    for (int i = 0; i < tileCount; ++i) {
        const SDL_Rect tile{i * tileWidth, 0, tileWidth, height};
        if (SDL_UpdateTexture(texture, &tile, static_cast<unsigned char*>(slot->pixels.get()) + i * tileBytes, tileWidth * 4) < 0)
            throw std::runtime_error(SDL_GetError());
    }
    if constexpr (PSP_LOGGING) uploadUs += PspPerf::now() - uploadStart;
    textureKey = source.key;
    reclaim(*slot, "uploaded");
}

void observe(int camera, int frontier, int margin, bool locked) {
    if constexpr (!PSP_LOGGING) return;
    if (PspAssets::inGameplay()) marginMin = std::min(marginMin, margin);
    if (lastLock == locked) return;
    const unsigned preparedDuringLock = std::count_if(slots.begin(), slots.end(), [](const auto& slot) {
        return slot.state.load(std::memory_order_acquire) == State::Ready && slot.endedAt >= lockAt;
    });
    char line[230];
    std::snprintf(line, sizeof(line),
        "PSP decor lock=%u gen=%u camera=%d frontier=%d margin=%d states=%u/%u ready_during_lock=%u\n",
        static_cast<unsigned>(locked), generation, camera, frontier, margin,
        static_cast<unsigned>(slots[0].state.load()), static_cast<unsigned>(slots[1].state.load()),
        locked ? 0 : preparedDuringLock);
    debug << line;
    if (locked) lockAt = PspPerf::now();
    lastLock = locked;
}

void report() {
    if constexpr (!PSP_LOGGING) return;
    const auto a = slots[0].state.load(), b = slots[1].state.load();
    char line[420];
    std::snprintf(line, sizeof(line),
        "PSP decor totals gen=%u requests=%u used_before_due=%u used_after_due=%u delayed_use=%u slot_reject=%u coalesced=%u "
        "abandoned=%u retry=%u occupied=%u staged=%u peak=%u ready=%u loading=%u margin_min=%d "
        "lead_us=%u recoveries=%u recover_us=%u recover_max_us=%u upload_us=%u ready_to_use_us=%u\n",
        generation, sequence, usedOnTime, usedAfterDue, delayed, noSlot, coalesced, abandons, retryCount,
        static_cast<unsigned>(residentBytes / frameBytes), static_cast<unsigned>(textureKey != nullptr), occupancyPeak,
        static_cast<unsigned>((a == State::Ready) + (b == State::Ready)),
        static_cast<unsigned>(running(a) + running(b)), marginMin,
        leadTime(), recoveryCount, recoverUs, recoverMax, uploadUs, publishUs);
    debug << line;
    marginMin = 640;
}

void close() {
    for (auto& slot : slots) {
        PspAssets::cancelAndWait(slot);
        slot.key = nullptr;
    }
    textureKey = nullptr;
    residentBytes = 0;
    traceCount = 0;
    lastCapacityMiss = 0;
    lastLock = false;
    lockAt = 0;
    ++generation;
    PspAssets::resident(PspAssets::Kind::Decor, 0);
}

} // namespace PspDecor
