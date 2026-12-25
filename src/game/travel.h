#pragma once

#include <optional>

// Where the player is, and moving them. Game thread only.
namespace tmem::game::travel
{
    // Finds the physics scene. On the start thread.
    void Install();

    // The player's world position, x y z, or null without a player.
    float* Position();

    // Moves the player to a world position, x y z, the way the game moves entities itself, physics included.
    bool Teleport(const float* position);

    // Moves the player's body and stops it falling, but leaves where they look alone, and isn't logged. For moving them
    // every frame.
    bool Hold(const float* position);

    // Where to set the player down: a world position, x y z, with y at the surface.
    struct Landing
    {
        float x = 0;
        float y = 0;
        float z = 0;
    };

    // The highest solid ground or roof at x z with room to stand on it and out of the water, or the nearest such spot within
    // 36 metres, or nothing. It can come back empty when it lands in the middle of a physics step, so ask again on a later
    // frame before giving up.
    std::optional<Landing> LandingNear(float x, float z);

    // The ground at or under the first thing in the way along `forward` from the player's eyes, up to `reach` metres off,
    // or nothing when there's none or no room to stand on it. It can miss in a physics step the same way.
    std::optional<Landing> LandingAhead(const float* forward, float reach);
}
