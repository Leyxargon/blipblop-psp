#pragma once

#include <SDL2/SDL_mixer.h>
#include <array>
#include <cstdio>
#include <memory>
#include <string_view>
#include <vector>

#include "asset_io.h"

namespace PspMusic {

class Stream {
public:
    ~Stream();
    Mix_Music* open(std::string_view path, bool prepareDecoder = false);
    void service();
    void quiesce();
    unsigned bytes() const;
    bool takeUnderrun();

private:
    static constexpr unsigned pageSize = 96 * 1024;
    struct Page : PspAssets::Job {
        Stream* owner = nullptr;
        std::vector<unsigned char> data;
        std::atomic<bool> reading{false};
        unsigned nextOffset = 0;
        unsigned offset = 0;
        unsigned length = 0;
    };
    static Sint64 SDLCALL size(SDL_RWops* io);
    static Sint64 SDLCALL seek(SDL_RWops* io, Sint64 offset, int from);
    static size_t SDLCALL read(SDL_RWops* io, void* dest, size_t size, size_t count);
    static int SDLCALL close(SDL_RWops* io);
    static Stream& from(SDL_RWops* io);
    static bool refill(PspAssets::Job& job);
    std::size_t readPages(unsigned char* destination, unsigned offset, unsigned length);

    std::FILE* file_ = nullptr;
    std::array<Page, 3> pages_;
    std::atomic<unsigned> cursor_{0};
    std::atomic<bool> underrun_{false};
    unsigned length_ = 0;
    bool prepared_ = false;
};

} // namespace PspMusic
