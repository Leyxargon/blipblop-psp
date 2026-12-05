#include "music_activation.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <pspkernel.h>
#include <vorbis/vorbisfile.h>

#include "core/debug.h"
#include "perf.h"

namespace {

struct Timing {
    std::uint64_t total = 0;
    unsigned count = 0, max = 0;
    void add(unsigned elapsed) {
        total += elapsed;
        max = std::max(max, elapsed);
        ++count;
    }
    unsigned avg() const { return count ? total / count : 0; }
};

struct Statistics {
    Timing prepared, immediate, play, halt, lock, seek, prime, firstBlock, rw;
    unsigned rwBytes = 0;
    std::array<unsigned, 65> preparedHistogram{};
    std::array<unsigned, 5> slow{};
    unsigned starts = 0, errors = 0, rewindsSkipped = 0, haltsAvoided = 0, primeErrors = 0;
};

Statistics stats;
constexpr std::array thresholds{2000u, 5000u, 10000u, 50000u, 100000u};
constexpr unsigned bucketUs = 250;
constexpr bool knownRedundantSeek = SDL_MIXER_MAJOR_VERSION == 2 &&
    SDL_MIXER_MINOR_VERSION == 8 && SDL_MIXER_PATCHLEVEL == 2;
enum class Operation { Opening, Starting, Halting };

// Mixer calls are synchronous on the game thread. The callback can enter the
// Vorbis API for a loop while the caller is waiting for the audio lock.
std::atomic<int> caller{-1};
Operation operation;
bool prepareDecoder = false;
bool combineRewinds = false;
OggVorbis_File* rewound = nullptr;
unsigned seekCalls = 0;
std::uint32_t startTick = 0;
std::atomic<std::uint32_t> firstBlockStart{0};
std::atomic<unsigned> firstBlockDuration{0};
static_assert(std::atomic<unsigned>::is_always_lock_free && std::atomic<int>::is_always_lock_free);

bool onCaller() {
    const int thread = caller.load(std::memory_order_relaxed);
    return thread >= 0 && sceKernelGetThreadId() == thread;
}

struct Call {
    explicit Call(Operation op) {
        operation = op;
        caller.store(sceKernelGetThreadId(), std::memory_order_relaxed);
    }
    ~Call() { caller.store(-1, std::memory_order_relaxed); }
};

void harvestBlock() {
    if constexpr (!PSP_LOGGING) return;
    if (const unsigned encoded = firstBlockDuration.exchange(0, std::memory_order_relaxed))
        if constexpr (PSP_LOGGING) stats.firstBlock.add(encoded - 1);
}

unsigned percentile(unsigned p) {
    const auto rank = (stats.prepared.count * p + 99) / 100;
    unsigned seen = 0;
    for (unsigned i = 0; i < stats.preparedHistogram.size(); ++i) {
        seen += stats.preparedHistogram[i];
        if (seen >= rank)
            return i + 1 == stats.preparedHistogram.size() ? stats.prepared.max : std::min(stats.prepared.max, (i+1)*bucketUs);
    }
    return 0;
}

} // namespace

extern "C" int __real_ov_open_callbacks(void*, OggVorbis_File*, const char*, long, ov_callbacks);
extern "C" int __real_ov_time_seek(OggVorbis_File*, double);
extern "C" void __real_SDL_LockAudioDevice(SDL_AudioDeviceID);

extern "C" int __wrap_ov_open_callbacks(void* source, OggVorbis_File* file, const char* initial,
                                       long bytes, ov_callbacks io) {
    const int result = __real_ov_open_callbacks(source, file, initial, bytes, io);
    if (result == 0 && onCaller() && operation == Operation::Opening && prepareDecoder && ov_streams(file) == 1) {
        // Bring up libvorbis synthesis state while the decoder is still private
        // to the loader. Its first real playback starts at the same sample.
        const auto at = PspPerf::measure();
        const int prime = __real_ov_time_seek(file, 0.0);
        if constexpr (PSP_LOGGING) stats.prime.add(PspPerf::measure() - at);
        if constexpr (PSP_LOGGING) stats.primeErrors += prime < 0;
    }
    return result;
}

extern "C" int __wrap_ov_time_seek(OggVorbis_File* file, double seconds) {
    if (!onCaller() || operation != Operation::Starting) return __real_ov_time_seek(file, seconds);
    ++seekCalls;
    int result = 0;
    // SDL_mixer 2.8.2's OGG_Play seeks to zero. music_internal_play then
    // requests the same seek, without consuming any samples in between.
    if (combineRewinds && seekCalls == 2 && seconds == 0.0 && rewound == file) {
        if constexpr (PSP_LOGGING) ++stats.rewindsSkipped;
    } else {
        const auto at = PspPerf::measure();
        result = __real_ov_time_seek(file, seconds);
        if constexpr (PSP_LOGGING) stats.seek.add(PspPerf::measure() - at);
    }
    rewound = result == 0 && seconds == 0.0 ? file : nullptr;
    if (PSP_LOGGING && result == 0 && seekCalls == 2)
        firstBlockStart.store(startTick, std::memory_order_release);
    return result;
}

extern "C" void __wrap_SDL_LockAudioDevice(SDL_AudioDeviceID device) {
    if (!onCaller()) {
        __real_SDL_LockAudioDevice(device);
        return;
    }
    const auto at = PspPerf::measure();
    __real_SDL_LockAudioDevice(device);
    if constexpr (PSP_LOGGING) stats.lock.add(PspPerf::measure() - at);
}

namespace PspMusic {

Mix_Music* loadMusic(SDL_RWops* io, bool prepare) {
    const Call scope(Operation::Opening);
    prepareDecoder = prepare;
    return Mix_LoadMUSType_RW(io, MUS_OGG, 1);
}

bool startMusic(Mix_Music* music, bool loop, bool prepared, std::uint64_t requestedAt) {
    harvestBlock();
    if constexpr (PSP_LOGGING) firstBlockStart.store(0, std::memory_order_relaxed);
    const Call scope(Operation::Starting);
    combineRewinds = prepared && knownRedundantSeek;
    rewound = nullptr;
    seekCalls = 0;
    const auto at = PspPerf::measure();
    if constexpr (PSP_LOGGING) startTick = static_cast<std::uint32_t>(requestedAt);
    const bool played = music && Mix_PlayMusic(music, loop ? -1 : 0) == 0;
    const unsigned elapsed = PspPerf::measure() - at;
    if constexpr (PSP_LOGGING) stats.play.add(elapsed);
    if constexpr (PSP_LOGGING) stats.starts += played;
    if constexpr (PSP_LOGGING) stats.errors += !played;
    return played;
}

std::uint64_t startActivationRead() {
    return PSP_LOGGING && onCaller() && operation == Operation::Starting ? PspPerf::measure() : 0;
}

void finishActivationRead(std::uint64_t started, unsigned bytes) {
    if constexpr (PSP_LOGGING) stats.rw.add(PspPerf::measure() - started);
    if constexpr (PSP_LOGGING) stats.rwBytes += bytes;
}

void recordRequest(bool prepared, unsigned elapsed) {
    if constexpr (!PSP_LOGGING) return;
    if (!prepared) {
        if constexpr (PSP_LOGGING) stats.immediate.add(elapsed);
        return;
    }
    if constexpr (PSP_LOGGING) stats.prepared.add(elapsed);
    if constexpr (PSP_LOGGING) ++stats.preparedHistogram[std::min<std::size_t>(elapsed / bucketUs, stats.preparedHistogram.size() - 1)];
    for (unsigned i = 0; i < thresholds.size(); ++i) stats.slow[i] += elapsed > thresholds[i];
}

void haltMusic() {
    harvestBlock();
    if constexpr (PSP_LOGGING) firstBlockStart.store(0, std::memory_order_relaxed);
    const Call scope(Operation::Halting);
    const auto at = PspPerf::measure();
    Mix_HaltMusic();
    if constexpr (PSP_LOGGING) stats.halt.add(PspPerf::measure() - at);
}

void audioBlockFinished() {
    if constexpr (!PSP_LOGGING) return;
    if (!firstBlockStart.load(std::memory_order_relaxed)) return;
    if (const auto at = firstBlockStart.exchange(0, std::memory_order_acq_rel))
        firstBlockDuration.store(static_cast<std::uint32_t>(PspPerf::measure()) - at + 1, std::memory_order_relaxed);
}

void duplicateHaltAvoided() { if constexpr (PSP_LOGGING) ++stats.haltsAvoided; }

void reportActivations() {
    if constexpr (!PSP_LOGGING) return;
    harvestBlock();
    if (!stats.play.count && !stats.halt.count && !stats.prime.count && !stats.firstBlock.count) return;
    char line[576];
    std::snprintf(line, sizeof(line),
        "PSP music activation prepared=%u immediate=%u starts=%u errors=%u halts=%u halts_avoided=%u rewinds_skipped=%u primes=%u prime_errors=%u first_blocks=%u\n",
        stats.prepared.count, stats.immediate.count, stats.starts, stats.errors, stats.halt.count,
        stats.haltsAvoided, stats.rewindsSkipped, stats.prime.count, stats.primeErrors, stats.firstBlock.count);
    debug << line;
    std::snprintf(line, sizeof(line),
        "PSP music activation_us prepared_p50=%u prepared_p95=%u prepared_p99=%u prepared_max=%u gt2ms=%u gt5ms=%u gt10ms=%u gt50ms=%u gt100ms=%u "
        "immediate_avg=%u immediate_max=%u play_avg=%u play_max=%u halt_avg=%u halt_max=%u lock_avg=%u lock_max=%u "
        "seek_avg=%u seek_max=%u prime_avg=%u prime_max=%u first_block_avg=%u first_block_max=%u\n",
        stats.prepared.count ? percentile(50) : 0, stats.prepared.count ? percentile(95) : 0,
        stats.prepared.count ? percentile(99) : 0, stats.prepared.max,
        stats.slow[0], stats.slow[1], stats.slow[2], stats.slow[3], stats.slow[4],
        stats.immediate.avg(), stats.immediate.max, stats.play.avg(), stats.play.max,
        stats.halt.avg(), stats.halt.max, stats.lock.avg(), stats.lock.max, stats.seek.avg(), stats.seek.max,
        stats.prime.avg(), stats.prime.max, stats.firstBlock.avg(), stats.firstBlock.max);
    debug << line;
    std::snprintf(line, sizeof(line), "PSP music activation_rw calls=%u bytes=%u avg_us=%u max_us=%u\n",
        stats.rw.count, stats.rwBytes, stats.rw.avg(), stats.rw.max);
    debug << line;
    stats = {};
}

} // namespace PspMusic
