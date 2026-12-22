#include "pages/rows.h"

#include <charconv>
#include <cmath>
#include <format>
#include <memory>
#include <utility>

#include "xt/features/game.h"

namespace tmem::pages
{
    Result Added(int count)
    {
        if (count < 0)
            return Failed("Can't right now.");
        return Done(count == 0 ? std::string("You have them all.") : std::format("Added {}.", count));
    }

    std::string GameAtOne(float value)
    {
        return std::fabs(value - 1.0f) < 0.01f ? std::string("Game") : std::format("{:g}x", value);
    }

    std::optional<float> Number(std::string_view text)
    {
        while (!text.empty() && text.front() == ' ')
            text.remove_prefix(1);
        while (!text.empty() && text.back() == ' ')
            text.remove_suffix(1);
        float value = 0;
        const char* end = text.data() + text.size();
        const auto read = std::from_chars(text.data(), end, value);
        if (read.ec != std::errc() || read.ptr != end)
            return std::nullopt;
        return value;
    }

    namespace
    {
        // What GameAtOne shows, typed back: Game, 1.5x or 1.5.
        std::optional<float> TypedScale(std::string_view text)
        {
            while (!text.empty() && text.front() == ' ')
                text.remove_prefix(1);
            while (!text.empty() && text.back() == ' ')
                text.remove_suffix(1);
            if (text.size() == 4 && (text[0] | 0x20) == 'g' && (text[1] | 0x20) == 'a' && (text[2] | 0x20) == 'm' && (text[3] | 0x20) == 'e')
                return 1.0f;
            if (!text.empty() && (text.back() | 0x20) == 'x')
                text.remove_suffix(1);
            return Number(text);
        }
    }

    xt::Toggle* Switch(const char* id, const char* label, const char* help, locks::Needs needs)
    {
        auto* row = xt::catalog::Make<xt::Toggle>(id, label, help);
        locks::Gameplay(row, needs);
        return row;
    }

    xt::Slider* Scale(const char* id, const char* label, const char* help, float min, float max, float step, locks::Needs needs)
    {
        auto* row = xt::catalog::Make<xt::Slider>(id, label, help, min, max, step, 1.0f, "x");
        row->text = GameAtOne;
        row->parse = TypedScale;
        locks::Gameplay(row, needs);
        return row;
    }

    xt::Button* Act(const char* id, const char* label, const char* help, std::function<Result()> job, locks::Needs needs)
    {
        // The run flashes on its own row, which only exists once the run is made.
        auto self = std::make_shared<xt::Button*>(nullptr);
        auto* row = xt::catalog::Make<xt::Button>(id, label, help, [self, job = std::move(job)] {
            xt::Button* button = *self;
            button->Work();
            xt::game::Post([button, job] {
                const Result result = job();
                if (!result.pending)
                    button->Flash(result.text, result.failed);
            });
        });
        *self = row;
        locks::Gameplay(row, needs);
        return row;
    }
}
