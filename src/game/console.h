#pragma once

#include <optional>

// The game's console. Its window is gone from the retail build, but every setting and command is still in its table by
// name, and the game still runs them itself. Game thread only.
namespace tmem::game::console
{
    // Finds the console. On the start thread.
    void Install();

    // Whether the console has a setting or command by this name. The game adds some of them late, with
    // the part they belong to.
    bool Has(const char* name);

    // Runs a command with its arguments, the way the console would. False when there's no such command.
    bool Run(const char* name, const char* arguments);

    // Leaves a command for the console to run between frames, for one that ends the level. False when there's no such
    // command.
    bool Queue(const char* name, const char* arguments);

    // Where a setting keeps its value, or null when there's no such setting. Writing here skips the setting's own range.
    float* Number(const char* name);
    int* Whole(const char* name);
    bool* Flag(const char* name);

    // Holds a number the game keeps in User.cfg, or lets go of it with nothing. The game goes on saving its own value and
    // not this one.
    void Override(const char* name, std::optional<float> value);
}
