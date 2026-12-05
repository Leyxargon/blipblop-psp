#pragma once

#include <SDL2/SDL.h>

#include <array>

std::array<SDL_FPoint, 4> rotatedSpriteCorners(SDL_Rect destination, SDL_Point pivot, float angle);
inline constexpr std::array rotatedSpriteIndices{0, 1, 2, 0, 2, 3};

int renderRotatedSprite(SDL_Renderer* renderer, SDL_Texture* texture, SDL_Rect source,
                        SDL_Rect destination, SDL_Point pivot, float clockwiseDegrees);
