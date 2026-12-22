#include "game/upgrades.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

#include "xt/core/log.h"
#include "xt/core/scan.h"
#include "game/engine.h"
#include "game/entities.h"
#include "game/player.h"

namespace tmem::game::upgrades
{
    namespace
    {
        // The game's add for a collected upgrade: (entity, item, condition, turn extras into resources). It reads the item
        // type from the item's inventory part, `vcall +0x8`.
        constexpr const char* AddPattern = "48 89 5C 24 08 48 89 6C 24 10 F3 0F 11 54 24 18 56 57 41 56 48 83 EC 70 48 8D BA 20 06 00 00";
        using AddFn = std::int64_t(__fastcall*)(std::uintptr_t entity, void* item, float condition, int convertExtras);

        // On the player entity: the collected upgrades, 24-byte entries sorted by item type, and how many there are.
        // Each entry holds the type, a list of conditions, and at +18 how many of it are carried.
        constexpr std::ptrdiff_t EntityUpgrades = 0x2948;
        constexpr std::ptrdiff_t EntityUpgradeCount = 0x2952;
        constexpr std::ptrdiff_t UpgradeEntrySize = 24;
        constexpr std::ptrdiff_t UpgradeEntryCarried = 18;

        // On the cgame: the item type table and how many entries it has.
        constexpr std::ptrdiff_t GameUpgrades = 0xDD48;
        constexpr std::ptrdiff_t GameUpgradeCount = 0xDD52;
        constexpr std::ptrdiff_t EntrySize = 344;
        constexpr std::ptrdiff_t EntryId = 0x156;

        // Item type names that are weapon parts. Matched as prefixes.
        constexpr std::string_view AttachmentNames[] = {"sights", "scope", "collimator", "nvscope", "scout_grip", "silencer", "compens",
            "flashhider", "barrel", "butt", "stock", "grip", "magazine", "quadbarrel", "tribarrel", "pentabarrel", "stabilizer", "capacitor",
            "optics", "autofire", "laser", "system_", "std_stock", "heavy_stock", "grenade launcher", "radiator"};
        // Parts that need the whole name, as they're short enough to be the start of something else.
        constexpr std::string_view AttachmentExact[] = {"shotgun", "tank", "engine"};
        // Parts from the DLC campaigns, for guns the main story never has. The workbench can crash previewing them on a
        // main story gun, so Get All leaves them out. Matched anywhere in the name.
        constexpr std::string_view DlcParts[] = {"kolya", "sammy", "gatling_small", "silencer_044_long", "system_burst_barrel",
            "system_auto_barrel", "system_semi_auto_barrel", "_flame", "vyhlop"};

        bool IsDlcPart(std::string_view name)
        {
            return std::ranges::any_of(DlcParts, [name](std::string_view part) { return name.find(part) != std::string_view::npos; });
        }

        bool IsAttachment(std::string_view name)
        {
            if (IsDlcPart(name))
                return false;
            if (std::ranges::find(AttachmentExact, name) != std::end(AttachmentExact))
                return true;
            return std::ranges::any_of(AttachmentNames, [name](std::string_view prefix) { return name.starts_with(prefix); });
        }

        std::uint16_t CarriedCount(std::uintptr_t entity, std::uint16_t type)
        {
            const auto entries = Field<std::uintptr_t>(entity, EntityUpgrades);
            const auto count = Field<std::uint16_t>(entity, EntityUpgradeCount);
            for (std::uint16_t i = 0; entries && i < count; ++i)
            {
                const auto entry = entries + static_cast<std::uintptr_t>(i) * UpgradeEntrySize;
                if (Field<std::uint16_t>(entry, 0) == type)
                    return Field<std::uint16_t>(entry, UpgradeEntryCarried);
            }
            return 0;
        }

        // The game's add takes an item and only asks its inventory part for its type, so a stand-in whose part answers
        // with the type we want lets the game do the insert itself.
        std::uint16_t standInType = 0;

        std::uint16_t __fastcall StandInType(void*)
        {
            return standInType;
        }

        void* standInTable[2] = {nullptr, reinterpret_cast<void*>(&StandInType)};
        alignas(16) std::uint8_t standIn[entities::ItemPart + sizeof(void*)] = {};

        AddFn Add()
        {
            static const AddFn add = [] {
                *reinterpret_cast<void***>(standIn + entities::ItemPart) = standInTable;
                return reinterpret_cast<AddFn>(Need("upgrade add", AddPattern, "Get All Attachments won't work"));
            }();
            return add;
        }
    }

    void Install()
    {
        Add();
    }

    int GiveAllAttachments()
    {
        const auto entity = player::Entity();
        const auto gameObject = Game();
        const AddFn add = Add();
        if (!entity || !gameObject || !add)
            return -1;
        const auto table = Field<std::uintptr_t>(gameObject, GameUpgrades);
        const auto count = Field<std::uint16_t>(gameObject, GameUpgradeCount);
        int added = 0;
        for (std::uint16_t i = 0; table && i < count; ++i)
        {
            const auto entry = table + static_cast<std::uintptr_t>(i) * EntrySize;
            const auto type = Field<std::uint16_t>(entry, EntryId);
            const auto name = Name(Field<std::uint32_t>(entry, 0));
            if (type == 0xFFFF || name.empty() || !IsAttachment(name) || CarriedCount(entity, type) > 0)
                continue;
            standInType = type;
            add(entity, standIn, 1.0f, 0);
            xt::log::Info("upgrades: added {} ({})", name, type);
            ++added;
        }
        return added;
    }

    std::string ItemName(std::uint16_t type)
    {
        const auto gameObject = Game();
        if (!gameObject || type == 0xFFFF)
            return {};
        const auto table = Field<std::uintptr_t>(gameObject, GameUpgrades);
        const auto count = Field<std::uint16_t>(gameObject, GameUpgradeCount);
        for (std::uint16_t i = 0; table && i < count; ++i)
        {
            const auto entry = table + static_cast<std::uintptr_t>(i) * EntrySize;
            if (Field<std::uint16_t>(entry, EntryId) == type)
                return Name(Field<std::uint32_t>(entry, 0));
        }
        return {};
    }
}
