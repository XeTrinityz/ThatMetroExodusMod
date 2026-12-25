#pragma once

#include <cstdint>

// The game's own cheat switches, left in the EE build without their console commands. They're bits in one flags word
// the game checks where it matters, like before taking damage or using up a medkit. The game also writes the word into
// saves, so a save made with a cheat on brings it back on load.
namespace tmem::game::cheats
{
    enum class Flag : std::uint32_t
    {
        // The player's "can be hurt" check says no.
        PlayerGod = 0x1,
        // Nothing can be hurt, enemies included.
        GlobalGod = 0x2,
        // Enemies still see the player but don't attack.
        NoTarget = 0x4,
        // The gas mask doesn't use up filter time.
        EndlessFilter = 0x80,
        // The player's own invulnerable check. Hits don't land at all.
        PlayerImmortal = 0x400,

        // The game has one bit (0x8) for ammo, throwables and medkits together. Install points each of its checks at
        // one of these instead, so they can be turned on one at a time. Nothing in the game reads the word's top
        // byte past 0x2000000, and a load doesn't bring it back.
        UnlimitedThrowables = 0x4000000,
        UnlimitedMedkits = 0x8000000,
        UnlimitedAmmo = 0x10000000,
    };

    // The bits the mod keeps in step with its options: the dev cheat bits, with or without an option, and the three
    // split ones. The rest of the word is the game's own options and must never be touched: 0x40 g_show_crosshair,
    // 0x100 g_toggle_aim, 0x200 g_show_hitmarks, new game plus from 0x800 to 0x800000, then 0x1000000
    // g_quick_photomode and 0x2000000 g_localizable_signs.
    inline constexpr std::uint32_t OwnedBits =
        0x1 | 0x2 | 0x4 | 0x8 | 0x10 | 0x20 | 0x80 | 0x400 | 0x4000000 | 0x8000000 | 0x10000000;

    // Splits the game's ammo, throwables and medkit checks onto their own bits.
    void Install();

    // Clears the owned bits and puts the game's code back. When the mod unloads.
    void Uninstall();

    // Any thread. Sets the owned bits to exactly `wanted` and leaves the rest of the word alone. `before` gets the owned
    // bits that were set. False if the word wasn't found.
    bool Apply(std::uint32_t wanted, std::uint32_t& before);
    // Game thread. New game plus keeps its weapon set in 0x4000, 0x40000 and 0x80000, and the game writes them into
    // saves. Aurora used those three for the supply options, so a save made with one on says crossbow only, one weapon
    // or my weapons. Outside a new game plus run they mean nothing, and there this clears them.
    void ClearStrayWeaponSet();
}
