#include "game/cheats.h"

#include <array>
#include <cstring>
#include <vector>
#include <windows.h>

#include "xt/core/log.h"
#include "xt/core/patch.h"
#include "xt/core/scan.h"
#include "game/engine.h"
#include "game/player.h"

namespace tmem::game::cheats
{
    namespace
    {
        // The player's "can be hurt" check: `test byte ptr [flags], 1` then the pause flag.
        constexpr const char* FlagsPattern = "F6 05 ?? ?? ?? ?? 01 74 0C 80 3D ?? ?? ?? ?? 00 75 03 33 C0 C3 B8 01 00 00 00 C3";

        volatile LONG* Flags()
        {
            static volatile LONG* const flags = [] {
                const auto at = Need("cheat flags", FlagsPattern, "the cheat options are off");
                return at ? reinterpret_cast<volatile LONG*>(xt::scan::Rip(at, 2, 7)) : nullptr;
            }();
            return flags;
        }

        // A `test byte ptr [flags], 8` the game uses for unlimited supplies, and the bit it should test instead.
        struct Site
        {
            const char* name;
            const char* pattern;
            Flag flag;
        };
        constexpr Site Sites[] = {
            {"ammo check", "F6 05 ?? ?? ?? ?? 08 75 ?? 48 8D B9 80 01 00 00", Flag::UnlimitedAmmo},
            {"ammo check 2", "F6 05 ?? ?? ?? ?? 08 75 ?? 48 8D BB 80 01 00 00", Flag::UnlimitedAmmo},
            {"throwable use", "F6 05 ?? ?? ?? ?? 08 75 ?? 48 8B 01 FF 90 88 00 00 00", Flag::UnlimitedThrowables},
            {"medkit use", "F6 05 ?? ?? ?? ?? 08 75 ?? FF 89 ?? ?? 00 00", Flag::UnlimitedMedkits},
            {"medkit use 2", "F6 05 ?? ?? ?? ?? 08 48 8D 5E F8 0F 28 7C 24", Flag::UnlimitedMedkits},
        };
        // `test byte ptr [rip+disp32], imm8`.
        constexpr size_t TestLength = 7;

        struct Patched
        {
            std::uint8_t* at;
            std::array<std::uint8_t, TestLength> original;
        };
        std::vector<Patched> patched;

        constexpr std::uint32_t WeaponSetBits = 0x4000 | 0x40000 | 0x80000;
        // A byte on the player's entity, set in a new game plus run. The game's own check for a new game plus option
        // asks for it.
        constexpr std::ptrdiff_t EntityNewGamePlus = 0x39B9;
    }

    void Install()
    {
        const auto flags = reinterpret_cast<std::uintptr_t>(Flags());
        if (!flags)
            return;
        for (const auto& site : Sites)
        {
            auto* at = reinterpret_cast<std::uint8_t*>(Need(site.name, site.pattern, "that part of its option won't work"));
            if (!at)
                continue;
            // A match that doesn't read the flags word isn't the check we mean, so it's left alone.
            if (xt::scan::Rip(reinterpret_cast<std::uintptr_t>(at), 2, TestLength) != flags)
            {
                xt::log::Warn("cheats: {} reads another word, that part of its option won't work", site.name);
                continue;
            }
            const auto bit = static_cast<std::uint32_t>(site.flag);
            int byte = 0;
            while ((bit >> (8 * byte)) > 0xFF)
                ++byte;

            Patched saved{at, {}};
            std::memcpy(saved.original.data(), at, TestLength);
            std::array<std::uint8_t, TestLength> bytes = saved.original;
            std::int32_t displacement;
            std::memcpy(&displacement, bytes.data() + 2, sizeof(displacement));
            displacement += byte;
            std::memcpy(bytes.data() + 2, &displacement, sizeof(displacement));
            bytes[6] = static_cast<std::uint8_t>(bit >> (8 * byte));
            xt::patch::Write(at, bytes.data(), TestLength);
            patched.push_back(saved);
        }
        xt::log::Info("cheats: {} of {} supply checks split", patched.size(), std::size(Sites));
    }

    void Uninstall()
    {
        std::uint32_t before = 0;
        Apply(0, before);
        for (const auto& each : patched)
            xt::patch::Write(each.at, each.original.data(), TestLength);
        patched.clear();
    }

    void ClearStrayWeaponSet()
    {
        volatile LONG* flags = Flags();
        // The player's loader reads the byte from the save, so it's only asked once the level is being played.
        const auto entity = Running() ? player::Entity() : 0;
        if (!flags || !entity || Field<std::uint8_t>(entity, EntityNewGamePlus))
            return;
        if (!(static_cast<std::uint32_t>(*flags) & WeaponSetBits))
            return;
        InterlockedAnd(flags, ~static_cast<LONG>(WeaponSetBits));
        xt::log::Info("cheats: cleared a new game plus weapon set from a save that isn't new game plus");
    }

    bool Apply(std::uint32_t wanted, std::uint32_t& before)
    {
        volatile LONG* flags = Flags();
        if (!flags)
            return false;
        // The game writes other bits of the word itself, so only the owned bits change, in one exchange.
        LONG current = *flags;
        for (;;)
        {
            const LONG target = static_cast<LONG>((static_cast<std::uint32_t>(current) & ~OwnedBits) | (wanted & OwnedBits));
            if (target == current)
                break;
            const LONG seen = InterlockedCompareExchange(flags, target, current);
            if (seen == current)
                break;
            current = seen;
        }
        before = static_cast<std::uint32_t>(current) & OwnedBits;
        return true;
    }
}
