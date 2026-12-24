#include "game/guns.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "xt/core/log.h"
#include "xt/core/scan.h"
#include "game/engine.h"
#include "game/entities.h"
#include "game/player.h"
#include "game/upgrades.h"
#include "game/world.h"

namespace tmem::game::guns
{
    namespace
    {
        // entity_clone(unused, &source ref, &parent ref, count, ...) copies an entity with everything hanging off it and
        // returns the first copy's id, or 0xFFFF. A null parent leaves the copy free in the world.
        constexpr const char* CopyPattern =
            "48 89 4C 24 08 55 56 57 41 56 48 81 EC 98 00 00 00 83 3D ?? ?? ?? ?? 00 41 8B F1 4D 8B F0 48 8B EA 74 12 B8 FF FF 00 00";
        using CopyFn = std::uint64_t(__fastcall*)(std::uintptr_t unused, std::uintptr_t** source, std::uintptr_t** parent, int count,
            int, int);
        constexpr std::uint32_t NoId = 0xFFFF;

        // post_message(queue, &from ref, &to ref, message). It only reads the two entity ids out of the refs.
        constexpr const char* PostPattern =
            "48 89 6C 24 18 57 41 56 41 57 48 83 EC 20 41 8D 41 FB 41 8B E9 4D 8B F8 4C 8B F2 48 8B F9 83 F8 02 77 06 83 79 08 00";
        using PostFn = void(__fastcall*)(std::uintptr_t queue, std::uintptr_t** from, std::uintptr_t** to, int message);
        // The take_item script action posting message 4, the take, which finds the queue the game posts to.
        constexpr const char* TakePattern = "F0 FF 46 08 41 B9 04 00 00 00 4C 8D 84 24 ?? ?? 00 00 48 8D 94 24 ?? ?? 00 00 48 8D 0D";
        constexpr std::ptrdiff_t TakeQueueLoad = 26;
        constexpr int TakeMessage = 4;

        // The entity's ref block, made the first time anything asks: (slot) gives the block. The entity's own slot holds
        // one count on it, so a ref passed down for the length of a call needs no count of its own.
        constexpr const char* RefPattern = "40 53 48 83 EC 20 4C 89 74 24 40 4C 8B F1 FF 15 ?? ?? ?? ?? 8B D0 49 8D 5E 08 33 C0 F0 0F B1 13";
        using RefFn = std::uintptr_t*(__fastcall*)(std::uintptr_t slot);

        // Sets whether an item can be taken: (item part, on). The take_item action turns it on before it posts, as a gun
        // someone holds has it off. The item part comes from the entity's vcall +0x878.
        constexpr const char* UsablePattern = "40 57 48 83 EC 20 44 0F B7 41 2C 41 B9 FE FF 00 00 41 0F B7 C0 66 41 83 C8 01 66 41 23 C1 84 D2";
        using UsableFn = void(__fastcall*)(std::uintptr_t part, bool on);
        constexpr std::ptrdiff_t ItemPartCall = 0x878;

        // The base guns by the item type name the game gives them. The rest, like the RPK or the Duplet, are a base gun
        // with other parts, made at a workbench. The flamethrower is left out, as every level has one but it's from the
        // Two Colonels DLC.
        struct Kind
        {
            std::string_view type;
            const char* label;
        };
        constexpr Kind Kinds[] = {
            {"ak74", "Kalash"},
            {"ashot", "Ashot"},
            {"gatling", "Gatling"},
            {"helsing", "Helsing"},
            {"medved", "Medved"},
            {"ubludok", "Bastard"},
            {"revolver", "Revolver"},
            {"tihar", "Tikhar"},
            {"uboynicheg", "Shambler"},
            {"ventil", "Valve"},
            {"vyhlop", "Bulldog"},
            {"kolya", "Stallion"},
            {"sammy", "Sammy"},
        };

        template <class Fn>
        Fn Lookup(const char* name, const char* pattern)
        {
            return reinterpret_cast<Fn>(Need(name, pattern, "Give Gun won't work"));
        }

        CopyFn Copier()
        {
            static const auto copy = Lookup<CopyFn>("entity_clone", CopyPattern);
            return copy;
        }

        RefFn Refs()
        {
            static const auto ref = Lookup<RefFn>("entity ref", RefPattern);
            return ref;
        }

        std::uintptr_t TakeQueue()
        {
            static const auto queue = [] {
                const auto at = Need("take queue", TakePattern, "Give Gun won't work");
                return at ? xt::scan::Rip(at + TakeQueueLoad, 3, 7) : 0;
            }();
            return queue;
        }

        PostFn Poster()
        {
            static const auto post = Lookup<PostFn>("post_message", PostPattern);
            return post;
        }

        UsableFn Usable()
        {
            static const auto usable = Lookup<UsableFn>("item usable", UsablePattern);
            return usable;
        }

        std::uint16_t TypeOf(std::uintptr_t gun)
        {
            return Call<std::uint16_t>(gun + entities::ItemPart, entities::ItemTypeCall);
        }

        const Kind* KindOf(std::uintptr_t gun)
        {
            const std::string name = upgrades::ItemName(TypeOf(gun));
            const auto kind = std::ranges::find(Kinds, name, &Kind::type);
            return kind != std::end(Kinds) ? &*kind : nullptr;
        }
    }

    void Install()
    {
        Copier();
        Refs();
        TakeQueue();
        Poster();
        Usable();
    }

    const char* Label(std::uintptr_t gun)
    {
        const Kind* kind = KindOf(gun);
        return kind ? kind->label : nullptr;
    }

    std::optional<std::vector<Found>> InLevel()
    {
        static world::Search<world::Gun> search;
        if (!world::FindGuns(search))
            return std::nullopt;
        struct Best
        {
            const Kind* kind;
            world::Gun gun;
        };
        std::vector<Best> best;
        for (const auto& gun : std::exchange(search.found, {}))
        {
            const Kind* kind = KindOf(gun.seen.entity);
            if (!kind)
                continue;
            const auto known = std::ranges::find(best, kind, &Best::kind);
            if (known == best.end())
                best.push_back({kind, gun});
            else if (std::pair(!gun.free, gun.seen.distance) < std::pair(!known->gun.free, known->gun.seen.distance))
                known->gun = gun;
        }
        std::vector<Found> found;
        for (const auto& each : best)
            found.push_back({each.kind->label, each.gun.seen.id, each.gun.seen.entity});
        std::ranges::sort(found, {}, &Found::label);
        return found;
    }

    std::optional<std::uint32_t> Copy(const Found& gun)
    {
        const auto copy = Copier();
        const auto refs = Refs();
        if (!copy || !refs || entities::At(gun.id) != gun.entity)
            return std::nullopt;
        std::uintptr_t* source = refs(gun.entity + entities::RefSlot);
        std::uintptr_t* none = nullptr;
        if (!source)
            return std::nullopt;
        const auto id = static_cast<std::uint32_t>(copy(0, &source, &none, 1, 0, 0) & 0xFFFF);
        if (id == NoId)
        {
            xt::log::Warn("guns: copying {} (#{}) failed", gun.label, gun.id);
            return std::nullopt;
        }
        xt::log::Info("guns: copied {} (#{}) to #{}", gun.label, gun.id, id);
        return id;
    }

    bool Take(std::uint32_t id)
    {
        const auto post = Poster();
        const auto usable = Usable();
        const auto queue = TakeQueue();
        const auto refs = Refs();
        const auto gun = entities::At(id);
        const auto self = player::Entity();
        if (!post || !usable || !queue || !refs || !gun || !self)
            return false;
        if (const auto part = Call<std::uintptr_t>(gun, ItemPartCall))
            usable(part, true);
        std::uintptr_t* from = refs(self + entities::RefSlot);
        std::uintptr_t* to = refs(gun + entities::RefSlot);
        if (!from || !to)
            return false;
        post(queue, &from, &to, TakeMessage);
        xt::log::Info("guns: player takes #{}", id);
        return true;
    }
}
