#pragma once

#include <functional>

// Work the mod does on the game thread every frame, like flying or following what's marked.
namespace tmem::game::frame
{
    // Before the first frame. A job that faults is logged and stays off until the game restarts, and the rest keep
    // running.
    void Every(const char* name, std::function<void()> run);

    // Game thread, once a frame, from the kit's frame hook.
    void Run();
}
