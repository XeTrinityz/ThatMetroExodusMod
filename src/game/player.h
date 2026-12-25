#pragma once

#include <cstdint>
#include <optional>

// Artyom and what he carries. Game thread only. Every call returns nothing when there's no player, like in menus.
namespace tmem::game::player
{
    // Inventory slot ids, from the game's own slot name table.
    enum class Slot : std::uint8_t
    {
        GasMask = 4,
        Map = 6,
        Filter = 8,
        Charger = 12,
    };

    // The level's player object, which scripts and the profile know the player by, or 0.
    std::uintptr_t Object();

    // The player's entity, which holds health, the inventory and movement, or 0.
    std::uintptr_t Entity();

    // Whether an object is the player, either the player object or its entity.
    bool Is(std::uintptr_t object);

    // The player's inventory, or 0.
    std::uintptr_t Inventory();

    // 0 to 1. The game treats 0 or less as dead.
    float* Health();

    // Hooks the stamina drain that sprinting and jumping go through, and the script actions that slow the player. On the
    // start thread.
    void Install();

    // Game thread. While on, sprinting and jumping don't use stamina. Going off hands the player back the speeds and
    // the allowed moves the level scripts last asked for.
    void SetInfiniteStamina(bool on);

    // Fills stamina, lifts the tired state, and undoes a script's movement slowdown, like the one from running in the
    // gas mask.
    void Rest();

    // The movement keys or buttons held right now, as the game's own bits. Crouch stays set while a crouch toggle is on.
    namespace held
    {
        constexpr std::uint32_t Forward = 0x1;
        constexpr std::uint32_t Back = 0x2;
        constexpr std::uint32_t Left = 0x4;
        constexpr std::uint32_t Right = 0x8;
        constexpr std::uint32_t Crouch = 0x10;
        constexpr std::uint32_t Jump = 0x40;
        constexpr std::uint32_t Sprint = 0x400;
    }
    std::uint32_t HeldMoves();

    // Game thread. Walking, running, sprinting and crouching speed, as a multiple of the game's own. 1 hands them back to
    // the game at its default.
    void SetRunSpeed(float scale);

    // Game thread. How high a jump goes, as a multiple of the game's own. 1 hands it back to the game at its default.
    void SetJumpHeight(float scale);

    // The flashlight and night vision battery as the charger keeps it: the level the charge eases toward, then the
    // charge. Both 0 to 1.
    struct Battery
    {
        float target;
        float charge;
    };
    // Null without a charger.
    Battery* Charger();

    // The map pad, the tablet that holds the level map and its marks, or 0.
    std::uintptr_t MapPad();

    // The gas mask's condition, 0 to 1, or null without a mask.
    float* MaskCondition();

    // The hidden karma that decides the ending: every point the story gave or took so far, added up. Nothing without a
    // player or when the call that adds to it wasn't found.
    std::optional<int> Karma();
    // Gives or takes points the way the level scripts do. The save keeps them.
    bool AddKarma(int points);

    // How many of a counted item are carried. Spare filters count seconds of filter, not filters.
    std::optional<int> Count(Slot slot);
    bool SetCount(Slot slot, int count);
}
