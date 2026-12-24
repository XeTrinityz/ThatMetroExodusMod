#pragma once

#include <initializer_list>

namespace xt
{
    class Feature;
}

// Why a row can't be used right now. A row locks for good when something it needs wasn't found in this game build, or
// when the game-thread hook didn't go in. Otherwise it locks while no save is loaded.
namespace tmem::pages::locks
{
    // What a row needs, by the names the game layer looks them up under, like "weapon recoil".
    using Needs = std::initializer_list<const char*>;

    // Sets the row's block.
    void Gameplay(xt::Feature* row, Needs needs = {});

    // Adds console settings or commands to what a row with a lock needs. They're looked for once a save is loaded, and
    // again until they're there, as the game adds some late.
    void Console(const xt::Feature* row, Needs names);

    // Start thread, once everything was looked for. Locks the rows whose needs weren't found.
    void Check(bool hooked);

    // Game thread, each tick. Keeps whether a save is loaded.
    void Refresh();
}
