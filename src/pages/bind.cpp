#include "pages/bind.h"

#include <cstdint>
#include <vector>

#include "game/frame.h"
#include "xt/core/log.h"

namespace tmem::pages
{
    namespace
    {
        struct Mirrored
        {
            const char* name;
            game::cheats::Flag flag;
            std::atomic<bool>* wanted;
            // What the last frame saw, for the log.
            bool on = false;
        };
        // Filled before the game hook goes in, then only used on the game thread.
        std::vector<Mirrored> mirrored;

        // Two rows can hold the same bit, like Invincibility and the fall guard, so each is logged by its own name.
        std::uint32_t Wanted()
        {
            std::uint32_t bits = 0;
            for (auto& entry : mirrored)
            {
                const bool on = *entry.wanted;
                if (on != entry.on)
                    xt::log::Info("cheats: {} {}", entry.name, on ? "on" : "off");
                entry.on = on;
                if (on)
                    bits |= static_cast<std::uint32_t>(entry.flag);
            }
            return bits;
        }

        void LogStrays(std::uint32_t strays)
        {
            for (std::uint32_t bit = 1; bit != 0; bit <<= 1)
                if (strays & bit)
                    xt::log::Info("cheats: cleared bit {:#x}, likely from a save made with it on", bit);
        }
    }

    void Follow(xt::Toggle* row, std::atomic<bool>& flag)
    {
        row->tick = [&flag] { flag = true; };
        row->restore = [&flag] { flag = false; };
    }

    void Bind(xt::Toggle* row, void (*apply)(bool))
    {
        row->tick = [apply] { apply(true); };
        row->restore = [apply] { apply(false); };
    }

    void Bind(xt::Slider* row, void (*apply)(float))
    {
        row->tick = [row, apply] { apply(row->Value()); };
        row->restore = [row, apply] { apply(row->Default()); };
    }

    void Mirror(const char* name, game::cheats::Flag flag, std::atomic<bool>& wanted)
    {
        // One job for every cheat row, so the whole set of dev bits is known at once.
        if (mirrored.empty())
            game::frame::Every("Cheat flags", [last = std::uint32_t{0}]() mutable {
                const std::uint32_t wanted = Wanted();
                std::uint32_t before = 0;
                // A bit that's set, isn't wanted and wasn't a frame ago came from the game, not from a row going off.
                if (game::cheats::Apply(wanted, before))
                    LogStrays(before & ~wanted & ~last);
                last = wanted;
                game::cheats::ClearStrayWeaponSet();
            });
        mirrored.push_back({name, flag, &wanted});
    }
}
