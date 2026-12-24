#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Handing the player guns. The game never builds a gun from its name. Every gun comes from the level, and a new one is
// only ever a copy of a gun that's already there. So a gun can be given only if one of its kind is in the level.
namespace tmem::game::guns
{
    // One gun of a kind found in the level, to copy from.
    struct Found
    {
        std::string label;
        std::uint32_t id = 0;
        std::uintptr_t entity = 0;
    };

    // Finds the game's copy and take. On the start thread.
    void Install();

    // Game thread, with the registry let go. A gun's name in the menu, or nothing for a gun that isn't a known base gun.
    const char* Label(std::uintptr_t gun);

    // Game thread, every frame while the guns are wanted. One gun of each base kind in the level that the player isn't
    // carrying, sorted by label. A loose one is picked over one someone holds, then the nearest. The search takes many
    // frames, and there's nothing until it's done.
    std::optional<std::vector<Found>> InLevel();

    // Game thread. Copies the gun with its attachments and returns the copy's id, or nothing when the gun is gone or the
    // copy failed. The copy appears where the gun is.
    std::optional<std::uint32_t> Copy(const Found& gun);

    // Game thread. Has the player take the gun through the game's own take, the one scripts hand items over with. It
    // goes into its slot the way a pickup does. False until the gun exists, as a copy can take a frame to appear.
    bool Take(std::uint32_t id);
}
