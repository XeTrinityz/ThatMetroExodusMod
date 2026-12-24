#pragma once

#include "xt/features/catalog.h"

// Every page of the menu, in the order the rail shows them. The kit adds Settings after them.
namespace tmem::pages
{
    void Add();

    // One per page file.
    void AddPlayer();
    void AddWeapons();
    void AddItems();
    void AddTravel();
    void AddWorld();
    void AddVisuals();
    // Any thread. Whether Hide HUD is on, which hides the markers too.
    bool HudHidden();

    // The mod's own card on the kit's Settings page.
    void AddSettings(xt::catalog::Page& settings);
}
