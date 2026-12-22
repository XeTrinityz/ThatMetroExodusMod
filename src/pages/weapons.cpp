#include "pages/pages.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "game/cheats.h"
#include "game/entities.h"
#include "game/frame.h"
#include "game/guns.h"
#include "game/travel.h"
#include "game/upgrades.h"
#include "game/weapons.h"
#include "pages/rows.h"
#include "xt/core/log.h"
#include "xt/features/browser.h"
#include "xt/features/ticker.h"

namespace tmem::pages
{
    namespace
    {
        using namespace xt;
        using namespace xt::catalog;

        std::atomic<bool> unlimitedAmmo = false;
        std::atomic<bool> unlimitedThrowables = false;

        // Damage and One Hit Kills share the one scale the game layer takes.
        constexpr float OneHitScale = 100.0f;
        std::atomic<float> damageScale = 1.0f;
        std::atomic<bool> oneHitKills = false;

        void ApplyDamage()
        {
            game::weapons::SetDamageScale(oneHitKills ? OneHitScale : damageScale.load());
        }

        // The guns the Guns tab lists now. Game thread only.
        std::vector<game::guns::Found> guns;

        // A copy waiting to be taken. It can take a frame or two to exist. Game thread only.
        constexpr int TakeFrames = 30;
        struct Taking
        {
            bool active = false;
            std::uint32_t id = 0;
            int framesLeft = 0;
            std::string label;
        };
        Taking taking;
        Button* give = nullptr;

        browse::Outcome Waiting()
        {
            browse::Outcome outcome;
            outcome.pending = true;
            return outcome;
        }

        browse::Outcome Give(const browse::Entry& entry, int)
        {
            const auto found = std::ranges::find(guns, entry.name, &game::guns::Found::label);
            const auto copy = found != guns.end() ? game::guns::Copy(*found) : std::nullopt;
            if (!copy)
                return {"That gun is gone.", true};
            taking = {true, *copy, TakeFrames, found->label};
            return Waiting();
        }

        // How a gun reads in the list. One that isn't here shows its name alone.
        struct Look
        {
            std::string_view label;
            const char* symbol;
            const char* type;
            const char* about;
        };
        constexpr Look Looks[] = {
            {"Ashot", "pistol", "Shotgun", "Starts out with a single shot. Strong up close."},
            {"Bastard", "rifle", "Submachine gun", "Best at short range."},
            {"Bulldog", "rifle", "Assault rifle", "Hits harder than the Kalash and fires slower."},
            {"Flamethrower", "flame", "Flamethrower", "Burns anything close to you."},
            {"Gatling", "magazine", "Machine gun", "Fires very fast."},
            {"Helsing", "crosshair", "Pneumatic", "Fires bolts with air pressure. Pump it up by hand."},
            {"Kalash", "rifle", "Assault rifle", "An all-round automatic rifle."},
            {"Revolver", "pistol", "Handgun", "Powerful, with a heavy kick."},
            {"Sammy", "rifle", "Assault rifle", "Sam's rifle. Made for incendiary rounds."},
            {"Shambler", "rifle", "Shotgun", "Holds its shells in a revolving drum. Slow to reload."},
            {"Stallion", "pistol", "Handgun", "Sam's semi-automatic pistol."},
            {"Tikhar", "gauge", "Pneumatic", "Fires ball bearings with air pressure. Pump it up by hand."},
            {"Valve", "binoculars", "Sniper rifle", "A bolt-action rifle for long range."},
        };

        // What the level has to copy from, about once a second while the menu is open.
        void ListGuns(Browser* list)
        {
            guns = game::guns::InLevel();
            std::vector<browse::Entry> entries;
            for (const auto& gun : guns)
            {
                browse::Entry entry;
                entry.key = std::hash<std::string>{}(gun.label);
                entry.name = gun.label;
                if (const auto look = std::ranges::find(Looks, gun.label, &Look::label); look != std::end(Looks))
                {
                    entry.symbol = look->symbol;
                    entry.detail = look->type;
                    entry.about = look->about;
                }
                entries.push_back(std::move(entry));
            }
            list->Set(std::move(entries));
        }

        void AddGuns(Page& page)
        {
            const locks::Needs needs = {"shot interval", "entity registry", "entity_clone", "entity ref", "take queue",
                "post_message", "item usable", "string pool"};
            auto* list = Make<Browser>("weapons.guns", "Guns", "Only guns in this level can be given.");
            list->categories = {{"Guns", "rifle", "amber"}};
            list->primary = {"Give", &Give, 1, "", "A copy with its parts. Takes its slot."};
            AddBrowser(page, "Guns", list);
            locks::Gameplay(list, needs);
            give = list->run;

            ticker::WhileMenuOpen([list, last = std::chrono::steady_clock::time_point{}]() mutable {
                const auto now = std::chrono::steady_clock::now();
                if (now - last < std::chrono::seconds(1) || !list->Blocked().empty())
                    return;
                last = now;
                ListGuns(list);
            });

            game::frame::Every("Give gun", [] {
                if (!taking.active)
                    return;
                if (game::guns::Take(taking.id))
                {
                    taking.active = false;
                    give->Flash(taking.label);
                }
                else if (--taking.framesLeft <= 0)
                {
                    taking.active = false;
                    xt::log::Warn("weapons: copy #{} never showed up to take", taking.id);
                    give->Flash("The copy never showed up.", true);
                }
            });
        }
    }

    void AddWeapons()
    {
        auto& page = AddPage("Weapons", "crosshair");
        auto& tab = AddTab(page, "General");

        auto* ammo = Switch("weapons.ammo.unlimited_ammo", "Unlimited Ammo", "Your guns never run out of ammo.",
            {"cheat flags", "ammo check", "ammo check 2"});
        Follow(ammo, unlimitedAmmo);
        auto* clip = Switch("weapons.ammo.unlimited_clip", "Unlimited Clip", "The magazine never empties.", {"weapon clip"});
        Bind(clip, &game::weapons::SetUnlimitedClip);
        auto* throwables = Switch("weapons.ammo.unlimited_throwables", "Unlimited Throwables", "Knives and grenades aren't used up.",
            {"cheat flags", "throwable use"});
        Follow(throwables, unlimitedThrowables);
        auto* pressure = Switch("weapons.ammo.keep_pressure", "Pressure Never Drops", "No pumping the Tikhar or Helsing.",
            {"set_air_pressure"});
        Bind(pressure, &game::weapons::SetKeepPressure);
        Add(tab, "Ammo", {ammo, clip, throwables, pressure}).Look("magazine", "amber");

        auto* recoil = Switch("weapons.handling.no_recoil", "No Recoil", "Shots don't kick your view or the gun.", {"weapon recoil"});
        Bind(recoil, &game::weapons::SetNoRecoil);
        auto* sway = Switch("weapons.handling.no_sway", "No Turn Sway", "The gun doesn't lag when you turn.", {"weapon sway"});
        Bind(sway, &game::weapons::SetNoSway);
        auto* clean = Switch("weapons.handling.always_clean", "Always Clean", "Guns never get dirty and never jam.",
            {"weapon dirt", "weapon jam"});
        Bind(clean, &game::weapons::SetAlwaysClean);
        auto* rate = Scale("weapons.handling.fire_rate", "Fire Rate", "Your guns only. Enemies stay normal.", 1.0f, 4.0f, 0.25f,
            {"shot interval"});
        Bind(rate, &game::weapons::SetFireRate);
        auto* damage = Scale("weapons.handling.damage", "Damage", "Your hits only. Enemies hit as hard.", 1.0f, 10.0f, 0.5f,
            {"damage apply", "npc damage apply", "bare damage apply"});
        damage->tick = [damage] {
            damageScale = damage->Value();
            ApplyDamage();
        };
        damage->restore = [] {
            damageScale = 1.0f;
            ApplyDamage();
        };
        auto* oneHit = Switch("weapons.handling.one_hit_kills", "One Hit Kills", "Your hits kill. Careful near friends.",
            {"damage apply", "npc damage apply", "bare damage apply"});
        oneHit->tick = [] {
            oneHitKills = true;
            ApplyDamage();
        };
        oneHit->restore = [] {
            oneHitKills = false;
            ApplyDamage();
        };
        Add(tab, "Handling", {recoil, sway, clean, rate, damage, oneHit}).Look("rifle", "blue");

        auto* attachments = Act("weapons.attachments.all", "Get All Attachments", "Fit them at a workbench.",
            [] { return Added(game::upgrades::GiveAllAttachments()); }, {"upgrade add", "string pool"});
        attachments->confirm = "Adds every weapon attachment you don't have yet. They stay in your save.";
        Add(tab, "Attachments", {attachments}).Look("toolbox", "emerald");

        AddGuns(page);

        Mirror("Unlimited Ammo", game::cheats::Flag::UnlimitedAmmo, unlimitedAmmo);
        Mirror("Unlimited Throwables", game::cheats::Flag::UnlimitedThrowables, unlimitedThrowables);
    }
}
