#include "resources.h"

#include "engine/sound.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string_view>

#include "asset_io.h"
#include "core/debug.h"
#include "engine/sound_bank.h"
#if PSP_MEDIA_ENGINE
#include "mp3_player.h"
#else
#include "music_activation.h"
#endif
#include "pcm_layout.h"
#include "pcm_mix.h"
#include "perf.h"

// SDL_mixer 2.8.2 exports these in the PSP static library. Use its own
// device lock to serialize voice changes with the postmix callback.
extern "C" void Mix_LockAudio();
extern "C" void Mix_UnlockAudio();

Audio audio;

namespace {

constexpr unsigned pcmBytes = pcmCapacity[0] + pcmCapacity[1] + pcmCapacity[2];
static_assert(pcmBytes <= 4 * 1024 * 1024, "Review the PSP-1000 PCM budget");
std::unique_ptr<void, decltype(&std::free)> pool{nullptr, std::free};
std::size_t resident = 0;
std::array<const SoundBank*, 3> owners{};

struct Voice {
    const Sound* owner = nullptr;
    const Sint16* samples = nullptr;
    unsigned cursor = 0, frames = 0, channels = 0;
    bool loop = false;
};
std::array<Voice, MIX_CHANNELS> voices{};
std::atomic<int> effectsVolume{10};
static_assert(std::atomic<int>::is_always_lock_free);

struct AudioLock {
    AudioLock() { Mix_LockAudio(); }
    ~AudioLock() { Mix_UnlockAudio(); }
};

void SDLCALL mixEffects(void*, Uint8* output, int bytes) {
    auto* stereo = reinterpret_cast<Sint16*>(output);
    const unsigned frames = bytes / (2 * sizeof(Sint16));
    const int level = effectsVolume.load(std::memory_order_relaxed);
    for (auto& voice : voices) {
        if (!voice.owner) continue;
        unsigned offset = 0;
        while (offset < frames) {
            const auto n = std::min(frames - offset, voice.frames - voice.cursor);
            if (level != 0) {
                auto* destination = stereo + offset * 2;
                const auto* source = voice.samples + voice.cursor * voice.channels;
                if (level == 10) PspPcm::mix(destination, source, n, voice.channels);
                else PspPcm::mixAttenuated(destination, source, n, voice.channels, level);
            }
            offset += n;
            voice.cursor += n;
            if (voice.cursor == voice.frames) {
                if (!voice.loop) {
                    voice = {};
                    break;
                }
                voice.cursor = 0;
            }
        }
    }
#if !PSP_MEDIA_ENGINE
    PspMusic::audioBlockFinished();
#endif
}

std::uint32_t word(const unsigned char* data) {
    return data[0] | (std::uint32_t(data[1]) << 8) |
           (std::uint32_t(data[2]) << 16) | (std::uint32_t(data[3]) << 24);
}

} // namespace

bool Audio::init() {
#if !PSP_MEDIA_ENGINE
    if ((Mix_Init(MIX_INIT_OGG) & MIX_INIT_OGG) == 0) debug << "Mix_Init: " << Mix_GetError() << '\n';
#endif
    if (Mix_OpenAudioDevice(44100, AUDIO_S16LSB, 2, 1024, nullptr, 0) < 0) {
        debug << "Mix_OpenAudio: " << Mix_GetError() << '\n';
        music_ = sound_ = false;
        return false;
    }
    pool.reset(PspAssets::allocatePool(PspAssets::Kind::Pcm, "pcm", pcmBytes));
    Mix_AllocateChannels(0);
    Mix_SetPostMix(mixEffects, nullptr);
#if PSP_MEDIA_ENGINE
    if (music_) PspMp3::initialize();
#endif
    return true;
}

void Audio::applyMusicVolume() {
    // SDL_mixer uses integer volume steps. Round only after applying the gain.
    constexpr int PAUSE_MUSIC_GAIN_PERCENT = 50;
    const int percent = musicPaused_ ? PAUSE_MUSIC_GAIN_PERCENT : 100;
    const int gain = (musicLevel_ * MIX_MAX_VOLUME * percent + 500) / 1000;
#if PSP_MEDIA_ENGINE
    if (music_) PspMp3::volume(gain);
#else
    if (music_) Mix_VolumeMusic(gain);
#endif
}

void Audio::setMusicVolume(int level) {
    musicLevel_ = std::clamp(level, 0, 10);
    applyMusicVolume();
}

void Audio::setMusicPaused(bool paused) {
    if (musicPaused_ == paused) return;
    musicPaused_ = paused;
    applyMusicVolume();
}

void Audio::setEffectsVolume(int level) {
    effectsVolume.store(std::clamp(level, 0, 10), std::memory_order_relaxed);
}

void Audio::shutdown() {
    if (!sound_) return;
#if PSP_MEDIA_ENGINE
    PspMp3::shutdown();
#endif
    Mix_SetPostMix(nullptr, nullptr);
    Mix_CloseAudio();
    Mix_Quit();
}

void Sound::play(int flags) {
    const bool loop = (flags & SOUND_LOOP) != 0;
    if (loop && loop_count_) {
        ++loop_count_;
        return;
    }
    const bool ready = samples_ && frames_;
    PspAssets::usage(PspAssets::Kind::Pcm, ready, !ready);
    if (!ready) return;
    AudioLock lock;
    const auto free = std::find_if(voices.begin(), voices.end(), [](const auto& v) { return !v.owner; });
    channel_ = -1;
    if (free == voices.end()) return;
    *free = {this, samples_, 0, frames_, channels_, loop};
    channel_ = free - voices.begin();
    if (loop) loop_count_ = 1;
}

void Sound::stop() {
    AudioLock lock;
    if (channel_ < 0 || (loop_count_ > 0 && --loop_count_ > 0)) return;
    if (voices[channel_].owner == this) voices[channel_] = {};
    channel_ = -1;
}

SoundBank::~SoundBank() { clear(); }

void SoundBank::quiesce() {
    if (!count_) return;
    AudioLock lock;
    for (unsigned i = 0; i < count_; ++i) {
        auto& sound = tab_[i];
        for (auto& voice : voices) {
            if (voice.owner == &sound) voice = {};
        }
        sound.channel_ = -1;
        sound.loop_count_ = 0;
    }
}

void SoundBank::clear() {
    if (!count_) return;
    quiesce();
    owners[static_cast<unsigned>(region_)] = nullptr;
    count_ = 0;
    identity_[0] = '\0';
    resident -= bytes_;
    bytes_ = 0;
    PspAssets::resident(PspAssets::Kind::Pcm, resident);
    PspAssets::evicted(PspAssets::Kind::Pcm);
}

bool SoundBank::loadSFX(const char* filename, Region region) {
    if (!audio.sound()) return true;
    std::string_view name(filename);
    if (name.starts_with("sfx/")) name.remove_prefix(4);
    if (name.empty()) {
        clear();
        return true;
    }
    if (name.size() >= identity_.size()) return false;
    if (count_ && name == identity_.data() && region == region_) {
        PspAssets::reused(PspAssets::Kind::Pcm, bytes_);
        debug << "PSP PCM reused " << name << " bytes=" << bytes_ << '\n';
        return true;
    }
    clear();
    if (PspAssets::inGameplay()) return false;
    PspPerf::Scope elapsed(PspPerf::Phase::Pcm);
    const auto started = PspPerf::measure();
    char path[96];
    std::snprintf(path, sizeof(path), "assets/psp-cache/sfx/%.*s.pcm", static_cast<int>(name.size()), name.data());
    std::unique_ptr<std::FILE, decltype(&std::fclose)> file(pspOpenResource(path), std::fclose);
    if (!file) return false;

    std::array<unsigned char, 8> header;
    if (std::fread(header.data(), 1, header.size(), file.get()) != header.size() ||
        std::memcmp(header.data(), "BBP3", 4) != 0) return false;
    const auto count = word(header.data() + 4);
    if (!count || count > tab_.size()) return false;
    constexpr unsigned entryBytes = 12;
    std::array<unsigned char, maxClips * entryBytes> index;
    if (std::fread(index.data(), entryBytes, count, file.get()) != count) return false;

    const unsigned slice = static_cast<unsigned>(region);
    const unsigned base = slice == 2 ? pcmCapacity[0] + pcmCapacity[1] : slice == 1 ? pcmCapacity[0] : 0;
    const auto capacity = pcmCapacity[slice];
    if (owners[slice]) return false;
    auto* destination = reinterpret_cast<unsigned char*>(pool.get()) + base;
    std::uint32_t payload = 0;
    for (unsigned i = 0; i < count; ++i) {
        const auto* entry = index.data() + i * entryBytes;
        const auto offset = word(entry);
        const auto frames = word(entry + 4);
        const auto channels = word(entry + 8);
        if (offset % 2 || offset >= capacity || !frames || (channels != 1 && channels != 2) ||
            frames > (capacity - offset) / (2 * channels)) {
            PspAssets::checkpoint("pcm budget or format rejected", path, offset);
            return false;
        }
        payload = std::max(payload, offset + frames * 2 * channels);
    }
    if (std::fread(destination, 1, payload, file.get()) != payload ||
        std::fgetc(file.get()) != EOF || std::ferror(file.get())) return false;

    for (unsigned i = 0; i < count; ++i) {
        const auto* entry = index.data() + i * entryBytes;
        tab_[i] = {};
        tab_[i].samples_ = reinterpret_cast<const Sint16*>(destination + word(entry));
        tab_[i].frames_ = word(entry + 4);
        tab_[i].channels_ = word(entry + 8);
    }
    std::memcpy(identity_.data(), name.data(), name.size());
    identity_[name.size()] = '\0';
    owners[slice] = this;
    region_ = region;
    bytes_ = payload;
    count_ = count;
    resident += payload;
    PspAssets::resident(PspAssets::Kind::Pcm, resident);
    PspAssets::mainRead(PspAssets::Kind::Pcm, 1, payload + header.size() + entryBytes * count, started);
    debug << "PSP PCM bank " << filename << " bytes=" << payload << " resident=" << resident << '\n';
    return true;
}

void SoundBank::play(int n, int flags) {
    if (!audio.sound()) return;
    if (static_cast<unsigned>(n) >= count_) {
        PspAssets::usage(PspAssets::Kind::Pcm, false, true);
        debug << "PSP PCM unavailable slot=" << n << '\n';
        return;
    }
    tab_[n].play(flags);
}

void SoundBank::stop(int n) {
    if (static_cast<unsigned>(n) < count_) tab_[n].stop();
}
