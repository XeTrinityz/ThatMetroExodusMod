#pragma once

#include <cstdint>
#include <string>

// Weapon attachments. The game lists every item type in one table on the cgame, and keeps the upgrades the player has
// collected in a map on the player, keyed by item type.
namespace tmem::game::upgrades
{
    // Finds the game's add. On the start thread.
    void Install();

    // Game thread. Adds one of every weapon attachment the player doesn't have yet, through the game's own add. DLC parts
    // are left out. Returns how many were added, or -1 when there's no player or the game's add wasn't found.
    int GiveAllAttachments();

    // Game thread. The name the item type table gives a type, like "ak74", or empty when it isn't in the table.
    std::string ItemName(std::uint16_t type);
}
