#include "resources.h"

#include "engine/music_bank.h"

#include <fstream>

#include "asset_io.h"
#include "psp_json.h"
#include "core/asset_path.h"
#include "core/debug.h"
#include "engine/sound.h"
#include "music_activation.h"
#include "perf.h"

namespace {
MusicBank* activeBank = nullptr;
PspMusic::Stream* activeStream = nullptr;
std::unique_ptr<PspMusic::Stream> immediateStream;
constexpr std::size_t musicLimit = 7 * 512 * 1024;
} // namespace

MusicBank::~MusicBank() { clear(); }

bool MusicBank::open(const char* file, bool loop) {
    if (!audio.music()) return true;
    const auto path = asset_path_prefix("mbk", file) + ".json";
    if (path == identity_) {
        loop_ = loop;
        PspAssets::reused(PspAssets::Kind::Music, resident_);
        debug << "PSP Ogg bank reused " << path << " bytes=" << resident_ << '\n';
        return true;
    }
    clear();
    PspResources::Input input(path);
    if (!input) {
        debug << "Cannot open music bank " << path << '\n';
        return false;
    }
    const auto data = PspJson::parse(input);
    if (data["items"].empty()) return false;
    identity_ = path;
    loop_ = loop;
    for (const auto& track : data["items"])
        tracks_.emplace_back(asset_path_prefix("mbk", track.get<std::string>().c_str()));
    return true;
}

bool MusicBank::prepare() {
    if (!audio.music()) return true;
    for (auto& track : tracks_) {
        if (track.music) continue;
        track.stream = std::make_unique<PspMusic::Stream>();
        track.music.reset(track.stream->open(track.path, true));
        if (!track.music || track.stream->bytes() > musicLimit - resident_) return false;
        resident_ += track.stream->bytes();
    }
    return true;
}

void MusicBank::play(int n) {
    if (!audio.music()) return;
    const auto requestedAt = PspPerf::measure();
    if (n < 0 || static_cast<std::size_t>(n) >= tracks_.size()) {
        debug << "Trying to play missing music " << n << '\n';
        PspAssets::usage(PspAssets::Kind::Music, false, true);
        return;
    }

    PspPerf::Scope sample(PspPerf::Phase::Ogg);
    auto& track = tracks_[n];
    if (PspAssets::inGameplay() && !track.music) {
        PspAssets::usage(PspAssets::Kind::Music, false, true);
        throw std::runtime_error("PSP unprepared gameplay music " + track.path);
    }
    Mix_Music* music = track.music.get();
    const bool prepared = music != nullptr;
    if (!prepared) {
        // Release an immediate track before allocating another one.
        stop();
        immediateStream = std::make_unique<PspMusic::Stream>();
        immediate_.reset(immediateStream->open(track.path));
        music = immediate_.get();
    } else if (activeBank) {
        PspMusic::duplicateHaltAvoided();
    }
    const bool played = PspMusic::startMusic(music, loop_, prepared, requestedAt);
    // A successful Mix_PlayMusic has detached the previous decoder under
    // the audio lock. Keep its RWops and pages alive until that point.
    if (!played && activeBank) {
        stop();
    } else if (activeBank && activeBank->immediate_) {
        activeBank->immediate_.reset();
        immediateStream.reset();
    }
    activeBank = nullptr;
    activeStream = nullptr;
    PspAssets::usage(PspAssets::Kind::Music, prepared, !played);
    if (played) {
        activeBank = this;
        activeStream = track.stream ? track.stream.get() : immediateStream.get();
        debug << "PSP Ogg " << track.path << " resident=" << bool(track.music) << '\n';
    } else {
        debug << "Cannot play " << track.path << ": " << Mix_GetError() << '\n';
        immediate_.reset();
        immediateStream.reset();
    }
    PspMusic::recordRequest(prepared, PspPerf::measure() - requestedAt);
}

void MusicBank::stop() {
    if (!audio.music() || !activeBank) return;
    PspMusic::haltMusic();
    activeStream = nullptr;
    activeBank->immediate_.reset();
    immediateStream.reset();
    activeBank = nullptr;
}

void MusicBank::quiesce() {
    if (activeBank == this) stop();
    for (auto& track : tracks_) {
        if (track.stream) track.stream->quiesce();
    }
}

void MusicBank::clear() {
    quiesce();
    tracks_.clear();
    identity_.clear();
    resident_ = 0;
}

void servicePspMusic() {
    if (!activeStream) return;
    if (activeStream->takeUnderrun()) {
        PspAssets::usage(PspAssets::Kind::Music, false, true);
        debug << "PSP Ogg streaming underrun\n";
    }
    activeStream->service();
}
