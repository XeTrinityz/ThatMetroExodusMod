#include "pages/pages.h"

#include "game/window.h"
#include "xt/features/feature.h"

namespace tmem::pages
{
    void AddSettings(xt::catalog::Page& settings)
    {
        // Read from the file as the game starts, before the menu's settings are. Nothing ticks.
        auto* windowed = xt::catalog::Make<xt::Toggle>(game::window::Setting, "Windowed", "Starts the game in a window next time.");
        windowed->preference = true;
        xt::catalog::Add(settings.tabs.front(), "Game", {windowed}).Look("monitor", "blue");
    }
}
