#pragma once

#include <SDL2/SDL_mixer.h>
#include <cstdint>

namespace PspMusic {

Mix_Music* loadMusic(SDL_RWops* io, bool prepare);
bool startMusic(Mix_Music* music, bool loop, bool prepared, std::uint64_t requestedAt);
std::uint64_t startActivationRead();
void finishActivationRead(std::uint64_t started, unsigned bytes);
void recordRequest(bool prepared, unsigned elapsed);
void haltMusic();
void audioBlockFinished();
void duplicateHaltAvoided();
void reportActivations();

} // namespace PspMusic
