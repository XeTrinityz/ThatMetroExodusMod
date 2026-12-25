#include "game/resources.h"

#include <algorithm>
#include <atomic>
#include <cstdint>

#include "xt/core/hooks.h"
#include "xt/core/log.h"
#include "game/engine.h"
#include "game/player.h"

namespace tmem::game::resources
{
    namespace
    {
        // inventory::change_resources(inventory, object, chemicals, materials, reason). Negative spends, positive adds.
        constexpr const char* ChangePattern = "48 8B C4 48 89 50 10 53 41 57 48 83 EC 78 48 89 68 18 45 8B F8";

        // The inventory's items: a pointer to the array and how many there are.
        constexpr std::ptrdiff_t InventoryItems = 0x278;
        constexpr std::ptrdiff_t InventoryItemCount = 0x282;
        // On each item.
        constexpr std::ptrdiff_t IsResourceCall = 0x368;
        constexpr std::ptrdiff_t TypeCall = 0x388;
        constexpr std::ptrdiff_t SetCountCall = 0x340;
        constexpr std::ptrdiff_t ResourceCount = 0x70;

        using ChangeFn = void(__fastcall*)(void* inventory, void* object, int chemicals, int materials, const char* reason);
        ChangeFn originalChange = nullptr;
        std::atomic<bool> freeCrafting = false;

        void __fastcall ChangeDetour(void* inventory, void* object, int chemicals, int materials, const char* reason)
        {
            xt::hooks::Guard guard;
            if (freeCrafting && (chemicals < 0 || materials < 0))
            {
                static std::atomic<bool> logged = false;
                if (!logged.exchange(true))
                    xt::log::Info("resources: crafting would have cost {} chemicals and {} materials, taken nothing", -std::min(chemicals, 0),
                        -std::min(materials, 0));
                chemicals = std::max(chemicals, 0);
                materials = std::max(materials, 0);
            }
            originalChange(inventory, object, chemicals, materials, reason);
        }

        std::uintptr_t Item(Kind kind)
        {
            const auto inventory = player::Inventory();
            if (!inventory)
                return 0;
            const auto items = Field<std::uintptr_t*>(inventory, InventoryItems);
            const auto count = Field<std::uint16_t>(inventory, InventoryItemCount);
            for (std::uint16_t i = 0; items && i < count; ++i)
            {
                const auto item = items[i];
                if (item && Call<std::uint32_t>(item, IsResourceCall) && Call<int>(item, TypeCall) == static_cast<int>(kind))
                    return item;
            }
            return 0;
        }
    }

    void Install()
    {
        xt::hooks::CreateAt("change_resources", ChangePattern, &ChangeDetour, &originalChange, "Free Crafting is off");
    }

    void SetFreeCrafting(bool on)
    {
        freeCrafting = on;
    }

    std::optional<int> Count(Kind kind)
    {
        const auto item = Item(kind);
        if (!item)
            return std::nullopt;
        return Field<std::uint16_t>(item, ResourceCount);
    }

    bool Add(Kind kind, int amount)
    {
        const auto item = Item(kind);
        if (!item)
            return false;
        const int before = Field<std::uint16_t>(item, ResourceCount);
        const int after = std::clamp(before + amount, 0, 0xFFFF);
        // The last argument has the game show the change on the HUD.
        Call<void>(item, SetCountCall, static_cast<std::uint64_t>(after), std::uint64_t{1});
        xt::log::Info("resources: {} {} -> {}", kind == Kind::Chemicals ? "chemicals" : "materials", before, after);
        return true;
    }
}
