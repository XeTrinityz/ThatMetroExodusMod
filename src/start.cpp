#include "start.h"

#include <windows.h>

#include "game/cheats.h"
#include "game/collectibles.h"
#include "game/console.h"
#include "game/engine.h"
#include "game/entities.h"
#include "game/guns.h"
#include "game/lights.h"
#include "game/map.h"
#include "game/newgameplus.h"
#include "game/player.h"
#include "game/resources.h"
#include "game/travel.h"
#include "game/upgrades.h"
#include "game/weapons.h"
#include "game/window.h"
#include "game/world.h"
#include "pages/locks.h"
#include "xt/core/log.h"
#include "xt/core/scan.h"
#include "xt/ui/markers.h"

namespace tmem::start
{
    namespace
    {
        // PE timestamp of the MetroExodus.exe this build was made for, Enhanced Edition 2.0.0.1.
        constexpr DWORD TargetTimestamp = 0x6A9046B0;

        void LogGameBuild()
        {
            const auto* base = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
            const DWORD timestamp = nt->FileHeader.TimeDateStamp;
            if (timestamp == TargetTimestamp)
                xt::log::Info("game build 0x{:08X} match", timestamp);
            else
                xt::log::Warn("game build 0x{:08X} mismatch, made for 0x{:08X}", timestamp, TargetTimestamp);
        }
    }

    void Early()
    {
        game::window::Early();
    }

    void Start()
    {
        LogGameBuild();
        game::Init();
        game::entities::Install();
        game::cheats::Install();
        game::console::Install();
        game::resources::Install();
        game::weapons::Install();
        game::player::Install();
        game::map::Install();
        game::guns::Install();
        game::upgrades::Install();
        game::collectibles::Install();
        game::lights::Install();
        game::travel::Install();
        game::world::Install();
        game::newgameplus::Install();
        const bool hooked = game::Hook();

        const auto tally = xt::scan::Needed();
        if (tally.missed == 0 && hooked)
            xt::log::Info("selftest: passed, {} of {} found", tally.needed, tally.needed);
        else
            xt::log::Warn("selftest: failed, {} of {} not found{}", tally.missed, tally.needed, hooked ? "" : ", no game hook");
        pages::locks::Check(hooked);
    }

    void Refresh(bool)
    {
        pages::locks::Refresh();
    }

    void Stop()
    {
        xt::markers::Clear();
        game::weapons::Uninstall();
        game::cheats::Uninstall();
    }
}
