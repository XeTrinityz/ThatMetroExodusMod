#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "pages/bind.h"
#include "pages/locks.h"
#include "xt/features/catalog.h"
#include "xt/features/feature.h"

// How the pages make their rows. Every row that touches the game gets its lock from here.
namespace tmem::pages
{
    // What a job on the game thread says once it ran. An empty text is a plain Done.
    struct Result
    {
        std::string text;
        bool failed = false;
        // The job goes on over the next frames and flashes its row itself when it ends.
        bool pending = false;
    };

    inline Result Done(std::string text = {})
    {
        return {std::move(text), false, false};
    }

    inline Result Failed(std::string why)
    {
        return {std::move(why), true, false};
    }

    inline Result Pending()
    {
        return {{}, false, true};
    }

    // What a job that counts says: how many it added, that there was nothing left to add, or that it couldn't.
    Result Added(int count);

    // A multiplier where 1x is the game's own, as Game, 1.5x and so on.
    std::string GameAtOne(float value);

    // A typed number with nothing else around it but spaces.
    std::optional<float> Number(std::string_view text);

    xt::Toggle* Switch(const char* id, const char* label, const char* help, locks::Needs needs = {});

    // A multiplier of something the game does, which shows Game at 1.
    xt::Slider* Scale(const char* id, const char* label, const char* help, float min, float max, float step,
        locks::Needs needs = {});

    // A button whose job runs on the game thread. Its result shows as a toast.
    xt::Button* Act(const char* id, const char* label, const char* help, std::function<Result()> job, locks::Needs needs = {});
}
