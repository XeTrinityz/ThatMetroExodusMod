#include "pages/pages.h"

#include <algorithm>
#include <atomic>
#include <format>
#include <string>

#include "game/cheats.h"
#include "game/collectibles.h"
#include "game/frame.h"
#include "game/player.h"
#include "game/resources.h"
#include "pages/rows.h"
#include "xt/core/log.h"

namespace tmem::pages
{
    namespace
    {
        using namespace xt::catalog;
        using game::player::Slot;

        std::atomic<bool> unlimitedMedkits = false;
        std::atomic<bool> endlessFilters = false;

        // Keeps a counted item from going down. It holds the most seen since it was turned on, and at least one.
        void Hold(Slot slot, int& held, bool& reported, const char* name)
        {
            const auto count = game::player::Count(slot);
            if (!count)
                return;
            if (!reported)
            {
                xt::log::Info("items: {} count {}", name, *count);
                reported = true;
            }
            held = std::max({held, *count, 1});
            if (*count < held)
                game::player::SetCount(slot, held);
        }

        // The button shows how many are carried.
        xt::Button* AddResources(const char* id, const char* label, const char* help, game::resources::Kind kind)
        {
            auto* row = Act(id, label, help,
                [kind] { return game::resources::Add(kind, 100) ? Done() : Failed("Nothing to add them to yet."); });
            row->read = [kind] {
                const auto count = game::resources::Count(kind);
                return count ? std::format("{}", *count) : std::string();
            };
            return row;
        }
    }

    void AddItems()
    {
        auto& page = AddPage("Items", "backpack");
        auto& tab = AddTab(page, "Items");

        auto* medkits = Switch("items.supplies.unlimited_medkits", "Unlimited Medkits", "Using a medkit doesn't use it up.",
            {"cheat flags", "medkit use", "medkit use 2"});
        Follow(medkits, unlimitedMedkits);
        auto* filters = Switch("items.supplies.unlimited_filters", "Unlimited Spare Filters", "Fitting a filter doesn't use a spare.");
        Follow(filters, endlessFilters);
        Add(tab, "Supplies", {medkits, filters}).Look("medkit", "rose");

        auto* free = Switch("items.crafting.free", "Free Crafting", "Crafting costs nothing.", {"change_resources"});
        Bind(free, &game::resources::SetFreeCrafting);
        Add(tab, "Crafting",
            {
                free,
                AddResources("items.crafting.add_materials", "Add 100 Materials", "Adds 100 materials to your backpack.",
                    game::resources::Kind::Materials),
                AddResources("items.crafting.add_chemicals", "Add 100 Chemicals", "Adds 100 chemicals to your backpack.",
                    game::resources::Kind::Chemicals),
            }).Look("hammer", "amber");

        const locks::Needs journal = {"net property setter", "profile lookup"};
        auto* notes = Act("items.collectibles.all_notes", "Collect All Notes", "Adds every diary note to the journal.",
            [] { return Added(game::collectibles::CollectAll(game::collectibles::Kind::Notes)); }, journal);
        notes->confirm = "Adds every diary note you haven't found. They stay in your save.";
        auto* postcards = Act("items.collectibles.all_postcards", "Collect All Postcards", "Adds every postcard to the journal.",
            [] { return Added(game::collectibles::CollectAll(game::collectibles::Kind::Postcards)); }, journal);
        postcards->confirm = "Adds every postcard you haven't found. They stay in your save.";
        Add(tab, "Collectibles", {notes, postcards}).Look("book", "purple");

        Mirror("Unlimited Medkits", game::cheats::Flag::UnlimitedMedkits, unlimitedMedkits);

        game::frame::Every("Unlimited Spare Filters", [] {
            static int held = 0;
            static bool reported = false;
            if (!endlessFilters)
            {
                held = 0;
                reported = false;
                return;
            }
            Hold(Slot::Filter, held, reported, "spare filter");
        });
    }
}
