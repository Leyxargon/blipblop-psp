#pragma once

#include <SDL2/SDL.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdint>

#include "core/debug.h"
#include "perf.h"

namespace PspWorldProfile {

enum Layer {
    Scroll, StaticBg, AnimatedBg, Bubbles, Platforms, Splatter, Gore, Enemies, Shots,
    Bonuses, Players, Vehicles, Impacts, Cows, Weather, Foreground, Water, Hud, Text,
    LayerCount
};

struct Work {
    unsigned cpu = 0, entities = 0, culled = 0, software = 0, blended = 0, scaled = 0, clippedScale = 0;
    unsigned visible = 0, materialized = 0, ge = 0, uploads = 0, bytes = 0;
    unsigned fused = 0, native = 0, temporariesAvoided = 0, fill = 0, darken = 0;
    std::uint64_t scaledArea = 0, offscreenPixels = 0;
};

inline std::array<Work, LayerCount> layers{};
inline Work* active = nullptr;
inline unsigned ordinal = 0, samples = 0, sharedTime = 0, totalTime = 0;
inline bool sampling = false;

class Frame {
public:
    Frame() : started_(PSP_LOGGING && (ordinal++ % 32 == 0 || PspPerf::followSlowFrame()) ? PspPerf::measure() : 0) {
        if constexpr (!PSP_LOGGING) return;
        sampling = started_ != 0;
        if (PSP_LOGGING && sampling) {
            ++samples;
            sharedTime = 0;
        }
    }
    ~Frame() {
        if (PSP_LOGGING && sampling) totalTime += static_cast<unsigned>(PspPerf::measure() - started_);
        if constexpr (PSP_LOGGING) sampling = false;
    }
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;

private:
    std::uint64_t started_;
};

class Scope {
public:
    explicit Scope(Layer layer, unsigned entities = 0) : started_(sampling ? PspPerf::measure() : 0) {
        if (PSP_LOGGING && sampling) {
            active = &layers[layer];
            active->entities += entities;
            shared_ = sharedTime;
        }
    }
    ~Scope() {
        if (PSP_LOGGING && active) {
            const auto elapsed = static_cast<unsigned>(PspPerf::measure() - started_);
            const auto cpu = elapsed - std::min(elapsed, sharedTime - shared_);
            active->cpu += cpu;
            if (active == &layers[Splatter]) PspPerf::particleDraw(cpu);
            active = nullptr;
        }
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    std::uint64_t started_;
    unsigned shared_ = 0;
};

inline void shared(std::uint64_t duration) {
    if (PSP_LOGGING && sampling) sharedTime += static_cast<unsigned>(duration);
}

inline void culled() { if (PSP_LOGGING && active) ++active->culled; }
inline void materialized() { if (PSP_LOGGING && active) ++active->materialized; }
inline void nativeBlit() { if (PSP_LOGGING && active) ++active->native; }
inline void ge() { if (PSP_LOGGING && active) ++active->ge; }
inline void fused(unsigned offscreen) {
    if (PSP_LOGGING && active) {
        ++active->fused;
        active->offscreenPixels += offscreen;
        active->temporariesAvoided += offscreen != 0;
    }
}
inline void upload(unsigned bytes) {
    if (PSP_LOGGING && active) {
        ++active->uploads;
        active->bytes += bytes;
    }
}

inline void software(SDL_Rect source, SDL_Rect destination, int width, int height,
                     SDL_Texture* texture, bool blend = false) {
    if (!PSP_LOGGING || !active) return;
    const SDL_Rect frame{0, 0, width, height};
    SDL_Rect visible{};
    ++active->software;
    if (texture && !blend) {
        SDL_BlendMode mode = SDL_BLENDMODE_NONE;
        SDL_GetTextureBlendMode(texture, &mode);
        blend = mode != SDL_BLENDMODE_NONE;
    }
    active->blended += blend;
    if (SDL_IntersectRect(&frame, &destination, &visible))
        active->visible += static_cast<unsigned>(visible.w * visible.h);
    if (source.w != destination.w || source.h != destination.h) {
        ++active->scaled;
        if (destination.w > 0 && destination.h > 0)
            active->scaledArea += static_cast<std::uint64_t>(destination.w) * destination.h;
        active->clippedScale += destination.w != visible.w || destination.h != visible.h;
    }
}

inline void solid(bool blend) {
    if (!PSP_LOGGING || !active) return;
    if (blend) ++active->darken;
    else ++active->fill;
}

inline void report() {
    if (!PSP_LOGGING || !samples) return;
    constexpr std::array names{"scroll", "static_bg", "animated_bg", "bubbles", "platforms", "splatter",
                               "gore", "enemies", "shots", "bonuses", "players", "vehicles", "impacts", "cows",
                               "weather", "foreground", "water", "hud", "text"};
    static_assert(names.size() == layers.size());
    char line[496];
    std::snprintf(line, sizeof(line), "PSP world samples=%u total_us=%u\n", samples, totalTime);
    debug << line;
    for (unsigned i = 0; i < layers.size(); ++i) {
        const auto& w = layers[i];
        if (!(w.cpu || w.entities || w.culled || w.software || w.ge)) continue;
        std::snprintf(line, sizeof(line),
            "PSP world_%s cpu_us=%u entities=%u culled=%u sw=%u blended=%u visible=%u scaled=%u scaled_area=%llu clipped_scale=%u "
            "materialize=%u ge=%u uploads=%u atlas_bytes=%u fused=%u native=%u offscreen_pixels=%llu temp_avoided=%u fill=%u darken=%u\n",
            names[i], w.cpu, w.entities, w.culled, w.software, w.blended, w.visible, w.scaled,
            static_cast<unsigned long long>(w.scaledArea), w.clippedScale, w.materialized, w.ge, w.uploads,
            w.bytes, w.fused, w.native, static_cast<unsigned long long>(w.offscreenPixels), w.temporariesAvoided, w.fill, w.darken);
        debug << line;
    }
    layers = {};
    samples = totalTime = 0;
}

} // namespace PspWorldProfile
