#pragma once

#include <SDL2/SDL.h>

#include <cstdint>

namespace PspGameplayGe {

void configure(SDL_Renderer* renderer, std::uint8_t* vram, unsigned edramBytes, int frameBytes);
void invalidateAtlas();
void prepareOskTarget(int frame, int pitch);
void toggle();
void begin();
bool pending();
void discardPending();
// A loader denotes an immutable packed ABGR sprite with owned texture state.
// Ordinary SDL sources supply their current texture and readable surface.
struct Image {
    std::uint32_t& identity;
    SDL_Texture* texture = nullptr;
    const SDL_Surface* pixels = nullptr;
    int width = 0, height = 0;
    void* owner = nullptr;
    const SDL_Surface* (*load)(void*) = nullptr;
};

bool active();
bool record(Image image, SDL_Rect source, SDL_Rect destination);
bool recordRotated(Image image, SDL_Rect source, SDL_Rect destination,
                   SDL_Point pivot, float clockwiseDegrees);
void submit(int frame, int pitch);
bool canWarpWater();
void warpWater(int frame, int pitch, int phase, bool basePreserved);
void endFrame(bool present);

}  // namespace PspGameplayGe
