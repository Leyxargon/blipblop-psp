#pragma once

#include <SDL2/SDL.h>

#include <cstdint>
#include <span>
#include <string_view>

namespace PspDecor {

struct Source {
    const void* key = nullptr;
    std::string_view path;
    SDL_Rect crop{};
};

inline constexpr unsigned capacity = 2;

struct Request {
    Source source;
    std::uint64_t deadline;
};

void reserve();
bool staged(Source source);
void invalidateTexture();
bool ready(Source source);
unsigned leadTime();
void prefetch(std::span<const Request> desired);
void stage(SDL_Texture* texture, Source source);
void report();
void observe(int camera, int frontier, int margin, bool locked);
unsigned recoveries();
void close();

} // namespace PspDecor
