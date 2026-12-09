#include "mp3_player.h"

#include "asset_io.h"
#include "core/debug.h"
#include "resources.h"

#include <SDL2/SDL_mixer.h>
#include <pspkernel.h>
#include <pspmp3.h>
#include <psputility_modules.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>

namespace PspMp3 {
namespace {
#include "mp3_tracks.h"

constexpr unsigned frameBytes = 2 * sizeof(SceShort16);
constexpr int stackBytes = 16 * 1024;
alignas(64) std::array<SceUChar8, 16 * 1024> encoded{};
alignas(64) std::array<SceUChar8, 9216> decoded{};

struct Block {
    unsigned command = 0;
    unsigned frames = 0;
    std::array<SceShort16, decoded.size() / sizeof(SceShort16)> pcm{};
};

std::array<Block, 4> blocks;
std::atomic<unsigned> produced{0}, consumed{0}, request{0};
std::atomic<int> gain{MIX_MAX_VOLUME};
std::atomic<bool> quitting{false};
static_assert(std::atomic<unsigned>::is_always_lock_free);
static_assert(std::atomic<int>::is_always_lock_free);
static_assert(std::atomic<bool>::is_always_lock_free);
static_assert(std::size(tracks) < 128);

SceUID wake = -1, worker = -1;
unsigned blockOffset = 0; // Owned by the SDL audio callback.
#if PSP_LOGGING
std::atomic<const char*> failure{nullptr};
std::atomic<int> failureCode{0};
std::atomic<unsigned> decodeCalls{0}, refillBytes{0}, loops{0}, underruns{0};
#endif

bool error(const char* operation, int code) {
#if PSP_LOGGING
    failureCode.store(code, std::memory_order_relaxed);
    failure.store(operation, std::memory_order_release);
#else
    (void)operation;
    (void)code;
#endif
    return false;
}

class Decoder {
    std::unique_ptr<std::FILE, decltype(&std::fclose)> file_{nullptr, &std::fclose};
    const Track& track_;
    SceInt32 handle_ = -1;

public:
    explicit Decoder(const Track& track) : track_(track) {}
    ~Decoder() {
        if (handle_ >= 0) {
            const int result = sceMp3ReleaseMp3Handle(handle_);
            if (result < 0) error("release handle", result);
        }
    }

    bool open() {
        file_.reset(pspOpenResource(track_.streamPath));
        if (!file_) return error("open embedded track", -1);
        if (std::fseek(file_.get(), 0, SEEK_END) != 0) return error("seek track end", -1);
        const long size = std::ftell(file_.get());
        if (size < 0 || unsigned(size) != track_.bytes) return error("embedded track size", -1);

        SceMp3InitArg args{};
        args.mp3StreamEnd = track_.bytes;
        args.mp3Buf = encoded.data();
        args.mp3BufSize = encoded.size();
        args.pcmBuf = decoded.data();
        args.pcmBufSize = decoded.size();
        handle_ = sceMp3ReserveMp3Handle(&args);
        if (handle_ < 0) return error("reserve handle", handle_);
        if (!fill()) return false;
        int result = sceMp3Init(handle_);
        if (result < 0) return error("initialize track", result);
        if (sceMp3GetSamplingRate(handle_) != 44100 || sceMp3GetMp3ChannelNum(handle_) != 2)
            return error("expected 44.1 kHz stereo", -1);
        // Keep firmware looping disabled. The PCM window controls both
        // encoder delay and the exact loop endpoint.
        result = sceMp3SetLoopNum(handle_, 0);
        return result >= 0 || error("disable native looping", result);
    }

    int decode(SceShort16*& pcm) {
        const int needed = sceMp3CheckStreamDataNeeded(handle_);
        if (needed < 0) {
            error("check refill", needed);
            return -1;
        }
        if (needed > 0 && !fill()) return -1;
        const int bytes = sceMp3Decode(handle_, &pcm);
#if PSP_LOGGING
        decodeCalls.fetch_add(1, std::memory_order_relaxed);
#endif
        const auto start = reinterpret_cast<std::uintptr_t>(decoded.data());
        const auto output = reinterpret_cast<std::uintptr_t>(pcm);
        if (bytes <= 0 || bytes % frameBytes || output < start || output - start >= decoded.size() ||
            unsigned(bytes) > decoded.size() - (output - start)) {
            error("decode or premature EOF", bytes);
            return -1;
        }
        return bytes / frameBytes;
    }

    bool reset() {
        const int result = sceMp3ResetPlayPosition(handle_);
        return result >= 0 || error("reset loop", result);
    }

private:
    bool fill() {
        SceUChar8* destination = nullptr;
        SceInt32 wanted = 0, offset = 0;
        const int result = sceMp3GetInfoToAddStreamData(handle_, &destination, &wanted, &offset);
        if (result < 0) return error("query refill", result);
        if (wanted < 0 || offset < 0 || unsigned(offset) > track_.bytes)
            return error("refill outside track", -1);
        const auto bytes = std::min(unsigned(wanted), track_.bytes - unsigned(offset));
        if (!bytes) return true;
        const auto start = reinterpret_cast<std::uintptr_t>(encoded.data());
        const auto output = reinterpret_cast<std::uintptr_t>(destination);
        if (output < start || output - start >= encoded.size() || bytes > encoded.size() - (output - start))
            return error("refill outside MP3 buffer", -1);
        if (std::fseek(file_.get(), offset, SEEK_SET) != 0)
            return error("seek embedded track", -1);
        if (std::fread(destination, 1, bytes, file_.get()) != bytes)
            return error("short read in embedded track", -1);
        const int added = sceMp3NotifyAddStreamData(handle_, bytes);
        if (added < 0) return error("commit refill", added);
#if PSP_LOGGING
        refillBytes.fetch_add(bytes, std::memory_order_relaxed);
#endif
        return true;
    }
};

class Module {
public:
    explicit Module(int id) : id_(id), code_(sceUtilityLoadModule(id)) {}
    ~Module() {
        if (code_ != 0) return;
        const int result = sceUtilityUnloadModule(id_);
        if (result < 0) error("unload AV module", result);
    }

    bool ready() const {
        return code_ >= 0 || std::uint32_t(code_) == SCE_ERROR_MODULE_ALREADY_LOADED;
    }
    int code() const { return code_; }

private:
    int id_, code_;
};

void SDLCALL mixMusic(void*, Uint8* output, int bytes) {
    unsigned remaining = bytes / frameBytes;
    const unsigned command = request.load(std::memory_order_acquire);
    const int level = gain.load(std::memory_order_relaxed);
    unsigned tail = consumed.load(std::memory_order_relaxed);
    const unsigned initial = tail;
    // Snapshot the head once so the callback has a fixed upper bound on work.
    const unsigned head = produced.load(std::memory_order_acquire);
    while (tail != head && remaining) {
        const auto& block = blocks[tail % blocks.size()];
        if (block.command != command) {
            blockOffset = 0;
            ++tail;
            continue;
        }
        const unsigned frames = std::min(remaining, block.frames - blockOffset);
        const auto* source = reinterpret_cast<const Uint8*>(block.pcm.data() + blockOffset * 2);
        if (level == MIX_MAX_VOLUME) std::memcpy(output, source, frames * frameBytes);
        else if (level > 0) SDL_MixAudioFormat(output, source, AUDIO_S16SYS, frames * frameBytes, level);
        output += frames * frameBytes;
        remaining -= frames;
        blockOffset += frames;
        if (blockOffset == block.frames) {
            blockOffset = 0;
            ++tail;
        }
    }
    if (initial != tail) {
        consumed.store(tail, std::memory_order_release);
        sceKernelSignalSema(wake, 1);
    }
#if PSP_LOGGING
    if (remaining && (command & 1)) underruns.fetch_add(1, std::memory_order_relaxed);
#endif
}

bool interrupted(unsigned command) {
    return quitting.load(std::memory_order_acquire) || request.load(std::memory_order_acquire) != command;
}

void stream(const Track& track, unsigned command) {
    Decoder decoder(track);
    if (!decoder.open()) return;
    unsigned left = track.samples, skip = track.skip;
    while (!interrupted(command)) {
        const unsigned head = produced.load(std::memory_order_relaxed);
        if (head - consumed.load(std::memory_order_acquire) >= blocks.size()) {
            const int wait = sceKernelWaitSema(wake, 1, nullptr);
            if (wait < 0) {
                error("wait for PCM space", wait);
                return;
            }
            continue;
        }
        if (left == 0) {
            if (!(command & 1) || !decoder.reset()) break;
            left = track.samples;
            skip = track.skip;
#if PSP_LOGGING
            loops.fetch_add(1, std::memory_order_relaxed);
#endif
        }

        SceShort16* pcm = nullptr;
        const int decodedFrames = decoder.decode(pcm);
        if (decodedFrames < 0) break;
        const unsigned trim = std::min(skip, unsigned(decodedFrames));
        skip -= trim;
        const unsigned frames = std::min(left, unsigned(decodedFrames) - trim);
        if (!frames) continue;
        auto& block = blocks[head % blocks.size()];
        block.command = command;
        block.frames = frames;
        std::memcpy(block.pcm.data(), pcm + trim * 2, frames * frameBytes);
        produced.store(head + 1, std::memory_order_release);
        left -= frames;
    }
}

int threadMain(SceSize, void*) {
    Module codec(PSP_MODULE_AV_AVCODEC);
    if (!codec.ready()) {
        error("load AV codec module", codec.code());
        return 0;
    }
    Module mp3(PSP_MODULE_AV_MP3);
    if (!mp3.ready()) {
        error("load MP3 module", mp3.code());
        return 0;
    }
    const int init = sceMp3InitResource();
    if (init < 0) {
        error("initialize decoder resources", init);
        return 0;
    }

    unsigned last = 0;
    while (!quitting.load(std::memory_order_acquire)) {
        const unsigned command = request.load(std::memory_order_acquire);
        if (command == last) {
            const int wait = sceKernelWaitSema(wake, 1, nullptr);
            if (wait < 0) {
                error("wait for playback request", wait);
                break;
            }
            continue;
        }
        last = command;
        const unsigned track = (command & 0xff) >> 1;
        if (track) stream(tracks[track - 1], command);
    }
    const int result = sceMp3TermResource();
    if (result < 0) error("terminate decoder resources", result);
    return 0;
}
} // namespace

const Track* find(std::string_view bankPath) {
    for (const auto& track : tracks)
        if (track.bankPath == bankPath) return &track;
    return nullptr;
}

bool initialize() {
    wake = sceKernelCreateSema("MP3 events", 0, 0, 1, nullptr);
    if (wake < 0) return error("create decoder semaphore", wake);
    const int priority = std::clamp(sceKernelGetThreadCurrentPriority() + 4, 0x20, 0x77);
    worker = sceKernelCreateThread("MP3 decoder", threadMain, priority, stackBytes, PSP_THREAD_ATTR_USER, nullptr);
    const int result = worker < 0 ? worker : sceKernelStartThread(worker, 0, nullptr);
    if (result < 0) {
        if (worker >= 0) sceKernelDeleteThread(worker);
        sceKernelDeleteSema(wake);
        worker = wake = -1;
        return error("start decoder thread", result);
    }
    PspAssets::resident(PspAssets::Kind::Music, sizeof(encoded) + sizeof(decoded) + sizeof(blocks) + stackBytes);
    Mix_HookMusic(mixMusic, nullptr);
    return true;
}

void shutdown() {
    if (worker < 0) return;
    Mix_HookMusic(nullptr, nullptr);
    quitting.store(true, std::memory_order_release);
    sceKernelSignalSema(wake, 1);
    SceUInt timeout = 1000000;
    const int result = sceKernelWaitThreadEnd(worker, &timeout);
    if (result < 0) {
        // The application is exiting. Keep resources alive if a firmware
        // operation is stalled and the kernel has not yet retired the thread.
        error("join decoder thread", result);
    } else {
        sceKernelDeleteThread(worker);
        sceKernelDeleteSema(wake);
        worker = wake = -1;
        PspAssets::resident(PspAssets::Kind::Music, 0);
    }
    report();
}

void play(const Track* track, bool loop) {
    if (wake < 0) return;
    const unsigned index = track ? 1 + (track - tracks) : 0;
    // The upper bits distinguish repeated requests for the same track.
    const unsigned serial = (request.load(std::memory_order_relaxed) & ~0xffu) + 0x100u;
    request.store(serial | (index << 1) | unsigned(loop && track), std::memory_order_release);
    sceKernelSignalSema(wake, 1);
}

void volume(int level) { gain.store(level, std::memory_order_relaxed); }

void report() {
#if PSP_LOGGING
    if (const char* operation = failure.exchange(nullptr, std::memory_order_acq_rel))
        debug << "PSP MP3 " << operation << " error=" << failureCode.load(std::memory_order_relaxed) << '\n';
    static std::uint64_t previous = 0;
    const auto now = sceKernelGetSystemTimeWide();
    if (now - previous < 3000000) return;
    previous = now;
    const auto decoded = decodeCalls.exchange(0, std::memory_order_relaxed);
    const auto bytes = refillBytes.exchange(0, std::memory_order_relaxed);
    const auto repeated = loops.exchange(0, std::memory_order_relaxed);
    const auto gaps = underruns.exchange(0, std::memory_order_relaxed);
    if (decoded || bytes || repeated || gaps) {
        debug << "PSP MP3 decoded=" << decoded << " refill_bytes=" << bytes
              << " loops=" << repeated << " empty_callbacks_while_looping=" << gaps << '\n';
    }
#endif
}

} // namespace PspMp3
