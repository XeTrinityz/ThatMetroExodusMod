#include "pages/pages.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <windows.h>

#include "game/cheats.h"
#include "game/frame.h"
#include "game/lights.h"
#include "game/map.h"
#include "game/travel.h"
#include "game/world.h"
#include "pages/rows.h"
#include "xt/core/log.h"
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
        // Colours as ImGui packs them: alpha, blue, green, red.
        constexpr std::uint32_t EnemyColour = 0xFF3848FF;
        constexpr std::uint32_t FriendColour = 0xFF6BFF7C;
        constexpr std::uint32_t ObjectiveColour = 0xFF00B0FF;
        constexpr std::uint32_t PlaceColour = 0xFFC8E3E8;
        constexpr std::uint32_t LootColour = 0xFF3CC8FF;
        // Loot doesn't move, so it's looked for less often, and its labels only need to keep up with the player's walking.
        constexpr ULONGLONG LootSearchMs = 500;
        constexpr ULONGLONG LootLabelMs = 100;
        // Loot lies on the floor, so the marker sits just above it.
        constexpr float LootHeight = 0.4f;
        // How often every entity is walked to find what to mark. In between, the ones found are followed each frame.
        constexpr ULONGLONG CreatureSearchMs = 250;
        // The map changes slowly, and reading it resolves every mark's object.
        constexpr ULONGLONG MapSearchMs = 2000;
        // About head height, so the marker sits over them and not at their feet.
        constexpr float MarkerHeight = 1.8f;
        // Places on the map with no object under them have no height. They're drawn this far above the player.
        constexpr float PlaceHeight = 2.0f;

        // One kind of creature being marked, kept between frames.
        struct Marked
        {
            bool shown = false;
            std::vector<game::world::Seen> seen;
            // Health is on each class's own scale, like 0.15 for a rat and 1001 for someone the story keeps alive. The
            // game keeps no maximum, so each bar is against the most that creature has been seen with.
            std::unordered_map<std::uintptr_t, float> fullHealth;
            ULONGLONG next = 0;
        };

        // Keeps one kind of creature marked: walks the entities now and then and follows the ones found every frame.
        void MarkCreatures(const char* kind, const std::atomic<bool>& on, bool enemies, std::uint32_t colour, Marked& marked)
        {
            auto& seen = marked.seen;
            auto& full = marked.fullHealth;
            if (!on)
            {
                if (marked.shown)
                    markers::Set(kind, {});
                marked.shown = false;
                seen.clear();
                full.clear();
                return;
            }
            const ULONGLONG now = GetTickCount64();
            if (now >= marked.next)
            {
                marked.next = now + CreatureSearchMs;
                seen = game::world::Creatures(markerRange->Value(), enemies);
                std::erase_if(full, [&](const auto& entry) {
                    return std::none_of(seen.begin(), seen.end(), [&](const auto& each) { return each.entity == entry.first; });
                });
            }
            else
            {
                game::world::Follow(seen);
            }
            std::vector<markers::Marker> found;
            found.reserve(seen.size());
            for (const auto& each : seen)
            {
                float& most = full[each.entity];
                most = std::max(most, each.health);
                found.push_back({{each.position[0], each.position[1] + MarkerHeight, each.position[2]}, colour,
                    std::format("{:.0f}m", each.distance), each.distance, std::clamp(each.health / most, 0.0f, 1.0f)});
            }
            markers::Set(kind, std::move(found));
            marked.shown = true;
        }

        markers::Marker PlaceMarker(const game::map::Place& place, const float* here, std::uint32_t colour, const std::string& label)
        {
            const float y = std::isnan(place.y) ? here[1] + PlaceHeight : place.y + MarkerHeight;
            const float distance = std::hypot(place.x - here[0], place.z - here[2]);
            return {{place.x, y, place.z}, colour, std::format("{} {:.0f}m", label, distance), distance};
        }

        void MarkLoot()
        {
            static std::vector<game::world::Loot> loot;
            static bool shown = false;
            static ULONGLONG nextSearch = 0, nextLabels = 0;
            if (!markLoot)
            {
                if (shown)
                    markers::Set("loot", {});
                shown = false;
                loot.clear();
                nextSearch = nextLabels = 0;
                return;
            }
            const ULONGLONG now = GetTickCount64();
            const float* here = game::travel::Position();
            if (!here || now < nextLabels)
                return;
            nextLabels = now + LootLabelMs;
            if (now >= nextSearch)
            {
                nextSearch = now + LootSearchMs;
                loot = game::world::LootNear(markerRange->Value());
            }
            std::vector<markers::Marker> found;
            found.reserve(loot.size());
            for (const auto& each : loot)
            {
                const float* at = each.seen.position;
                const float distance = std::hypot(at[0] - here[0], at[1] - here[1], at[2] - here[2]);
                found.push_back({{at[0], at[1] + LootHeight, at[2]}, LootColour, std::format("{} {:.0f}m", each.kind, distance), distance});
            }
            markers::Set("loot", std::move(found));
            shown = true;
        }

        void MarkMap()
        {
            static bool shownObjective = false, shownPlaces = false;
            static ULONGLONG next = 0;
            if (!markObjective && shownObjective)
                markers::Set("objective", {});
            if (!markPlaces && shownPlaces)
                markers::Set("places", {});
            shownObjective = shownObjective && markObjective;
            shownPlaces = shownPlaces && markPlaces;
            const ULONGLONG now = GetTickCount64();
            const float* here = game::travel::Position();
            if ((!markObjective && !markPlaces) || now < next || !here)
                return;
            next = now + MapSearchMs;
            const auto places = game::map::Places(true);
            if (markObjective)
            {
                std::vector<markers::Marker> found;
                if (const auto objective = game::map::Objective(places))
                    found.push_back(PlaceMarker(*objective, here, ObjectiveColour, "Objective"));
                markers::Set("objective", std::move(found));
                shownObjective = true;
            }
            if (markPlaces)
            {
                std::vector<markers::Marker> found;
                // The main objective's mark is Mark Objective's. Side tasks, like a teddy to find, stay.
                for (const auto& place : places)
                    if (place.task != game::map::Place::Task::Main)
                        found.push_back(PlaceMarker(place, here, PlaceColour, place.label));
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
            Add(tab, "Markers", {enemies, friends, loot, objective, places, markerRange}).Look("eye", "cyan");

            markers::SetProjector(&game::world::Project);
            game::frame::Every("Mark Enemies", [] {
                static Marked marked;
                MarkCreatures("enemies", markEnemies, true, EnemyColour, marked);
            });
            game::frame::Every("Mark Friends", [] {
                static Marked marked;
                MarkCreatures("friends", markFriends, false, FriendColour, marked);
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
        auto* hour = Make<Slider>("world.time.hour", "Hour", "The hour Set Time Of Day moves to.", 0.0f, 23.5f, 0.5f, 12.0f, "");
        hour->text = ClockText;
        hour->parse = ClockHour;
        auto* setTime = Act("world.time.set", "Set Time Of Day", "Moves the clock on to that hour.",
            [hour] { return game::world::SetTimeOfDay(hour->Value()) ? Done() : Failed("No clock to set here."); }, {"set game time"});
        setTime->read = [] {
            const auto now = game::world::TimeOfDay();
            return now ? ClockText(*now) : std::string();
        };
        Add(tab, "Time", {gameSpeed, hour, setTime}).Look("clock", "blue");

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

        AddMarkers(page);
    }
}
