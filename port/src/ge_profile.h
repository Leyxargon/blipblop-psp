#pragma once

#include <array>
#include <cstdint>
#include <cstdio>

#include "core/debug.h"
#include "perf.h"

namespace PspGeProfile {

enum Phase { Prepare, Lookup, Space, Reclaim, Copy, Resize, Clip, Sdl, Rotation,
             Vertices, Batches, Writeback, Submit, Sync, PhaseCount };
enum Reject { MissingPixels, Format, Size, Blend, Colour, Alpha, Scale, ClipState,
              Viewport, Transform, Dynamic, Other, RejectCount };

struct Counters {
    unsigned draws = 0, hit = 0, miss = 0, upload = 0, bytes = 0, eviction = 0;
    unsigned free = 0, cold = 0, unpinned = 0, reclaim = 0, fragmented = 0;
    unsigned geOnly = 0, tiled = 0, scaledClips = 0, reload = 0, materialize = 0;
    unsigned peakEntries = 0;
    std::array<unsigned, RejectCount> reject{};
    std::array<unsigned, PhaseCount> elapsed{}, samples{};
};
inline Counters stats;
inline unsigned frames = 0;
inline bool timed = false;

class Scope {
public:
    explicit Scope(Phase phase, bool enabled = true)
        : phase_(phase), started_(timed && enabled ? PspPerf::measure() : 0) {}
    ~Scope() {
        if (!started_) return;
        stats.elapsed[phase_] += PspPerf::measure() - started_;
        ++stats.samples[phase_];
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    Phase phase_;
    std::uint64_t started_;
};

inline void begin() { if constexpr (PSP_LOGGING) timed = (frames % 32) == 0; }

inline void reject(Reject reason) {
    if constexpr (PSP_LOGGING) ++stats.reject[reason];
    PspPerf::geCpuOperation();
}

inline bool finish() {
    if constexpr (!PSP_LOGGING) return false;
    timed = false;
    return ++frames == 120;
}

inline void report(unsigned resident, unsigned cells, unsigned padding, unsigned sizes,
                   const std::array<unsigned, 3>& pages) {
    char line[850];
    const auto perThousand = [](unsigned n, unsigned d) { return d ? 1000u * n / d : 0u; };
    std::snprintf(line, sizeof(line),
        "PSP ge_atlas frames=%u draws=%u hit=%u miss=%u hit_permille=%u upload=%u upload_per_1000=%u "
        "bytes=%u bytes_per_frame=%u evict=%u evict_per_1000=%u attempts=%u free=%u cold=%u unpinned=%u reclaim=%u fragmented=%u "
        "resident=%u peak=%u cells=%u physical_bytes=%u padding=%u extra_sizes=%u pages=%u/%u/%u "
        "reload_short=%u ge_only=%u materialize=%u tiled=%u clipped_native=%u\n",
        frames, stats.draws, stats.hit, stats.miss, perThousand(stats.hit, stats.hit + stats.miss),
        stats.upload, perThousand(stats.upload, stats.draws), stats.bytes, stats.bytes / frames,
        stats.eviction, perThousand(stats.eviction, stats.draws), stats.free + stats.cold + stats.unpinned,
        stats.free, stats.cold, stats.unpinned, stats.reclaim, stats.fragmented,
        resident, resident > stats.peakEntries ? resident : stats.peakEntries, cells, cells * 64, padding, sizes, pages[0], pages[1], pages[2],
        stats.reload, stats.geOnly, stats.materialize, stats.tiled, stats.scaledClips);
    debug << line;
    constexpr const char* phaseNames[] = {"prepare", "lookup", "space", "reclaim", "copy",
        "resize", "clip", "sdl", "rotation", "vertices", "batches", "writeback", "submit", "sync"};
    constexpr const char* reasons[] = {"missing", "format", "size", "blend", "colour", "alpha",
        "scale", "clip", "viewport", "transform", "dynamic", "other"};
    int end = std::snprintf(line, sizeof(line), "PSP ge_cpu_us total/n");
    for (unsigned i = 0; i < PhaseCount; ++i)
        end += std::snprintf(line + end, sizeof(line) - end, " %s=%u/%u", phaseNames[i], stats.elapsed[i], stats.samples[i]);
    end += std::snprintf(line + end, sizeof(line) - end, " reject");
    for (unsigned i = 0; i < RejectCount; ++i)
        end += std::snprintf(line + end, sizeof(line) - end, " %s=%u", reasons[i], stats.reject[i]);
    std::snprintf(line + end, sizeof(line) - end, "\n");
    debug << line;
    stats = {};
    frames = 0;
}

} // namespace PspGeProfile
