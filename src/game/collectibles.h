#pragma once

// Diary notes and postcards. The game lists them per chapter in its content scripts, and marks each one found as a bit in
// a named property on the player's profile.
namespace tmem::game::collectibles
{
    enum class Kind
    {
        Notes,
        Postcards,
    };

    // Finds the game's setter and the profile. On the start thread.
    void Install();

    // Game thread. Marks every entry of the kind as found, through the same setter a pickup uses. Ones from chapters not
    // reached yet show up in the journal once you get there. Returns how many were new, or -1 when there's no player
    // or the game's setter wasn't found.
    int CollectAll(Kind kind);
}
