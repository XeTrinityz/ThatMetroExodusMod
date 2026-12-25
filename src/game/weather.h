#pragma once

#include <string>
#include <vector>

// The level's weather. Game thread only.
namespace tmem::game::weather
{
    struct Preset
    {
        // The game's own name for it, which Set takes.
        std::string name;
        // Whether it's the weather now, or the one blending in.
        bool current = false;
    };

    // Every whole weather the game has loaded, by name. The ones that only change part of another are left out.
    std::vector<Preset> Presets();

    // Blends over to a preset. The level can still change the weather after. False when the console can't do it.
    bool Set(const std::string& name);
}
