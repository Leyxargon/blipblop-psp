#pragma once

#include <SDL2/SDL.h>

namespace PspView {
enum class Layer { Menu, MenuUi, Cinematic, World, Overlay, HudLeft, HudRight, Timer, NativeUi, FilteredUi, Briefing, BriefingText };
void select(Layer layer);
Layer layer();
void resetCamera();
void follow(int playerY);
void setWorldX(int cameraX);
int cameraTop();
bool screenArtwork();
bool usesGameplayGlyphs();
int worldEdge(int coordinate);
SDL_Rect scaleWorld(SDL_Rect logical);
SDL_Rect map(SDL_Rect logical);
SDL_Rect artwork(SDL_Rect logical, bool native);
}
