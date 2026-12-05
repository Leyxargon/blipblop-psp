#pragma once

#include "entities/ball.h"
#include "level/world.h"

// The platform updates before the players. Carry riders using the previous
// collision row, then publish the new row for the normal player update.
inline void moveDorkDeck(int layer, int x, int oldY, int newY) {
    auto& terrain = level().terrain;
    const int left = x - 90;
    const int right = x + 140;
    if (oldY != newY) {
        for (auto* player : session().players) {
            if (!player->destroyed && (player->status == STATE_NORMAL || player->status == STATE_WALK) &&
                player->x >= left && player->x < right && player->y == oldY &&
                terrain.platform_y2(player->x, player->y) == layer) {
                player->y = newY;
            }
        }
    }
    for (int i = left; i < right; ++i) terrain.set_platform(layer, i, newY);
}
