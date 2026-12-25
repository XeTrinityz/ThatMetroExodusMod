#pragma once

#include <cstdint>

// The options of a new game plus run, for any run. The game keeps the chosen ones in the save. These only change what
// it answers when the level or an enemy asks for one, so nothing goes into a save. Any thread.
namespace tmem::game::newgameplus
{
    // The game has three more for the weapon you start with, which it only reads as a run begins, and iron mode, which
    // it marks saves with. No level was seen asking for developer comments, 0x8000.
    enum class Option : std::uint32_t
    {
        ArmoredEnemies = 0x800,
        BackpackLimit = 0x1000,
        BadWeather = 0x2000,
        Grenadiers = 0x10000,
        Radiation = 0x100000,
        RealTimeWeather = 0x200000,
        SneakyCombat = 0x400000,
        ToughCreatures = 0x800000,
    };

    // Hooks the game's question. On the start thread.
    void Install();

    void Set(Option option, bool on);
}
