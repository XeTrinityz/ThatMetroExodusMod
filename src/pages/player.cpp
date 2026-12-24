#include "pages/pages.h"

#include <atomic>
#include <format>
#include <string>

#include "game/cheats.h"
#include "game/frame.h"
#include "game/player.h"
#include "game/weapons.h"
#include "pages/rows.h"
#include "xt/core/log.h"

namespace tmem::pages
{
    namespace
    {
        using namespace xt::catalog;

        std::atomic<bool> god = false;
        std::atomic<bool> endlessFilter = false;
        std::atomic<bool> fullBattery = false;
        std::atomic<bool> holdFire = false;
        std::atomic<bool> endlessStamina = false;
        std::atomic<bool> unbreakableMask = false;
        std::atomic<float> runSpeed = 1.0f;
        std::atomic<float> jumpHeight = 1.0f;

        // Holds a movement scale every frame, since scripts set these too. Back at 1 it's written once more and then left
        // to the game.
        void HoldScale(const char* name, const std::atomic<float>& wanted, void (*set)(float))
        {
            game::frame::Every(name, [&wanted, set, applied = 1.0f]() mutable {
                const float scale = wanted;
                if (scale != 1.0f || applied != 1.0f)
                    set(scale);
                applied = scale;
            });
        }

        // A 0 to 1 value from the game the way a row shows it, or nothing when there's none to read.
        std::string Percent(const float* value)
        {
            return value ? std::format("{:.0f}%", *value * 100.0f) : std::string();
        }

        xt::Button* KarmaButton(const char* id, const char* label, const char* help, int points)
        {
            auto* row = Act(id, label, help,
                [points] {
                    if (!game::player::AddKarma(points))
                        return Failed("Can't right now.");
                    return Done(std::format("Karma is {}.", game::player::Karma().value_or(0)));
                },
                {"karma"});
            row->confirm = "Karma decides the ending, and this stays in your save.";
            return row;
        }
    }

    void AddPlayer()
    {
        auto& page = AddPage("Player", "user");
        auto& tab = AddTab(page, "Player");

        auto* godRow = Switch("player.survival.god", "God Mode", "Nothing can hurt you.", {"cheat flags"});
        Follow(godRow, god);
        auto* holdFireRow =
            Switch("player.survival.hold_fire", "Enemies Hold Fire", "Enemies see you but never attack.", {"cheat flags"});
        Follow(holdFireRow, holdFire);
        auto* stamina =
            Switch("player.survival.stamina", "Unlimited Stamina", "Sprint and jump as much as you like.", {"stamina drain"});
        stamina->tick = [] {
            game::player::SetInfiniteStamina(true);
            endlessStamina = true;
        };
        stamina->restore = [] {
            game::player::SetInfiniteStamina(false);
            endlessStamina = false;
        };
        auto* battery = Switch("player.survival.battery", "Battery Always Full", "Light and night vision never run flat.");
        Follow(battery, fullBattery);
        auto* heal = Act("player.survival.heal", "Heal", "Fills your health right now.", [] {
            float* health = game::player::Health();
            if (!health || *health <= 0)
                return Failed("Can't heal right now.");
            *health = 1.0f;
            return Done();
        });
        heal->read = [] { return Percent(game::player::Health()); };
        auto* taken = Scale("player.survival.damage_taken", "Damage Taken", "How hard everything hits you.", 0.25f, 5.0f, 0.25f,
            {"damage apply", "npc damage apply", "bare damage apply"});
        Bind(taken, &game::weapons::SetDamageTakenScale);
        Add(tab, "Survival", {godRow, holdFireRow, taken, stamina, battery, heal}).Look("heart", "rose");

        auto* filter = Switch("player.mask.filter", "Filter Lasts Forever", "Your gas mask filter never runs down.", {"cheat flags"});
        Follow(filter, endlessFilter);
        auto* mask = Switch("player.mask.unbreakable", "Unbreakable Gas Mask", "Your gas mask never cracks or breaks.");
        Follow(mask, unbreakableMask);
        auto* repair = Act("player.mask.repair", "Repair Gas Mask", "Fixes your gas mask right now.", [] {
            float* condition = game::player::MaskCondition();
            if (!condition)
                return Failed("No gas mask.");
            xt::log::Info("player: gas mask condition {:.3f}, repaired", *condition);
            *condition = 1.0f;
            return Done();
        });
        repair->read = [] { return Percent(game::player::MaskCondition()); };
        Add(tab, "Gas Mask", {filter, mask, repair}).Look("wind", "teal");

        auto* run = Scale("player.movement.run_speed", "Run Speed", "Walk, run, sprint and crouch speed.", 1.0f, 5.0f, 0.25f);
        run->tick = [run] { runSpeed = run->Value(); };
        run->restore = [] {
            runSpeed = 1.0f;
            game::player::SetRunSpeed(1.0f);
        };
        auto* jump = Scale("player.movement.jump_height", "Jump Height", "A big jump can hurt on the way down.", 1.0f, 10.0f, 0.5f);
        jump->tick = [jump] { jumpHeight = jump->Value(); };
        jump->restore = [] {
            jumpHeight = 1.0f;
            game::player::SetJumpHeight(1.0f);
        };
        Add(tab, "Movement", {run, jump}).Look("footsteps", "blue");

        auto* karma = Make<xt::Readout>("player.karma.now", "Karma", "The game hides it. It decides the end.", [] {
            const auto points = game::player::Karma();
            return points ? std::format("{}", *points) : std::string();
        });
        locks::Gameplay(karma, {"karma"});
        Add(tab, "Karma",
            {
                karma,
                KarmaButton("player.karma.good", "Add Karma", "One point toward the good ending.", 1),
                KarmaButton("player.karma.bad", "Remove Karma", "One point toward the bad ending.", -1),
            }).Look("star", "purple");

        // Both checks, since each covers hits the other doesn't.
        Mirror("God Mode", game::cheats::Flag::PlayerGod, god);
        Mirror("God Mode (immortal)", game::cheats::Flag::PlayerImmortal, god);
        Mirror("Filter Lasts Forever", game::cheats::Flag::EndlessFilter, endlessFilter);
        Mirror("Enemies Hold Fire", game::cheats::Flag::NoTarget, holdFire);

        game::frame::Every("Unlimited Stamina", [] {
            if (endlessStamina)
                game::player::Rest();
        });

        HoldScale("Run Speed", runSpeed, &game::player::SetRunSpeed);
        HoldScale("Jump Height", jumpHeight, &game::player::SetJumpHeight);

        game::frame::Every("Unbreakable Gas Mask", [] {
            if (!unbreakableMask)
                return;
            if (float* condition = game::player::MaskCondition())
                *condition = 1.0f;
        });

        game::frame::Every("Battery Always Full", [] {
            static bool reported = false;
            if (!fullBattery)
            {
                reported = false;
                return;
            }
            auto* charger = game::player::Charger();
            if (!charger)
                return;
            if (!reported)
            {
                xt::log::Info("player: battery {:.3f}, easing to {:.3f}", charger->charge, charger->target);
                reported = true;
            }
            *charger = {1.0f, 1.0f};
        });
    }
}
