#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// The world around the player. Game thread only.
namespace tmem::game::world
{
    // Finds the camera and the time scale. On the start thread.
    void Install();

    // The engine multiplies four factors into the game's time scale. This is the last one, which only the engine's
    // resets touch, so it's free for us. 1 is normal speed. Null if it wasn't found.
    float* SpeedFactor();

    // The hour on the level's clock, from 0 up to 24, or nothing without a level.
    std::optional<float> TimeOfDay();
    // Moves the clock on to the next time it's that hour, with the call the level scripts set the time with. False
    // without a level or when the call wasn't found.
    bool SetTimeOfDay(float hour);
    // Which way the camera looks, x y z, as of the last frame drawn. Null if it wasn't found.
    const float* CameraForward();

    // Where a world position lands on screen, x and y from 0 to 1 across it, or false when it's behind the camera, off
    // screen or no level is being played. Any thread: it only reads the camera the renderer keeps, which changes once a
    // frame.
    bool Project(const float* position, float& x, float& y);

    // Something worth marking: which entity, where it is, how far from the player and its health, 0 to 1.
    struct Seen
    {
        std::uint32_t id = 0;
        std::uintptr_t entity = 0;
        float position[3] = {};
        float distance = 0;
        float health = 0;
    };

    // The living people and creatures within `range` metres of the player, on the other side or on the player's own.
    // Those with no side are neither, and those not in the world yet are left out. Walks every entity, so not every frame.
    std::vector<Seen> Creatures(float range, bool enemies);

    // Loot lying free in the world within `range` metres of the player, with what kind it is, like "Supplies" or "Ammo".
    // Walks every entity, so not every frame.
    struct Loot
    {
        Seen seen;
        std::string kind;
    };
    std::vector<Loot> LootNear(float range);

    // Every gun in the level that the player isn't carrying, lying around or held by someone. `free` when it lies loose.
    // Walks every entity, so not every frame.
    struct Gun
    {
        Seen seen;
        bool free = false;
    };
    std::vector<Gun> Guns();

    // Re-reads where each one is now, how far and how hurt, cheaply, for every frame between walks. Drops any that are
    // gone or dead.
    void Follow(std::vector<Seen>& seen);
}
