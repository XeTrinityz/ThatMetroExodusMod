#pragma once

// The game's window. EE forces fullscreen at every start, whatever user.cfg says, so windowed needs a hook on the
// function that makes the window.
namespace tmem::game::window
{
    // Where settings.toml keeps the Windowed row.
    inline constexpr const char* Setting = "settings.game.windowed";

    // As the mod loads, before the game makes its window. Does nothing unless Windowed is on in settings.toml, or once
    // the window exists, as it only matters when the window is made.
    void Early();
}
