#include "game/world.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "xt/core/log.h"
#include "xt/core/scan.h"
#include "game/engine.h"
#include "game/entities.h"
#include "game/guns.h"
#include "game/held.h"
#include "game/player.h"
#include "game/weapons.h"

namespace tmem::game::world
{
    namespace
    {
        // The timer's `scale *= factor[2]; scale *= factor[3]; scale *= blend; scale += base`. The second multiply
        // reads factor 3.
        constexpr const char* ScalePattern = "F3 0F 59 15 ?? ?? ?? ?? F3 0F 59 15 ?? ?? ?? ?? F3 0F 59 D0 F3 0F 58 15";

        // The game's clock, in the cgame. Its times are microseconds. A day runs from its start to its end, and the
        // level scripts count days and the time in a day by that length. The hours here are 24ths of it.
        constexpr std::ptrdiff_t GameClock = 0xD200;
        constexpr std::ptrdiff_t ClockNow = 0x38;
        constexpr std::ptrdiff_t ClockDayStart = 0x48;
        constexpr std::ptrdiff_t ClockDayEnd = 0x50;
        // How many game seconds go by in a real one. The level sets it when it loads.
        constexpr std::ptrdiff_t ClockSpeed = 0x58;
        // Sets the clock and tells everything in the level that follows it. The script action that sets the time
        // calls it.
        constexpr const char* SetTimePattern =
            "40 53 48 83 EC 20 48 89 51 38 48 8B 05 ?? ?? ?? ?? 48 89 41 40 48 8D 0D ?? ?? ?? ?? 48 8B 1D";
        using SetTimeFn = void(__fastcall*)(std::uintptr_t clock, std::uint64_t time);

        SetTimeFn SetTime()
        {
            static const auto set = reinterpret_cast<SetTimeFn>(Need("set game time", SetTimePattern, "Set Time of Day won't work"));
            return set;
        }

        struct Clock
        {
            std::uintptr_t at = 0;
            std::uint64_t now = 0;
            std::uint64_t day = 0;
        };

        // Nothing in the main menu, where the day has no length yet.
        std::optional<Clock> ReadClock()
        {
            const auto game = Game();
            if (!game || !Level())
                return std::nullopt;
            const auto at = game + GameClock;
            const auto start = Field<std::uint64_t>(at, ClockDayStart);
            const auto end = Field<std::uint64_t>(at, ClockDayEnd);
            if (end <= start)
                return std::nullopt;
            return Clock{at, Field<std::uint64_t>(at, ClockNow), end - start};
        }

        // The engine's camera, a block of globals. Its crash report prints the forward vector first, at +16. At +192 is the
        // view times projection, floats in rows, for row vectors: clip = (x y z 1) * matrix, and w is the depth.
        constexpr const char* CameraReportPattern = "48 83 EC 48 48 8D 0D ?? ?? ?? ?? 0F 29 74 24 30 E8 ?? ?? ?? ?? F3 0F 10 05 ?? ?? ?? ?? 0F 57 F6";
        constexpr std::ptrdiff_t CameraForwardLoad = 21;
        constexpr std::ptrdiff_t CameraBlockForward = 16;
        constexpr std::ptrdiff_t CameraViewProjection = 192;
        // Closer than this to the camera plane is behind it, or too close to place.
        constexpr float NearDepth = 0.1f;

        std::uintptr_t CameraBlock()
        {
            static const std::uintptr_t block = [] {
                const auto at = Need("camera", CameraReportPattern, "markers and Noclip won't work");
                return at ? xt::scan::Rip(at + CameraForwardLoad, 4, 8) - CameraBlockForward : 0;
            }();
            return block;
        }

        // A supply pile stays in the world once it's taken, so being taken has to be read off it. The byte at +0xBB goes
        // from 0 to 1 when a container is opened or a loose pile is taken. An open container holds what's left to take in
        // an array at +0x568, its size at +0x572. Seen on loose piles and on containers closed, open and emptied, near
        // and far.
        constexpr std::ptrdiff_t PileOpened = 0xBB;
        constexpr std::ptrdiff_t PileContentsCount = 0x572;
        // The game's own enemy rule: both have a side, and the sides differ or theirs is one that fights everyone, 3 or
        // 5. Side 0 is no side, like props. The player's side is 2, enemies' 1.
        constexpr std::uint8_t NoTeam = 0;
        constexpr std::uint8_t EveryonesEnemy = 3;
        constexpr std::uint8_t Deathmatch = 5;

        bool Hostile(std::uint8_t team, std::uint8_t ours)
        {
            return team != NoTeam && ours != NoTeam && (team != ours || team == EveryonesEnemy || team == Deathmatch);
        }

        // How long each search takes to get round every entity.
        constexpr std::chrono::milliseconds CreatureSearch{250};
        // Loot and guns don't move much.
        constexpr std::chrono::milliseconds ThingSearch{500};

        // An entity as a marker sees it.
        Seen See(std::uint32_t id, std::uintptr_t entity, const float* here)
        {
            const float* at = &Field<float>(entity, entities::Position);
            return {id, entity, {at[0], at[1], at[2]}, entities::Distance(entity, here), Field<float>(entity, entities::Health)};
        }
    }

    void Install()
    {
        CameraBlock();
        SpeedFactor();
        SetTime();
    }

    std::optional<float> TimeOfDay()
    {
        const auto clock = ReadClock();
        if (!clock)
            return std::nullopt;
        return static_cast<float>(static_cast<double>(clock->now % clock->day) * 24.0 / static_cast<double>(clock->day));
    }

    bool SetTimeOfDay(float hour)
    {
        const auto set = SetTime();
        const auto clock = ReadClock();
        if (!set || !clock)
            return false;
        const auto wanted =
            static_cast<std::uint64_t>(std::clamp(hour, 0.0f, 24.0f) / 24.0 * static_cast<double>(clock->day)) % clock->day;
        auto time = clock->now - clock->now % clock->day + wanted;
        // Always on, never back, like sleeping until then. Scripts wait on times that are still to come.
        if (time <= clock->now)
            time += clock->day;
        xt::log::Info("world: clock {} of a day {} long, set to {}", clock->now, clock->day, time);
        set(clock->at, time);
        return true;
    }

    void SetDaySpeed(float scale)
    {
        static Held<float> held;
        const auto game = Game();
        float* speed = game ? &Field<float>(game + GameClock, ClockSpeed) : nullptr;
        if (scale == 1.0f)
            held.Release(speed);
        else
            held.Scale(speed, scale);
    }

    float* SpeedFactor()
    {
        static float* const factor = [] {
            return reinterpret_cast<float*>(NeedGlobal("time scale", ScalePattern, 8, 4, 8, "Game Speed is off"));
        }();
        return factor;
    }

    const float* CameraForward()
    {
        const auto block = CameraBlock();
        return block ? &Field<float>(block, CameraBlockForward) : nullptr;
    }

    bool Project(const float* position, float& x, float& y)
    {
        const auto block = CameraBlock();
        // The camera keeps its last frame through loading screens and the pause menu, so markers would sit on top.
        if (!block || !Running())
            return false;
        const float* m = &Field<float>(block, CameraViewProjection);
        const float clipX = position[0] * m[0] + position[1] * m[4] + position[2] * m[8] + m[12];
        const float clipY = position[0] * m[1] + position[1] * m[5] + position[2] * m[9] + m[13];
        const float depth = position[0] * m[3] + position[1] * m[7] + position[2] * m[11] + m[15];
        if (depth < NearDepth)
            return false;
        x = (clipX / depth + 1.0f) * 0.5f;
        y = (1.0f - clipY / depth) * 0.5f;
        return x >= 0.0f && x <= 1.0f && y >= 0.0f && y <= 1.0f;
    }

    bool FindCreatures(Search<Seen>& search, float range, bool enemies)
    {
        const auto self = player::Entity();
        if (!self || !Running())
        {
            search = {};
            return true;
        }
        const float* here = &Field<float>(self, entities::Position);
        const std::uint8_t ours = Field<std::uint8_t>(self, entities::Team);
        return search.sweep.Step(CreatureSearch, [&](std::uint32_t id, std::uintptr_t entity) {
            const std::uint8_t team = Field<std::uint8_t>(entity, entities::Team);
            const bool wanted = enemies ? Hostile(team, ours) : team == ours && team != NoTeam && !Hostile(team, ours);
            if (entity == self || !wanted || (Field<std::uint32_t>(entity, entities::Flags) & entities::Hidden) != 0 ||
                !weapons::IsCreature(entity) || !(Field<float>(entity, entities::Health) > 0.0f))
                return;
            if (const Seen each = See(id, entity, here); each.distance <= range)
                search.found.push_back(each);
        });
    }

    namespace
    {
        // A free entity found under the registry's lock, with its name handle to read once the lock is let go.
        struct Free
        {
            Seen seen;
            std::uint32_t name;
            bool weapon;
        };

        // Loot by the start of its name, which doesn't change between builds the way class addresses do. Only free
        // entities count: the same names hang off the player for what's in the backpack.
        constexpr const char* SuppliesKind = "Supplies";

        struct LootName
        {
            std::string_view prefix;
            const char* kind;
        };
        constexpr LootName LootNames[] = {
            {"loot_box", SuppliesKind},
            {"ammo_money", "Bullets"},
            {"ammo_", "Ammo"},
            {"craft_", "Crafting"},
            {"medkit", "Medkit"},
            {"filter", "Filter"},
            {"wpn_arrow", "Arrows"},
            {"wpn_", "Weapon"},
        };
        // Weapons the monsters carry are named like loot, but they're part of the monster.
        constexpr std::string_view NotLoot[] = {"wpn_humanimal"};

        const char* LootKind(std::uint32_t name)
        {
            // Names repeat a lot across the level, so each handle is only looked up once.
            static std::unordered_map<std::uint32_t, const char*> kinds;
            if (const auto known = kinds.find(name); known != kinds.end())
                return known->second;
            const std::string text = Name(name);
            const char* kind = nullptr;
            if (std::none_of(std::begin(NotLoot), std::end(NotLoot), [&](std::string_view skip) { return text.starts_with(skip); }))
                for (const auto& each : LootNames)
                    if (text.starts_with(each.prefix))
                    {
                        kind = each.kind;
                        break;
                    }
            kinds.emplace(name, kind);
            return kind;
        }

        // A gun's name without its number, like "ashot_0075" to "Ashot" and "ak_74_base" to "Ak 74".
        std::string WeaponLabel(std::uint32_t name)
        {
            std::string text = name ? Name(name) : std::string{};
            if (const auto number = text.find_last_of('_'); number != std::string::npos &&
                (text.compare(number, std::string::npos, "_base") == 0 ||
                    std::all_of(text.begin() + number + 1, text.end(), [](char c) { return c >= '0' && c <= '9'; })))
                text.erase(number);
            if (text.empty())
                return "Weapon";
            for (auto& c : text)
                if (c == '_')
                    c = ' ';
            text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
            return text;
        }
    }

    bool FindLoot(Search<Loot>& search, float range)
    {
        const auto self = player::Entity();
        if (!self || !Running())
        {
            search = {};
            return true;
        }
        const float* here = &Field<float>(self, entities::Position);
        std::vector<Free> free;
        const bool done = search.sweep.Step(ThingSearch, [&](std::uint32_t id, std::uintptr_t entity) {
            if (entity == self || Field<std::uintptr_t>(entity, entities::Parent) != 0 || Field<std::uint8_t>(entity, entities::Team) != NoTeam)
                return;
            if (const Seen each = See(id, entity, here); each.distance <= range)
                free.push_back({each, Field<std::uint32_t>(entity, entities::NameHandle), weapons::IsGun(entity)});
        });
        // The string pool can fault on a stale handle, so names are read once the registry is let go.
        for (const auto& each : free)
        {
            if (each.weapon)
            {
                const char* label = guns::Label(each.seen.entity);
                search.found.push_back({each.seen, label ? label : WeaponLabel(each.name)});
            }
            else if (const char* kind = each.name ? LootKind(each.name) : nullptr)
            {
                if (kind == SuppliesKind && Field<std::uint8_t>(each.seen.entity, PileOpened) != 0 &&
                    Field<std::uint16_t>(each.seen.entity, PileContentsCount) == 0)
                    continue;
                search.found.push_back({each.seen, kind});
            }
        }
        return done;
    }

    bool FindGuns(Search<Gun>& search)
    {
        const auto self = player::Entity();
        if (!self)
        {
            search = {};
            return true;
        }
        const float* here = &Field<float>(self, entities::Position);
        const bool done = search.sweep.Step(ThingSearch, [&](std::uint32_t id, std::uintptr_t entity) {
            if (weapons::IsGun(entity) && !entities::CarriedBy(entity, self))
                search.found.push_back({See(id, entity, here), Field<std::uintptr_t>(entity, entities::Parent) == 0});
        });
        if (done)
            std::erase_if(search.found, [](const Gun& gun) {
                return entities::At(gun.seen.id) != gun.seen.entity || !weapons::IsGun(gun.seen.entity);
            });
        return done;
    }

    void Follow(std::vector<Seen>& seen)
    {
        const auto self = player::Entity();
        if (!self || !Running())
        {
            seen.clear();
            return;
        }
        const float* here = &Field<float>(self, entities::Position);
        // The same id with the same entity is still the one that was found. Anything else was freed or replaced.
        const bool walked = entities::Locked([&](const entities::Table& table) {
            std::erase_if(seen, [&](Seen& each) {
                if (table.At(each.id) != each.entity || !(Field<float>(each.entity, entities::Health) > 0.0f))
                    return true;
                each = See(each.id, each.entity, here);
                return false;
            });
        });
        if (!walked)
            seen.clear();
    }
}
