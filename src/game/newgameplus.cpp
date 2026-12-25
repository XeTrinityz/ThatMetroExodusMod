#include "game/newgameplus.h"

#include <atomic>

#include "game/engine.h"
#include "xt/core/hooks.h"
#include "xt/core/log.h"

namespace tmem::game::newgameplus
{
    namespace
    {
        // The cgame's check for an option: (cgame, option bits, only in a new game plus run). It returns the bits that
        // are on. The level scripts and the clock come through here.
        constexpr const char* AskPattern =
            "48 89 5C 24 10 48 89 6C 24 18 48 89 7C 24 20 41 56 48 83 EC 20 4C 8B 0D ?? ?? ?? ?? 33 DB 41 0F B6 E8 44 8B F2";
        // On the cgame: which DLC the level is, 1 or 2. The check fills it in, and always says no there.
        constexpr std::ptrdiff_t GameDlc = 0xDEE0;

        using AskFn = std::uint64_t(__fastcall*)(std::uintptr_t game, std::uint32_t options, bool onlyInRun);
        AskFn originalAsk = nullptr;
        std::atomic<std::uint32_t> wanted = 0;
        std::atomic<std::uint32_t> logged = 0;

        std::uint64_t __fastcall AskDetour(std::uintptr_t game, std::uint32_t options, bool onlyInRun)
        {
            xt::hooks::Guard guard;
            const auto own = originalAsk(game, options, onlyInRun);
            const std::uint32_t added = wanted & options;
            const auto dlc = Field<std::uint32_t>(game, GameDlc);
            if (!onlyInRun || !added || dlc == 1 || dlc == 2)
                return own;
            if (added & ~logged.fetch_or(added))
                xt::log::Info("new game plus: the level asked for option 0x{:X}, told it's on", added);
            return own | added;
        }
    }

    void Install()
    {
        xt::hooks::CreateAt("new game plus options", AskPattern, &AskDetour, &originalAsk, "the New Game Plus tab won't work");
    }

    void Set(Option option, bool on)
    {
        const auto bit = static_cast<std::uint32_t>(option);
        if (on)
            wanted |= bit;
        else
            wanted &= ~bit;
    }
}
