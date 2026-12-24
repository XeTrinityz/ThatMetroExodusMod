#include "pages/pages.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>
#include <windows.h>

#include "game/chapters.h"
#include "game/cheats.h"
#include "game/engine.h"
#include "game/frame.h"
#include "game/map.h"
#include "game/player.h"
#include "game/travel.h"
#include "game/world.h"
#include "pages/rows.h"
#include "xt/core/log.h"
#include "xt/core/tomlfile.h"
#include "xt/features/browser.h"
#include "xt/features/ticker.h"

namespace tmem::pages
{
    namespace
    {
        using namespace xt;
        using namespace xt::catalog;

        // Saved positions, five for each level, kept in positions.toml. A position only means something in its own
        // level. Read before the game hook goes in, then game thread only.
        struct Spot
        {
            bool saved = false;
            float position[3] = {};
        };
        constexpr const char* SpotsFile = "positions";
        using Slots = std::array<Spot, 5>;
        std::unordered_map<std::string, Slots> spots;
        // Where the player was before the last teleport, and in which level.
        Spot before;
        std::string beforeLevel;
        Choice* slot = nullptr;
        // Which slots are filled in this level, a bit each, for the menu to ask before saving over one.
        std::atomic<unsigned> filledSlots = 0;

        void NoteFilled()
        {
            unsigned filled = 0;
            if (const auto level = spots.find(game::LevelName()); level != spots.end())
                for (std::size_t i = 0; i < level->second.size(); ++i)
                    filled |= level->second[i].saved ? 1u << i : 0u;
            filledSlots = filled;
        }

        std::string Metres(float metres)
        {
            return metres < 1000.0f ? std::format("{:.0f} m", metres) : std::format("{:.1f} km", metres / 1000.0f);
        }

        // How far a saved position is from the player, the way a row shows it, or nothing without a player.
        std::string Away(const Spot& spot)
        {
            const float* here = game::travel::Position();
            if (!here)
                return {};
            return Metres(std::hypot(spot.position[0] - here[0], spot.position[1] - here[1], spot.position[2] - here[2]));
        }

        void LoadSpots()
        {
            const auto file = tomlfile::Load(SpotsFile, "no saved positions");
            const auto* levels = file ? (*file)["levels"].as_table() : nullptr;
            if (!levels)
                return;
            for (const auto& [level, value] : *levels)
            {
                const auto* saved = value.as_table();
                if (!saved)
                    continue;
                Slots& slots = spots[std::string(level.str())];
                for (std::size_t i = 0; i < slots.size(); ++i)
                {
                    const auto* position = (*saved)[std::format("slot{}", i + 1)].as_array();
                    if (!position || position->size() != 3)
                        continue;
                    Spot spot{true, {}};
                    bool whole = true;
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        const auto number = (*position)[axis].value<double>();
                        whole = whole && number && std::isfinite(*number);
                        spot.position[axis] = static_cast<float>(number.value_or(0.0));
                    }
                    if (whole)
                        slots[i] = spot;
                }
            }
        }

        void SaveSpots()
        {
            toml::table levels;
            for (const auto& [level, slots] : spots)
            {
                toml::table saved;
                for (std::size_t i = 0; i < slots.size(); ++i)
                    if (slots[i].saved)
                        saved.insert_or_assign(std::format("slot{}", i + 1),
                            toml::array{double{slots[i].position[0]}, double{slots[i].position[1]}, double{slots[i].position[2]}});
                if (!saved.empty())
                    levels.insert_or_assign(level, std::move(saved));
            }
            toml::table root;
            root.insert_or_assign("levels", std::move(levels));
            tomlfile::Save(SpotsFile, root);
        }

        // The places the Places tab lists now, by their entry's key. Game thread only.
        std::unordered_map<std::uint64_t, game::map::Place> places;

        // A place teleport waiting for the ground under it. The landing query can miss on any one frame, so it's asked each
        // frame for a couple of seconds. Game thread only.
        constexpr int ArriveFrames = 120;
        struct Arriving
        {
            bool active = false;
            game::map::Place target;
            int framesLeft = 0;
            // The row that asked, for how it ends.
            Feature* row = nullptr;
        };
        Arriving arriving;

        // Holds God Mode on for a while after dropping in on a place, so the fall can't hurt.
        constexpr ULONGLONG FallGuardMs = 4000;
        std::atomic<bool> fallGuard = false;
        std::atomic<ULONGLONG> fallGuardUntil = 0;

        // Noclip flies you where the camera looks, through walls, hovering when you let go. Its position is kept here and
        // put back every frame, so gravity and the game's own movement never add up.
        constexpr float FlySpeed = 8.0f;
        constexpr float FlySprintSpeed = 32.0f;
        std::atomic<bool> noclip = false;
        std::atomic<float> flyScale = 1.0f;
        struct Flight
        {
            bool active = false;
            float position[3] = {};
            ULONGLONG last = 0;
        };
        Flight flight;

        void Fly()
        {
            using namespace game::player;
            const float* here = game::travel::Position();
            const float* forward = game::world::CameraForward();
            if (!noclip || !here || !forward)
            {
                if (flight.active)
                {
                    // Coming down from a flight can be a long fall.
                    fallGuardUntil = GetTickCount64() + FallGuardMs;
                    fallGuard = true;
                    flight.active = false;
                }
                return;
            }
            const ULONGLONG now = GetTickCount64();
            if (!flight.active)
            {
                flight = {true, {here[0], here[1], here[2]}, now};
                xt::log::Info("travel: noclip from {:.2f} {:.2f} {:.2f}", here[0], here[1], here[2]);
            }
            const float seconds = std::min(static_cast<float>(now - flight.last) / 1000.0f, 0.1f);
            flight.last = now;

            const std::uint32_t moves = HeldMoves();
            const auto axis = [moves](std::uint32_t plus, std::uint32_t minus) {
                return static_cast<float>((moves & plus) != 0) - static_cast<float>((moves & minus) != 0);
            };
            const float ahead = axis(held::Forward, held::Back), side = axis(held::Right, held::Left), up = axis(held::Jump, held::Crouch);
            // The camera's right, level with the ground, for a y up world that turns clockwise seen from above.
            const float flat = std::hypot(forward[0], forward[2]);
            const float rightX = flat > 0.001f ? forward[2] / flat : 1.0f, rightZ = flat > 0.001f ? -forward[0] / flat : 0.0f;
            float step[3] = {forward[0] * ahead + rightX * side, forward[1] * ahead + up, forward[2] * ahead + rightZ * side};
            const float length = std::sqrt(step[0] * step[0] + step[1] * step[1] + step[2] * step[2]);
            if (length > 0.001f)
            {
                const float distance = ((moves & held::Sprint) ? FlySprintSpeed : FlySpeed) * flyScale * seconds / length;
                for (int i = 0; i < 3; ++i)
                    flight.position[i] += step[i] * distance;
            }
            game::travel::Hold(flight.position);
        }

        // Remembers where the player stood, for Go Back.
        bool Go(const float* target)
        {
            const float* here = game::travel::Position();
            if (!here)
                return false;
            before = {true, {here[0], here[1], here[2]}};
            beforeLevel = game::LevelName();
            return game::travel::Teleport(target);
        }

        Result GoTo(const float* target)
        {
            return Go(target) ? Done() : Failed("No player yet.");
        }

        void Arrive()
        {
            if (!arriving.active)
                return;
            const auto landing = game::travel::LandingNear(arriving.target.x, arriving.target.z);
            if (!landing)
            {
                if (--arriving.framesLeft <= 0)
                {
                    arriving.active = false;
                    xt::log::Warn("travel: no ground found under '{}'", arriving.target.label);
                    arriving.row->Flash("No ground found there.", true);
                }
                return;
            }
            arriving.active = false;
            const float position[3] = {landing->x, landing->y + 0.5f, landing->z};
            fallGuardUntil = GetTickCount64() + FallGuardMs;
            fallGuard = true;
            const Result result = GoTo(position);
            arriving.row->Flash(result.failed || !result.text.empty() ? result.text : arriving.target.label, result.failed);
        }

        // A jump to where the player looks, asked again for a few frames the same way. Game thread only.
        constexpr int BlinkFrames = 30;
        constexpr float BlinkReach = 500.0f;
        int blinkFramesLeft = 0;
        Button* blink = nullptr;

        void Blink()
        {
            if (blinkFramesLeft <= 0)
                return;
            const float* forward = game::world::CameraForward();
            const auto landing = forward ? game::travel::LandingAhead(forward, BlinkReach) : std::nullopt;
            if (!landing)
            {
                if (--blinkFramesLeft <= 0)
                    blink->Flash("Nowhere to stand there.", true);
                return;
            }
            blinkFramesLeft = 0;
            const float position[3] = {landing->x, landing->y + 0.1f, landing->z};
            const Result result = GoTo(position);
            blink->Flash(result.text, result.failed);
        }

        // What the map shows for this part of the level, every couple of seconds while the list is on screen. Reading
        // it resolves every mark's object.
        void ListPlaces(Browser* list)
        {
            const float* here = game::travel::Position();
            places.clear();
            std::unordered_map<std::string, std::uint64_t> seen;
            std::vector<browse::Entry> entries;
            for (auto& place : game::map::Places(true))
            {
                browse::Entry entry;
                // Two marks can share a name, so the second and later ones count up from the first's key.
                entry.key = std::hash<std::string>{}(place.label) + seen[place.label]++;
                entry.name = place.label.empty() ? std::string("Unnamed place") : place.label;
                entry.category = place.task == game::map::Place::Task::Main ? 0 : place.task == game::map::Place::Task::Side ? 1 : 2;
                entry.values[0] = here ? std::hypot(place.x - here[0], place.z - here[2]) : 0.0f;
                places[entry.key] = std::move(place);
                entries.push_back(std::move(entry));
            }
            list->Set(std::move(entries));
        }

        void AddPlaces(Page& page)
        {
            const locks::Needs needs = {"world to map", "physics scene", "string pool"};
            auto* list = Make<Browser>("travel.places", "Places", "Takes you to a place on your map.");
            list->categories = {{"Objective", "flag", "amber"}, {"Tasks", "clipboard", "emerald"}, {"Places", "map-pin", "blue"}};
            list->columns = {{"Distance", " m", &Metres}};
            list->primary = {"Go",
                [list](const browse::Entry& entry, int) -> browse::Outcome {
                    const auto found = places.find(entry.key);
                    if (found == places.end())
                        return {"That place is gone.", true};
                    arriving = {true, found->second, ArriveFrames, list->run};
                    browse::Outcome waiting;
                    waiting.pending = true;
                    return waiting;
                },
                1, "", "Onto the ground or a roof there."};
            AddBrowser(page, "Places", list);
            // Closest first.
            if (list->sort)
                list->sort->Pick(2);
            locks::Gameplay(list, needs);

            ticker::WhileMenuOpen([list, last = std::chrono::steady_clock::time_point{}]() mutable {
                const auto now = std::chrono::steady_clock::now();
                if (!list->Listed() || now - last < std::chrono::seconds(2) || !list->Blocked().empty())
                    return;
                last = now;
                ListPlaces(list);
            });
        }

        void AddChapters(Page& page)
        {
            auto* list = Make<Browser>("travel.chapters", "Chapters", "Starts a chapter of the story.");
            list->categories = {{"Chapters", "book", "amber"}};
            list->columns = {{"Chapter", "", [](float number) { return std::format("{:.0f}", number); }}};
            list->primary = {"Start",
                [](const browse::Entry& entry, int) -> browse::Outcome {
                    if (!game::chapters::Start(game::chapters::All()[entry.key]))
                        return {"Can't right now.", true};
                    return {entry.name};
                },
                1, "Leaves this chapter now. The next autosave replaces an old one.", "From its beginning."};
            AddBrowser(page, "Chapters", list);
            // In story order.
            if (list->sort)
                list->sort->Pick(2);
            locks::Gameplay(list, {"console", "string pool"});
            locks::Console(list, {"change_map"});

            ticker::WhileMenuOpen([list, last = std::string("none")]() mutable {
                const std::string level = game::LevelName();
                if (!list->Listed() || level == last)
                    return;
                last = level;
                std::vector<browse::Entry> entries;
                for (const auto& chapter : game::chapters::All())
                {
                    browse::Entry entry;
                    entry.key = entries.size();
                    entry.name = chapter.name;
                    entry.detail = level == chapter.level ? "You're here" : "";
                    entry.values[0] = static_cast<float>(entries.size() + 1);
                    entries.push_back(std::move(entry));
                }
                list->Set(std::move(entries));
            });
        }
    }

    void AddTravel()
    {
        auto& page = AddPage("Travel", "compass");
        auto& tab = AddTab(page, "General");

        auto* fly = Switch("travel.fly.noclip", "Noclip", "Jump up, crouch down, sprint to go fast.", {"camera"});
        Follow(fly, noclip);
        auto* flySpeed = Scale("travel.fly.speed", "Noclip Speed", "How fast Noclip flies.", 0.25f, 5.0f, 0.25f, {"camera"});
        flySpeed->tick = [flySpeed] { flyScale = flySpeed->Value(); };
        flySpeed->restore = [] { flyScale = 1.0f; };
        blink = Act("travel.fly.blink", "Teleport Where You Look", "To the ground you look at, up to 500 m.",
            [] {
                blinkFramesLeft = BlinkFrames;
                return Pending();
            },
            {"camera", "physics scene"});
        Add(tab, "Fly", {fly, flySpeed, blink}).Look("move", "cyan");

        // The row flashes how the trip ended, and only exists once it's made.
        static Button* objective = nullptr;
        objective = Act("travel.map.objective", "Teleport To Objective", "To your objective's X on the map.",
            [] {
                const auto target = game::map::Objective(game::map::Places());
                if (!target)
                    return Failed("No objective on the map.");
                arriving = {true, *target, ArriveFrames, objective};
                return Pending();
            },
            {"world to map", "physics scene", "string pool"});
        auto* reveal = Act("travel.map.reveal", "Reveal All Map Marks", "Marks every place in this level.",
            [] {
                const int count = game::map::RevealMarks();
                if (count < 0)
                    return Failed("No map yet.");
                return Done(count == 0 ? std::string("Nothing left to reveal.") : std::format("Revealed {}.", count));
            },
            {"map mark", "string pool"});
        reveal->confirm = "Shows every place on this level's map. The menu can't undo it.";
        Add(tab, "Map", {objective, reveal}).Look("map", "emerald");

        // A position is kept under its level's name, which comes out of the string pool.
        const locks::Needs named = {"string pool"};
        slot = Make<Choice>("travel.saved.slot", "Slot", "The slot Save and Teleport use.", std::vector<std::string>{"1", "2", "3", "4", "5"});
        auto* save = Act("travel.saved.save", "Save Position", "Five for each level. Kept for good.",
            [] {
                const float* here = game::travel::Position();
                if (!here)
                    return Failed("No player yet.");
                const std::string level = game::LevelName();
                if (level.empty())
                    return Failed("Can't tell which level this is.");
                const int index = slot->Index();
                spots[level][index] = {true, {here[0], here[1], here[2]}};
                SaveSpots();
                NoteFilled();
                xt::log::Info("travel: saved slot {} in '{}' at {:.2f} {:.2f} {:.2f}", index + 1, level, here[0], here[1], here[2]);
                return Done(std::format("Saved to slot {}.", index + 1));
            },
            named);
        auto* toSlot = Act("travel.saved.go", "Teleport To Slot", "To the slot's position in this level.",
            [] {
                const auto level = spots.find(game::LevelName());
                if (level == spots.end() || !level->second[slot->Index()].saved)
                    return Failed("Nothing saved there in this level.");
                const Spot target = level->second[slot->Index()];
                return GoTo(target.position);
            },
            named);
        save->ask = [] {
            const int index = slot->Index();
            return filledSlots & (1u << index)
                       ? std::format("Slot {} already has a position in this level. Saving replaces it.", index + 1)
                       : std::string();
        };
        toSlot->read = [] {
            NoteFilled();
            const auto level = spots.find(game::LevelName());
            if (level == spots.end() || !level->second[slot->Index()].saved)
                return std::string("Empty");
            return Away(level->second[slot->Index()]);
        };
        auto* back = Act("travel.saved.back", "Go Back", "To where you were before a teleport.",
            [] {
                if (!before.saved || beforeLevel.empty() || beforeLevel != game::LevelName())
                    return Failed("Nowhere to go back to.");
                const Spot target = before;
                return GoTo(target.position);
            },
            named);
        back->read = [] {
            return before.saved && !beforeLevel.empty() && beforeLevel == game::LevelName() ? Away(before) : std::string();
        };
        Add(tab, "Saved Positions", {slot, save, toSlot, back}).Look("bookmark", "purple");

        AddPlaces(page);
        AddChapters(page);
        LoadSpots();

        Mirror("Travel fall guard", game::cheats::Flag::PlayerGod, fallGuard);
        Mirror("Travel fall guard (immortal)", game::cheats::Flag::PlayerImmortal, fallGuard);
        game::frame::Every("Travel to place", Arrive);
        game::frame::Every("Noclip", Fly);
        game::frame::Every("Teleport where you look", Blink);
        game::frame::Every("Travel fall guard", [] {
            if (fallGuard && GetTickCount64() >= fallGuardUntil)
                fallGuard = false;
        });
    }
}
