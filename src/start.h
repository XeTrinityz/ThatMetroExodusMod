#pragma once

// The mod's part of start, of each tick and of unloading. The kit does the rest.
namespace tmem::start
{
    // As the mod loads, before the game makes its window.
    void Early();

    // On the kit's start thread once the menu is up. Checks the game build, finds everything in the game's code and
    // puts in the game-thread hook.
    void Start();

    // Game thread, each tick before the features. Updates the locks.
    void Refresh(bool wanted);

    // At unload, after every feature is put back. Puts back the game's code.
    void Stop();
}
