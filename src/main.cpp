#include <windows.h>

#include "game/frame.h"
#include "pages/pages.h"
#include "start.h"
#include "xt/entry.h"

XT_MOD({
    .game = "Metro Exodus",
    .version = MOD_VERSION,
    .download = "https://www.nexusmods.com/metroexodus/mods/158",
    .early = &tmem::start::Early,
    .pages = &tmem::pages::Add,
    .settings = &tmem::pages::AddSettings,
    .start = &tmem::start::Start,
    .stop = &tmem::start::Stop,
    .ticks = {.frame = &tmem::game::frame::Run, .refresh = &tmem::start::Refresh},
});
