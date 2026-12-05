#include "native_view.h"

#include <algorithm>

namespace PspView {
namespace {
Layer current = Layer::Menu;
// At 3/4 scale the LCD covers 362 2/3 original rows. Align its bottom edge at 480.
constexpr int groundTop = 117;
// Gameplay HUD and time are scaled from the vertical 480-to-272 overlay.
constexpr int overlayHeight = 272;
constexpr int overlayLogicalHeight = 480;
constexpr int hudTenths = 13;
constexpr int timerTenths = 12;
constexpr int cinemaTop = (360 - 272) / 2;
int top = groundTop;
int left = 0;
int nativeLeft = 0;
int nativeTop = (groundTop * 3 + 2) / 4;
bool rising = false;

int rounded(int n, int d) {
    return n >= 0 ? (n + d / 2) / d : -((-n + d / 2) / d);
}

SDL_Point point(int x, int y) {
    const auto overlayScale = [](int coordinate, int tenths) {
        return rounded(coordinate * overlayHeight * tenths, overlayLogicalHeight * 10);
    };
    switch (current) {
    case Layer::Menu:
        return {worldEdge(x), rounded(y * 272, 480)};
    case Layer::MenuUi:
        return {worldEdge(x), worldEdge(y)};
    case Layer::Cinematic:
        return {worldEdge(x), worldEdge(y) - cinemaTop};
    case Layer::World:
        return {worldEdge(x + left) - nativeLeft, worldEdge(y) - nativeTop};
    case Layer::HudLeft:
        return {overlayScale(x, hudTenths), overlayScale(y, hudTenths)};
    case Layer::HudRight:
        return {480 + overlayScale(x - 640, hudTenths), overlayScale(y, hudTenths)};
    case Layer::Timer:
        return {240 + overlayScale(x - 320, timerTenths), overlayScale(y, timerTenths)};
    case Layer::FilteredUi:
    case Layer::NativeUi:
    case Layer::Briefing:
        return {x, y};
    case Layer::BriefingText:
        // A 16-pixel RPG glyph becomes 12 pixels tall in the 15-pixel footer.
        return {worldEdge(x), 258 + worldEdge(y)};
    default:
        return {59 + rounded(x * 362, 640), rounded(y * 272, 480)};
    }
}
}

void select(Layer layer) { current = layer; }
Layer layer() { return current; }
bool screenArtwork() { return current == Layer::Menu || current == Layer::Cinematic; }
bool usesGameplayGlyphs() { return current != Layer::Menu && current != Layer::MenuUi; }
void resetCamera() {
    top = groundTop;
    nativeTop = worldEdge(top);
    setWorldX(0);
    rising = false;
}
int cameraTop() { return top; }

void setWorldX(int cameraX) {
    left = cameraX;
    nativeLeft = worldEdge(cameraX);
}

int worldEdge(int coordinate) { return rounded(coordinate * 3, 4); }

SDL_Rect scaleWorld(SDL_Rect r) {
    const int x = worldEdge(r.x), y = worldEdge(r.y);
    return {x, y, worldEdge(r.x + r.w) - x, worldEdge(r.y + r.h) - y};
}

void follow(int playerY) {
    // Separate entry and exit heights prevent oscillation at the edge of a platform.
    if (playerY <= groundTop + 52) rising = true;
    if (playerY >= groundTop + 80) rising = false;
    const int target = rising ? std::clamp(playerY - 64, 0, groundTop) : groundTop;
    top += std::clamp(target - top, -4, 3);
    nativeTop = worldEdge(top);
}

SDL_Rect map(SDL_Rect r) {
    if (current == Layer::World) {
        const int x = worldEdge(r.x + left);
        const int y = worldEdge(r.y);
        return {x - nativeLeft, y - nativeTop,
                worldEdge(r.x + left + r.w) - x, worldEdge(r.y + r.h) - y};
    }
    const auto a = point(r.x, r.y);
    const auto b = point(r.x + r.w, r.y + r.h);
    return {a.x, a.y, b.x - a.x, b.y - a.y};
}

SDL_Rect artwork(SDL_Rect r, bool native) {
    const auto origin = point(r.x, r.y);
    if (native) return {origin.x, origin.y + (current == Layer::Cinematic ? cinemaTop : 0), 480, 272};
    const int height = worldEdge(r.h);
    // Menu anchors retain their vertical layout. Cinematic tiles share one uniform transform.
    const int top = current == Layer::Menu ? origin.y + (map(r).h - height) / 2 : origin.y;
    return {origin.x, top, worldEdge(r.w), height};
}
}
