#include "game/lights.h"

#include <cstdint>
#include <cstring>
#include <vector>

#include "xt/core/log.h"
#include "xt/core/scan.h"
#include "game/engine.h"
#include "game/entities.h"
#include "game/player.h"

namespace tmem::game::lights
{
    namespace
    {
        // Anything that can be lit has a lamp part built into its entity, at a place that depends on its class. Each of
        // those classes has its own lamp vtable, and all of them share one tiny function at +0x70, the setter of the
        // starting state. So the tables are the .rdata slots that point at it.
        constexpr const char* LampStartStatePattern = "88 91 00 01 00 00 C3";
        constexpr std::ptrdiff_t LampStartStateCall = 0x70;
        // +0xE0 is "not broken", the entity's health read back from the lamp: `xor eax, eax; xorps xmm0, xmm0;
        // comiss xmm0, [rcx + d]`. Health sits at +0x3B8 in the entity, so d says where the lamp sits. The abstract
        // base table has no body there, which leaves it out.
        constexpr std::ptrdiff_t LampAliveCall = 0xE0;
        constexpr std::uint8_t LampAliveCode[] = {0x33, 0xC0, 0x0F, 0x57, 0xC0, 0x0F, 0x2F, 0x81};
        // turn(lamp, on, quiet). It sets the on bit and runs the lamp's update, which shows or hides the light, the flame
        // and the glow. Quiet skips the visuals, so it's always 0 here.
        constexpr std::ptrdiff_t LampTurnCall = 0x50;
        constexpr std::ptrdiff_t LampFlags = 76;
        constexpr std::uint8_t LampOn = 2;

        struct LampKind
        {
            std::uintptr_t table;
            std::ptrdiff_t offset;
        };

        const std::vector<LampKind>& LampKinds()
        {
            static const std::vector<LampKind> kinds = [] {
                std::vector<LampKind> found;
                const auto setter = Need("lamp state setter", LampStartStatePattern, "Light Everything and Put Out Everything won't work");
                if (!setter)
                    return found;
                for (const auto slot : xt::scan::Pointers(setter))
                {
                    // Another class can have the same setter in another slot, and then +0xE0 from here is no function.
                    const auto table = slot - LampStartStateCall;
                    std::uintptr_t alive = 0, code = 0, health = 0;
                    if (!Read(table + LampAliveCall, alive) || !Read(alive, code) ||
                        std::memcmp(&code, LampAliveCode, sizeof(LampAliveCode)) != 0 || !Read(alive + sizeof(LampAliveCode), health))
                        continue;
                    found.push_back({table, entities::Health - static_cast<std::int32_t>(health)});
                }
                return found;
            }();
            return kinds;
        }

        // The lamp built into the entity, or 0. Entities are smaller than the lamp's place in some classes, so the read
        // is guarded.
        std::uintptr_t LampOf(std::uintptr_t entity)
        {
            for (const auto& kind : LampKinds())
            {
                std::uintptr_t table = 0;
                if (Read(entity + kind.offset, table) && table == kind.table)
                    return entity + kind.offset;
            }
            return 0;
        }

        bool Lit(std::uintptr_t lamp)
        {
            return (Field<std::uint8_t>(lamp, LampFlags) & LampOn) != 0;
        }
    }

    void Install()
    {
        const auto found = LampKinds().size();
        if (found)
            xt::log::Info("lights: {} kinds of lamp", found);
    }

    int Set(float range, bool on)
    {
        const auto self = player::Entity();
        if (!self || LampKinds().empty())
            return -1;
        const float* here = &Field<float>(self, entities::Position);
        std::vector<std::uintptr_t> lamps;
        entities::ForEach([&](std::uint32_t, std::uintptr_t entity) {
            if (entity == self || entities::Distance(entity, here) > range)
                return;
            if (const auto lamp = LampOf(entity); lamp && !entities::CarriedBy(entity, self))
                lamps.push_back(lamp);
        });
        // The switch runs the lamp's update, which takes its own locks, so it waits until the registry is let go.
        int changed = 0;
        for (const auto lamp : lamps)
        {
            if (Lit(lamp) == on || (on && !Call<bool>(lamp, LampAliveCall)))
                continue;
            Call<std::uint64_t>(lamp, LampTurnCall, on ? 1 : 0, 0u);
            changed += Lit(lamp) == on;
        }
        xt::log::Info("lights: {} {} of {} lamps within {:.0f} m", on ? "lit" : "put out", changed, lamps.size(), range);
        return changed;
    }
}
