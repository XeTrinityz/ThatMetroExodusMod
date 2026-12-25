#pragma once

#include <atomic>

#include "game/cheats.h"
#include "xt/features/feature.h"

// Ties rows to what the game thread reads. A row that's off, back at its default or locked counts as off.
namespace tmem::pages
{
    // Keeps the flag in step with the toggle, for the frame's work to read.
    void Follow(xt::Toggle* row, std::atomic<bool>& flag);

    // Ties the row to a game setter that holds a change while it's called and puts the game back when it's called
    // with false.
    void Bind(xt::Toggle* row, void (*apply)(bool));
    void Bind(xt::Slider* row, void (*apply)(float));

    // Ties one of the game's cheat flags to `wanted`. Every frame the owned cheat bits are set to exactly what the rows
    // want, so one restored from a save made with it on goes back off.
    void Mirror(const char* name, game::cheats::Flag flag, std::atomic<bool>& wanted);
}
