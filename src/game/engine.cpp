#include "game/engine.h"

#include <atomic>
#include <string>
#include <string_view>
#include <windows.h>

#include "xt/core/hooks.h"
#include "xt/core/log.h"
#include "xt/core/scan.h"
#include "xt/features/ticker.h"

namespace tmem::game
{
    namespace
    {
        // cgame::on_frame, once a frame on the game thread. It hands the frame's work to the job queue, so running
        // ours before it means no worker is busy with the world yet. It starts by asking for the thread id, then checks
        // the level global.
        constexpr const char* FramePattern = "41 57 48 83 EC 40 4C 8B F9 FF 15 ?? ?? ?? ?? 49 8B CF E8 ?? ?? ?? ?? 48 83 3D ?? ?? ?? ?? 00 0F 84";
        // Any of the many reads of the level global, `mov rax, [g_level]` then `mov rcx, [rax+28h]` for the player. They
        // all name the same global.
        constexpr const char* LevelPattern = "48 8B 05 ?? ?? ?? ?? 48 8B 48 28 48 85 C9 0F 84";
        // The loader's `mov [map state], 8` once a level is ready to play, between the arguments of the call after it.
        // Both places that log "loader_wait_finish: mapstate_running" match, and they name the same global.
        constexpr const char* MapStatePattern = "45 33 C9 C7 05 ?? ?? ?? ?? 08 00 00 00 45 8D 41 10 E8";
        constexpr std::uint32_t MapRunning = 8;
        // On the level, a string pool handle.
        constexpr std::ptrdiff_t LevelNameHandle = 0xF8;
        // Why the game is paused: string pool handles in an array, their count 12 bytes on. The Esc menu, loading and
        // the window going to the background each push one. Three places load the count then the array like this.
        constexpr const char* PausePattern = "44 8B 05 ?? ?? ?? ?? 4C 8B 0D ?? ?? ?? ?? 8B 05";
        constexpr std::ptrdiff_t PauseCount = 0xC;
        // Pushed while the window is in the background, which a windowed player still looks at.
        constexpr std::string_view Unfocused = "app_inactive";
        // More reasons than this at once is a misread count.
        constexpr std::uint32_t MostPauses = 32;
        // A string pool lookup: a table of blocks, indexed by a handle's top byte.
        constexpr const char* PoolPattern = "85 C9 74 1C 8B D1 4C 8D 05 ?? ?? ?? ?? 48 C1 E9 18 81 E2 FF FF FF 00";

        using FrameFn = std::int64_t(__fastcall*)(void* game);
        FrameFn originalFrame = nullptr;
        const std::uintptr_t* levelGlobal = nullptr;
        const std::uint32_t* mapState = nullptr;
        const std::uintptr_t* pool = nullptr;
        std::uintptr_t pauseStack = 0;
        std::atomic<std::uintptr_t> gameObjectSeen = 0;
        std::atomic<bool> hooked = false;

        std::int64_t __fastcall FrameDetour(void* gameObject)
        {
            xt::hooks::Guard guard;
            gameObjectSeen = reinterpret_cast<std::uintptr_t>(gameObject);
            xt::ticker::Tick();
            return originalFrame(gameObject);
        }

        bool PausedNow()
        {
            const auto* reasons = Field<const std::uint32_t*>(pauseStack, 0);
            const auto count = Field<std::uint32_t>(pauseStack, PauseCount);
            if (count > MostPauses)
                return false;
            for (std::uint32_t i = 0; i < count; ++i)
                if (Name(reasons[i]) != Unfocused)
                    return true;
            return false;
        }

        // The array can be reallocated under the render thread by a push on the game thread.
        bool Paused()
        {
            if (!pauseStack)
                return false;
            __try
            {
                return PausedNow();
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }
    }

    std::uintptr_t Need(const char* what, std::string_view pattern, const char* loss)
    {
        return xt::scan::Need(what, pattern, loss).value_or(0);
    }

    std::uintptr_t NeedGlobal(const char* what, std::string_view pattern, int load, int offset, int length, const char* loss)
    {
        return xt::scan::NeedGlobal(what, pattern, load + offset, load + length, loss).value_or(0);
    }

    void Init()
    {
        levelGlobal = reinterpret_cast<const std::uintptr_t*>(NeedGlobal("level global", LevelPattern, 0, 3, 7, "player options stay off"));
        mapState = reinterpret_cast<const std::uint32_t*>(
            NeedGlobal("map state", MapStatePattern, 3, 2, 10, "markers can show over loading screens"));
        pool = reinterpret_cast<const std::uintptr_t*>(NeedGlobal("string pool", PoolPattern, 6, 3, 7, "names can't be read"));
        const char* pauseLoss = "markers show in the pause menu";
        if (const auto reasons = NeedGlobal("pause stack", PausePattern, 7, 3, 7, pauseLoss))
        {
            if (NeedGlobal("pause count", PausePattern, 0, 3, 7, pauseLoss) == reasons + PauseCount)
                pauseStack = reasons;
            else
                xt::log::Warn("scan: pause stack's count isn't where it should be, {}", pauseLoss);
        }
    }

    bool Hook()
    {
        hooked = xt::hooks::CreateAt("cgame::on_frame", FramePattern, &FrameDetour, &originalFrame, "game options won't work") != 0;
        return hooked;
    }

    bool Hooked()
    {
        return hooked;
    }

    std::uintptr_t Game()
    {
        return gameObjectSeen;
    }

    std::string Name(std::uint32_t handle)
    {
        // The characters sit 20 bytes past the handle's offset in its block.
        if (!pool || !handle)
            return {};
        const auto block = pool[handle >> 24];
        if (!block)
            return {};
        const auto* chars = reinterpret_cast<const char*>(block + (handle & 0xFFFFFF) + 20);
        std::string text;
        for (int i = 0; i < 80; ++i)
        {
            const char c = chars[i];
            if (c == 0)
                break;
            if (c < 0x20 || c > 0x7E)
                return {};
            text += c;
        }
        return text.size() >= 3 ? text : std::string{};
    }

    std::uintptr_t Level()
    {
        return levelGlobal ? *levelGlobal : 0;
    }

    std::string LevelName()
    {
        const auto level = Level();
        return level ? Name(Field<std::uint32_t>(level, LevelNameHandle)) : std::string{};
    }

    bool Running()
    {
        return (!mapState || *mapState == MapRunning) && !Paused();
    }

    bool Read(std::uintptr_t address, std::uintptr_t& out)
    {
        __try
        {
            out = *reinterpret_cast<const std::uintptr_t*>(address);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }
}
