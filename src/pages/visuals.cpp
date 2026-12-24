#include "pages/pages.h"

#include <atomic>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "game/console.h"
#include "game/held.h"
#include "game/player.h"
#include "pages/rows.h"

namespace tmem::pages
{
    namespace
    {
        using namespace xt::catalog;

        std::atomic<bool> hudHidden = false;

        // The lowest stop leaves the field of view to the game's own option.
        constexpr float GameFov = 55.0f;

        // A row that multiplies one of the console's numbers.
        xt::Slider* ScaleSetting(const char* id, const char* label, const char* help, float min, float max, float step,
            const char* setting)
        {
            auto* row = Scale(id, label, help, min, max, step, {"console"});
            locks::Console(row, {setting});
            auto held = std::make_shared<game::Held<float>>();
            row->tick = [row, held, setting] { held->Scale(game::console::Number(setting), row->Value()); };
            row->restore = [held, setting] { held->Release(game::console::Number(setting)); };
            return row;
        }

        // A switch that keeps one of the console's whole numbers at a value.
        xt::Toggle* HoldSetting(const char* id, const char* label, const char* help, const char* setting, int value)
        {
            auto* row = Switch(id, label, help, {"console"});
            locks::Console(row, {setting});
            auto held = std::make_shared<game::Held<int>>();
            row->tick = [held, setting, value] { held->Set(game::console::Whole(setting), value); };
            row->restore = [held, setting] { held->Release(game::console::Whole(setting)); };
            return row;
        }
    }

    bool HudHidden()
    {
        return hudHidden;
    }

    void AddVisuals()
    {
        auto& page = AddPage("Visuals", "camera");
        auto& tab = AddTab(page, "General");

        auto* fov = Make<xt::Slider>("visuals.view.fov", "Field of View", "Goes past the game's own limit of 75", GameFov,
            100.0f, 1.0f, GameFov, "\xC2\xB0");
        fov->text = [](float value) { return value <= GameFov ? std::string("Game") : std::format("{:.0f}\xC2\xB0", value); };
        locks::Gameplay(fov, {"console"});
        locks::Console(fov, {"r_base_fov_option"});
        fov->tick = [fov] { game::console::Override("r_base_fov_option", fov->Value()); };
        fov->restore = [] { game::console::Override("r_base_fov_option", std::nullopt); };

        auto* hud = HoldSetting("visuals.view.hide_hud", "Hide HUD", "For clean screenshots", "show_game_ui", 0);
        hud->tick = [hold = std::move(hud->tick)] {
            hold();
            hudHidden = true;
        };
        hud->restore = [release = std::move(hud->restore)] {
            release();
            hudHidden = false;
        };

        // Photo mode turns the hands back on when it closes, and a load brings new ones that show, so this looks each tick.
        auto* hands = Switch("visuals.view.hide_hands", "Hide Hands and Gun", "They still work, you don't see them", {"console"});
        locks::Console(hands, {"visible_hud_player"});
        static std::uintptr_t handsOf = 0;
        hands->tick = [] {
            const auto player = game::player::Entity();
            const bool* shown = game::console::Flag("visible_hud_player");
            if (!player || !shown || (!*shown && handsOf == player))
                return;
            game::console::Run("visible_hud_player", "0");
            handsOf = player;
        };
        hands->restore = [] {
            if (handsOf)
                game::console::Run("visible_hud_player", "1");
            handsOf = 0;
        };
        auto* photo = ScaleSetting("visuals.view.photo_range", "Photo Mode Range", "How far its camera can fly from you",
            1.0f, 20.0f, 1.0f, "photo_mode_range");
        Add(tab, "View", {fov, hud, hands, photo}).Look("camera", "cyan");

        auto* lamps = ScaleSetting("visuals.light.lamps", "Lamp Brightness", "Lamps, fires and torch. Not the sun", 0.0f,
            5.0f, 0.25f, "r_game_light_scale");
        auto* flares = ScaleSetting("visuals.light.flares", "Lens Flares", "0x turns them off", 0.0f, 4.0f, 0.25f, "r_flares");
        Add(tab, "Light", {lamps, flares}).Look("sun", "amber");

        auto* marks = ScaleSetting("visuals.world.marks", "Marks Last Longer", "Bullet holes and blood stay longer", 1.0f,
            10.0f, 1.0f, "r_wmark_lifetime");
        auto* white = HoldSetting("visuals.world.white", "White World", "Only the light keeps its colour",
            "r_white_albedo", 1);
        Add(tab, "World", {marks, white}).Look("sparkles", "purple");
    }
}
