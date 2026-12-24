#include "pages/pages.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <windows.h>

#include "game/cheats.h"
#include "game/frame.h"
#include "game/lights.h"
#include "game/map.h"
#include "game/newgameplus.h"
#include "game/travel.h"
#include "game/weather.h"
#include "game/world.h"
#include "pages/rows.h"
#include "xt/core/log.h"
#include "xt/features/browser.h"
#include "xt/features/ticker.h"
#include "xt/ui/markers.h"

namespace tmem::pages
{
    namespace
    {
        using namespace xt;
        using namespace xt::catalog;

        std::atomic<float> speed = 1.0f;
        std::atomic<bool> nobodyHurt = false;
        std::atomic<bool> markEnemies = false;
        std::atomic<bool> markFriends = false;
        std::atomic<bool> markObjective = false;
        std::atomic<bool> markPlaces = false;
        std::atomic<bool> markLoot = false;
        Slider* markerRange = nullptr;
        Slider* lightRange = nullptr;
        // How much of each kind's markers shows.
        Choice* enemyStyle = nullptr;
        Choice* friendStyle = nullptr;
        Choice* objectiveStyle = nullptr;
        Choice* placeStyle = nullptr;
        Choice* lootStyle = nullptr;
        // Colours as ImGui packs them: alpha, blue, green, red.
        constexpr std::uint32_t EnemyColour = 0xFF3848FF;
        constexpr std::uint32_t FriendColour = 0xFF6BFF7C;
        constexpr std::uint32_t ObjectiveColour = 0xFF00B0FF;
        constexpr std::uint32_t PlaceColour = 0xFFC8E3E8;
        constexpr std::uint32_t LootColour = 0xFF3CC8FF;
        // Loot doesn't move, so its labels only need to keep up with the player's walking.
        constexpr ULONGLONG LootLabelMs = 100;
        // Loot lies on the floor, so the marker sits just above it.
        constexpr float LootHeight = 0.4f;
        // The map changes slowly, and reading it resolves every mark's object.
        constexpr ULONGLONG MapSearchMs = 2000;
        // About head height, so the marker sits over them and not at their feet.
        constexpr float MarkerHeight = 1.8f;
        // Places on the map with no object under them have no height. They're drawn this far above the player.
        constexpr float PlaceHeight = 2.0f;

        // The glyph for each kind of loot FindLoot names.
        constexpr std::pair<std::string_view, const char*> LootGlyphs[] = {
            {"Supplies", "crate"},
            {"Bullets", "bullet"},
            {"Ammo", "magazine"},
            {"Crafting", "wrench"},
            {"Medkit", "medkit"},
            {"Filter", "wind"},
            {"Arrows", "crosshair"},
            {"Weapon", "rifle"},
        };

        const char* LootGlyph(std::string_view kind)
        {
            const auto found = std::ranges::find(LootGlyphs, kind, &std::pair<std::string_view, const char*>::first);
            return found != std::end(LootGlyphs) ? found->second : "package";
        }

        markers::Marker Pin(float x, float y, float z, std::uint32_t colour, const char* glyph, std::string label, float distance,
            const Choice* style)
        {
            markers::Marker pin;
            pin.position[0] = x;
            pin.position[1] = y;
            pin.position[2] = z;
            pin.colour = colour;
            pin.glyph = glyph;
            pin.label = std::move(label);
            pin.distance = distance;
            pin.show = markers::Picked(*style);
            return pin;
        }

        // One kind of creature being marked, kept between frames.
        struct Marked
        {
            bool shown = false;
            game::world::Search<game::world::Seen> search;
            std::vector<game::world::Seen> seen;
            // Health is on each class's own scale, like 0.15 for a rat and 1001 for someone the story keeps alive. The
            // game keeps no maximum, so each bar is against the most that creature has been seen with.
            std::unordered_map<std::uintptr_t, float> fullHealth;
        };

        // Keeps one kind of creature marked: searches the entities a part at a time and follows the ones found every frame.
        void MarkCreatures(const char* kind, bool on, bool enemies, std::uint32_t colour, Marked& marked)
        {
            auto& seen = marked.seen;
            auto& full = marked.fullHealth;
            if (!on)
            {
                if (marked.shown)
                    markers::Set(kind, {});
                marked.shown = false;
                marked.search = {};
                seen.clear();
                full.clear();
                return;
            }
            if (game::world::FindCreatures(marked.search, markerRange->Value(), enemies))
            {
                seen = std::exchange(marked.search.found, {});
                std::erase_if(full, [&](const auto& entry) {
                    return std::none_of(seen.begin(), seen.end(), [&](const auto& each) { return each.entity == entry.first; });
                });
            }
            game::world::Follow(seen);
            std::vector<markers::Marker> found;
            found.reserve(seen.size());
            for (const auto& each : seen)
            {
                float& most = full[each.entity];
                most = std::max(most, each.health);
                auto pin = Pin(each.position[0], each.position[1] + MarkerHeight, each.position[2], colour, enemies ? "skull" : "user",
                    enemies ? "Enemy" : "Friend", each.distance, enemies ? enemyStyle : friendStyle);
                pin.bar = std::clamp(each.health / most, 0.0f, 1.0f);
                found.push_back(std::move(pin));
            }
            markers::Set(kind, std::move(found));
            marked.shown = true;
        }

        markers::Marker PlaceMarker(const game::map::Place& place, const float* here, std::uint32_t colour, const char* glyph,
            const std::string& label, const Choice* style)
        {
            const float y = std::isnan(place.y) ? here[1] + PlaceHeight : place.y + MarkerHeight;
            const float distance = std::hypot(place.x - here[0], place.z - here[2]);
            return Pin(place.x, y, place.z, colour, glyph, label, distance, style);
        }

        void MarkLoot()
        {
            static game::world::Search<game::world::Loot> search;
            static std::vector<game::world::Loot> loot;
            static bool shown = false;
            static ULONGLONG nextLabels = 0;
            if (!markLoot || HudHidden())
            {
                if (shown)
                    markers::Set("loot", {});
                shown = false;
                search = {};
                loot.clear();
                nextLabels = 0;
                return;
            }
            const ULONGLONG now = GetTickCount64();
            const float* here = game::travel::Position();
            if (!here)
                return;
            if (game::world::FindLoot(search, markerRange->Value()))
                loot = std::exchange(search.found, {});
            if (now < nextLabels)
                return;
            nextLabels = now + LootLabelMs;
            std::vector<markers::Marker> found;
            found.reserve(loot.size());
            for (const auto& each : loot)
            {
                const float* at = each.seen.position;
                const float distance = std::hypot(at[0] - here[0], at[1] - here[1], at[2] - here[2]);
                found.push_back(Pin(at[0], at[1] + LootHeight, at[2], LootColour, LootGlyph(each.kind), each.kind, distance, lootStyle));
            }
            markers::Set("loot", std::move(found));
            shown = true;
        }

        void MarkMap()
        {
            static bool shownObjective = false, shownPlaces = false;
            static ULONGLONG next = 0;
            const bool objectiveOn = markObjective && !HudHidden(), placesOn = markPlaces && !HudHidden();
            if (!objectiveOn && shownObjective)
                markers::Set("objective", {});
            if (!placesOn && shownPlaces)
                markers::Set("places", {});
            shownObjective = shownObjective && objectiveOn;
            shownPlaces = shownPlaces && placesOn;
            const ULONGLONG now = GetTickCount64();
            const float* here = game::travel::Position();
            if ((!objectiveOn && !placesOn) || now < next || !here)
                return;
            next = now + MapSearchMs;
            const auto places = game::map::Places(true);
            if (objectiveOn)
            {
                std::vector<markers::Marker> found;
                if (const auto objective = game::map::Objective(places))
                    found.push_back(PlaceMarker(*objective, here, ObjectiveColour, "flag", "Objective", objectiveStyle));
                markers::Set("objective", std::move(found));
                shownObjective = true;
            }
            if (placesOn)
            {
                std::vector<markers::Marker> found;
                // The main objective's mark is Mark Objective's. Side tasks, like a teddy to find, stay.
                for (const auto& place : places)
                    if (place.task != game::map::Place::Task::Main)
                        found.push_back(PlaceMarker(place, here, PlaceColour, "map-pin", place.label, placeStyle));
                markers::Set("places", std::move(found));
                shownPlaces = true;
            }
        }

        // An hour of the day as a clock shows it, like 14:30.
        std::string ClockText(float hour)
        {
            const int minutes = static_cast<int>(std::lround(hour * 60.0f)) % (24 * 60);
            return std::format("{:02}:{:02}", minutes / 60, minutes % 60);
        }

        // A typed hour, as 14:30, 14.5 or 14.
        std::optional<float> ClockHour(std::string_view text)
        {
            const auto colon = text.find(':');
            if (colon == std::string_view::npos)
                return Number(text);
            const auto hours = Number(text.substr(0, colon));
            const auto minutes = Number(text.substr(colon + 1));
            if (!hours || !minutes || *hours < 0 || *minutes < 0 || *minutes >= 60)
                return std::nullopt;
            return *hours + *minutes / 60.0f;
        }

        Result SetLights(bool on)
        {
            const int changed = game::lights::Set(lightRange->Value(), on);
            if (changed < 0)
                return Failed("Can't right now.");
            if (changed == 0)
                return Done(on ? "Nothing to light in range." : "Nothing to put out in range.");
            return Done(std::format("{} {}.", changed, on ? "lit" : "put out"));
        }

        // Part of a preset's name the way the list shows it, like "Desert 0" for desert_0.
        std::string WeatherLabel(std::string text)
        {
            std::ranges::replace(text, '_', ' ');
            if (!text.empty())
                text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
            return text;
        }

        void AddWeather(Page& page)
        {
            // By their entry's key. Game thread only.
            static std::unordered_map<std::uint64_t, std::string> names;
            auto* list = Make<Browser>("world.weather", "Weather", "The kinds of weather loaded right now.");
            list->categories = {{"Weather", "cloud", "blue"}};
            list->primary = {"Set",
                [](const browse::Entry& entry, int) -> browse::Outcome {
                    const auto found = names.find(entry.key);
                    if (found == names.end() || !game::weather::Set(found->second))
                        return {"Can't right now.", true};
                    return {entry.name};
                },
                1, "", "Blends over. The level can change it."};
            AddBrowser(page, "Weather", list);
            locks::Gameplay(list, {"console", "string pool"});
            locks::Console(list, {"weather"});

            ticker::WhileMenuOpen([list, last = std::chrono::steady_clock::time_point{}]() mutable {
                const auto now = std::chrono::steady_clock::now();
                if (!list->Listed() || now - last < std::chrono::seconds(1) || !list->Blocked().empty())
                    return;
                last = now;
                names.clear();
                std::vector<browse::Entry> entries;
                auto presets = game::weather::Presets();
                // Names are like m3\desert\desert_0, with the chapter's folder before the last part.
                const auto folder = [](const game::weather::Preset& preset) {
                    const auto end = preset.name.rfind('\\');
                    return end == std::string::npos ? std::string() : preset.name.substr(0, end);
                };
                // The chapter whose weather is on comes first.
                if (const auto current = std::ranges::find_if(presets, &game::weather::Preset::current); current != presets.end())
                    std::ranges::stable_partition(presets, [&, here = folder(*current)](const auto& each) { return folder(each) == here; });
                for (auto& preset : presets)
                {
                    const std::string chapter = folder(preset);
                    browse::Entry entry;
                    entry.key = std::hash<std::string>{}(preset.name);
                    entry.name = WeatherLabel(preset.name.substr(chapter.empty() ? 0 : chapter.size() + 1));
                    entry.group = WeatherLabel(chapter.substr(chapter.rfind('\\') + 1));
                    entry.detail = preset.current ? "On now" : "";
                    entry.about = "Name: " + preset.name;
                    names[entry.key] = std::move(preset.name);
                    entries.push_back(std::move(entry));
                }
                list->Set(std::move(entries));
            });
        }

        void AddNewGamePlus(Page& page)
        {
            using Option = game::newgameplus::Option;
            auto& tab = AddTab(page, "New Game Plus");
            const auto option = [](const char* id, const char* label, const char* help, Option which) {
                auto* row = Switch(id, label, help, {"new game plus options"});
                row->tick = [which] { game::newgameplus::Set(which, true); };
                row->restore = [which] { game::newgameplus::Set(which, false); };
                return row;
            };
            Add(tab, "Enemies",
                {
                    option("world.plus.armored", "Armored Enemies", "Human enemies wear better armor.", Option::ArmoredEnemies),
                    option("world.plus.grenadiers", "Grenadiers", "Human enemies throw more grenades.", Option::Grenadiers),
                    option("world.plus.sneaky", "Sneaky Combat", "Human enemies fight sneakier.", Option::SneakyCombat),
                    option("world.plus.tough", "Tough Creatures", "Creatures have thicker hides.", Option::ToughCreatures),
                }).Look("skull", "rose");
            Add(tab, "World",
                {
                    option("world.plus.radiation", "Radiation Mode", "More places are radioactive.", Option::Radiation),
                    option("world.plus.bad_weather", "Bad Weather", "Bad weather comes more often.", Option::BadWeather),
                    option("world.plus.real_time", "Real Time Weather", "A day lasts 24 real hours.", Option::RealTimeWeather),
                    option("world.plus.backpack", "Backpack Limit", "Craft supplies at a workbench only.", Option::BackpackLimit),
                }).Look("globe", "amber");
        }

        void AddMarkers(Page& page)
        {
            auto& tab = AddTab(page, "Markers");
            const locks::Needs creatures = {"camera", "entity registry", "npc damage apply"};
            const locks::Needs onMap = {"camera", "world to map", "string pool"};

            auto* enemies = Switch("world.markers.enemies", "Mark Enemies", "Through walls, with distance and health.", creatures);
            Follow(enemies, markEnemies);
            auto* friends = Switch("world.markers.friends", "Mark Friends", "Everyone on your side, through walls.", creatures);
            Follow(friends, markFriends);
            auto* loot = Switch("world.markers.loot", "Mark Loot", "Supplies, ammo, parts and loose guns.", {"camera", "entity registry", "string pool"});
            Follow(loot, markLoot);
            auto* objective = Switch("world.markers.objective", "Mark Objective", "Your objective's X and how far it is.", onMap);
            Follow(objective, markObjective);
            auto* places = Switch("world.markers.places", "Mark Map Places", "Every place on your map, with its name.", onMap);
            Follow(places, markPlaces);
            markerRange = Make<Slider>("world.markers.range", "Marker Range", "For enemies, friends and loot.", 25.0f, 500.0f, 25.0f,
                100.0f, " m");
            const auto style = [](Toggle* row) {
                auto* made = markers::ShowRow(row->Id() + "style");
                row->options.push_back(made);
                return made;
            };
            enemyStyle = style(enemies);
            friendStyle = style(friends);
            lootStyle = style(loot);
            objectiveStyle = style(objective);
            placeStyle = style(places);
            Add(tab, "Markers", {enemies, friends, loot, objective, places, markerRange}).Look("map-pin", "cyan");
            markers::AddRows(tab, "world.markers.look");

            markers::SetProjector(&game::world::Project);
            game::frame::Every("Mark Enemies", [] {
                static Marked marked;
                MarkCreatures("enemies", markEnemies && !HudHidden(), true, EnemyColour, marked);
            });
            game::frame::Every("Mark Friends", [] {
                static Marked marked;
                MarkCreatures("friends", markFriends && !HudHidden(), false, FriendColour, marked);
            });
            game::frame::Every("Mark Loot", MarkLoot);
            game::frame::Every("Mark Map", MarkMap);
        }
    }

    void AddWorld()
    {
        auto& page = AddPage("World", "globe");
        auto& tab = AddTab(page, "General");

        auto* gameSpeed = Scale("world.time.speed", "Game Speed", "Back to normal when the game starts.", 0.25f, 4.0f, 0.25f,
            {"time scale"});
        gameSpeed->saved = false;
        gameSpeed->tick = [gameSpeed] { speed = gameSpeed->Value(); };
        gameSpeed->restore = [] {
            speed = 1.0f;
            if (float* factor = game::world::SpeedFactor())
                *factor = 1.0f;
        };
        auto* daySpeed = Scale("world.time.day_speed", "Day Speed", "0x stops the clock at this hour.", 0.0f, 20.0f, 0.5f,
            {"cgame::on_frame"});
        Bind(daySpeed, &game::world::SetDaySpeed);
        auto* hour = Make<Slider>("world.time.hour", "Hour", "The hour Set Time Of Day moves to.", 0.0f, 23.5f, 0.5f, 12.0f, "");
        hour->text = ClockText;
        hour->parse = ClockHour;
        auto* setTime = Act("world.time.set", "Set Time Of Day", "Moves the clock on to that hour.",
            [hour] { return game::world::SetTimeOfDay(hour->Value()) ? Done() : Failed("No clock to set here."); }, {"set game time"});
        setTime->read = [] {
            const auto now = game::world::TimeOfDay();
            return now ? ClockText(*now) : std::string();
        };
        Add(tab, "Time", {gameSpeed, daySpeed, hour, setTime}).Look("clock", "blue");

        game::frame::Every("Game Speed", [] {
            // Only writes while it's off normal, plus once on the way back, so the engine's own resets stand.
            static float applied = 1.0f;
            const float wanted = speed;
            if (wanted == 1.0f && applied == 1.0f)
                return;
            float* factor = game::world::SpeedFactor();
            if (!factor)
                return;
            if (wanted != applied)
                xt::log::Info("world: game speed {:.2f}x", wanted);
            *factor = wanted;
            applied = wanted;
        });

        auto* nobody = Switch("world.combat.nobody_hurt", "Nobody Gets Hurt", "Nothing takes damage, you or enemies.", {"cheat flags"});
        Follow(nobody, nobodyHurt);
        Mirror("Nobody Gets Hurt", game::cheats::Flag::GlobalGod, nobodyHurt);
        Add(tab, "Combat", {nobody}).Look("shield", "rose");

        const locks::Needs lamps = {"lamp state setter", "entity registry"};
        lightRange = Make<Slider>("world.lights.range", "Light Range", "How far Light and Put Out reach.", 5.0f, 100.0f, 5.0f,
            25.0f, " m");
        Add(tab, "Lights",
            {
                lightRange,
                Act("world.lights.light_all", "Light Everything", "Lights lamps, candles and fires.", [] { return SetLights(true); }, lamps),
                Act("world.lights.put_out_all", "Put Out Everything", "Puts out lamps, candles and fires.",
                    [] { return SetLights(false); }, lamps),
            }).Look("flame", "amber");

        AddWeather(page);
        AddNewGamePlus(page);
        AddMarkers(page);
    }
}
