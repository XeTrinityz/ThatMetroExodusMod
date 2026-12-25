#pragma once

#include <optional>

// Crafting resources: materials and chemicals, carried as two counted items in the player's inventory.
namespace tmem::game::resources
{
    // The item type ids the game gives them.
    enum class Kind : int
    {
        Materials = 13,
        Chemicals = 14,
    };

    // Hooks the inventory's resource change, which crafting spends through. On the start thread.
    void Install();

    // Any thread. While on, crafting takes nothing. Pickups still add.
    void SetFreeCrafting(bool on);

    // Game thread. How many are carried, or nothing before the backpack has any.
    std::optional<int> Count(Kind kind);

    // Game thread. Through the game's own setter, so the HUD shows the change. False when it couldn't.
    bool Add(Kind kind, int amount);
}
