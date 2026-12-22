#pragma once

#include <limits>
#include <optional>
#include <string>
#include <vector>

// The map pad: its marks, the places they stand for and the level scripts that put them there. Game thread only.
namespace tmem::game::map
{
    // Hooks the loaders of the level scripts' map actions, to record them for RevealMarks and Places, and finds the
    // map's own calls. On the start thread. Only levels loaded after this are recorded.
    void Install();

    // Shows every hidden mark on the map, the way the level scripts do when you find a place. Returns how many it
    // showed, or -1 without a map pad or when the game's call wasn't found.
    int RevealMarks();

    // A place shown on the map: its label and where it is in the world, x and z. The map has no height.
    struct Place
    {
        // The main objective's X is a numbered task mark. Side tasks are named after what they're about.
        enum class Task
        {
            None,
            Side,
            Main,
        };

        std::string label;
        float x = 0;
        float z = 0;
        // The height of the object the mark sits on, or NaN when the mark has only a map position.
        float y = std::numeric_limits<float>::quiet_NaN();
        Task task = Task::None;
    };

    // The places shown on the map for the part of the level you're in, in the map's own order. Empty without a map pad.
    // It resolves every mark's object, so not every frame. `quiet` leaves the log alone.
    std::vector<Place> Places(bool quiet = false);

    // The main objective among the places, or a side task when there's no main one, or nothing.
    std::optional<Place> Objective(const std::vector<Place>& places);

    // The world bounds of the part of the level the map shows: min x y z, then max x y z. Null outside a level.
    const float* Bounds();
}
