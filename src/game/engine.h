#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// The game thread and the engine's globals. Game objects are only touched from the game thread, at the start of each
// frame.
namespace tmem::game
{
    // Finds the engine's globals. On the start thread, before anything else here.
    void Init();

    // Hooks cgame::on_frame, which runs the kit's ticks. Last of all at start, as the hook is live at once and the
    // ticks use what the other installs find. False without the hook, and then nothing that touches the game works.
    bool Hook();

    // Whether the frame hook went in. Any thread.
    bool Hooked();

    // A place in the game's code by pattern, which must match once. 0 with a line in the log when it doesn't. `what`
    // names it, also for the rows that lock without it, and `loss` says what stops working.
    std::uintptr_t Need(const char* what, std::string_view pattern, const char* loss);

    // A global, from code that reads it. Such code shows up many times, so any number of matches is fine as long as
    // they all name one address. The instruction sits `load` bytes into the match, its 4-byte displacement `offset`
    // bytes into the instruction, which is `length` bytes long. 0 with a line in the log on a miss.
    std::uintptr_t NeedGlobal(const char* what, std::string_view pattern, int load, int offset, int length, const char* loss);

    // The cgame, as seen by the frame hook. 0 before the first frame.
    std::uintptr_t Game();

    // The loaded level, or 0 in the main menu and while loading.
    std::uintptr_t Level();

    // The loaded level's name, like m3\dlc_1_deadcity, or empty without one.
    std::string LevelName();
    // Whether a level is up and being played, not loading, not waiting on its loading screen and not paused in a menu.
    // The level and the player can both be there while it's false. True when the game's map state wasn't found. Any
    // thread.
    bool Running();

    // The text of a handle into the game's shared string pool, if it reads like a name, or empty. Fault-guarded callers
    // only, as a stale handle can point anywhere.
    std::string Name(std::uint32_t handle);

    // Reads a pointer-sized value from memory that may not be there, like a field of a class smaller than the one
    // expected. False when it can't be read.
    bool Read(std::uintptr_t address, std::uintptr_t& out);

    template <class T>
    T& Field(std::uintptr_t object, std::ptrdiff_t offset)
    {
        return *reinterpret_cast<T*>(object + offset);
    }

    // Calls the virtual function at byte offset `slot` in the object's table.
    template <class R, class... Args>
    R Call(std::uintptr_t object, std::ptrdiff_t slot, Args... args)
    {
        using Fn = R(__fastcall*)(std::uintptr_t, Args...);
        const auto table = *reinterpret_cast<const std::uintptr_t*>(object);
        return (*reinterpret_cast<const Fn*>(table + slot))(object, args...);
    }
}
