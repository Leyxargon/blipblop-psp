#include "rotated_sprite.h"

#include <array>
#include <cmath>
#include <numbers>

std::array<SDL_FPoint, 4> rotatedSpriteCorners(SDL_Rect destination, SDL_Point pivot, float angle) {
    const float radians = angle * (std::numbers::pi_v<float> / 180.0f);
    float cosine, sine;
    const float quarterTurns = angle / 90.0f;
    const int quadrant = static_cast<int>(quarterTurns);
    if (quarterTurns == static_cast<float>(quadrant)) {
        constexpr std::array cosines{1.0f, 0.0f, -1.0f, 0.0f};
        constexpr std::array sines{0.0f, 1.0f, 0.0f, -1.0f};
        const int index = (quadrant + 4) % 4;
        cosine = cosines[index];
        sine = sines[index];
    } else {
        cosine = std::cos(radians);
        sine = std::sin(radians);
    }
    const float centerX = destination.x + pivot.x;
    const float centerY = destination.y + pivot.y;
    const auto corner = [&](int x, int y) -> SDL_FPoint {
        const float dx = x - pivot.x;
        const float dy = y - pivot.y;
        return {std::round(centerX + dx * cosine - dy * sine),
                std::round(centerY + dx * sine + dy * cosine)};
    };
    return {corner(0, 0), corner(destination.w, 0), corner(destination.w, destination.h), corner(0, destination.h)};
}

int renderRotatedSprite(SDL_Renderer* renderer, SDL_Texture* texture, SDL_Rect source,
                        SDL_Rect destination, SDL_Point pivot, float clockwiseDegrees) {
    if (destination.w <= 0 || destination.h <= 0) return 0;

    SDL_Rect bounds{};
    if (SDL_QueryTexture(texture, nullptr, nullptr, &bounds.w, &bounds.h) < 0) return -1;
    if (!SDL_IntersectRect(&source, &bounds, &source)) return 0;

    const float angle = std::fmod(clockwiseDegrees, 360.0f);
    if (angle == 0.0f) return SDL_RenderCopy(renderer, texture, &source, &destination);
    const auto corners = rotatedSpriteCorners(destination, pivot, angle);
    SDL_Color color{};
    if (SDL_GetTextureColorMod(texture, &color.r, &color.g, &color.b) < 0 ||
        SDL_GetTextureAlphaMod(texture, &color.a) < 0) return -1;

    const auto texel = [](int pixel, int extent) {
        // The software renderer truncates the normalized coordinates back to integer texels.
        return pixel == extent ? 1.0f : (static_cast<float>(pixel) + 0.25f) / extent;
    };
    const auto vertex = [&](unsigned i, int u, int v) -> SDL_Vertex {
        return {corners[i], color, {texel(u, bounds.w), texel(v, bounds.h)}};
    };
    const int right = source.x + source.w;
    const int bottom = source.y + source.h;
    const std::array vertices{
        vertex(0, source.x, source.y), vertex(1, right, source.y),
        vertex(2, right, bottom), vertex(3, source.x, bottom),
    };
    return SDL_RenderGeometry(renderer, texture, vertices.data(), vertices.size(),
                              rotatedSpriteIndices.data(), rotatedSpriteIndices.size());
}
