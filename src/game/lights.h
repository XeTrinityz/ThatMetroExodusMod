#pragma once

// Lamps, lanterns, candles and fires. Game thread only.
namespace tmem::game::lights
{
    // Finds every class of lamp. On the start thread.
    void Install();

    // Switches every lamp within `range` metres of the player on or off through the lamp's own switch, the one scripts
    // use. Broken ones and anything the player carries are left alone. Returns how many changed, or -1 when the game's
    // lamps weren't found.
    int Set(float range, bool on);
}
