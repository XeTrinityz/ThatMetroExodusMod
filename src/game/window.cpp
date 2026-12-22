#include "game/window.h"

#include <windows.h>

#include "xt/core/hooks.h"
#include "xt/core/log.h"
#include "xt/core/tomlfile.h"

namespace tmem::game::window
{
    namespace
    {
        // The engine's window setup. Its last argument picks windowed (1) or fullscreen (0). It runs once, at start.
        constexpr const char* CreatePattern = "48 8B C4 48 89 58 ? 48 89 78 ? 4C 89 70 ? 55 48 8D 68 ? 48 81 EC C0 00 00 00";

        using CreateFn = void*(__fastcall*)(void* window, void* unused1, void* unused2, char windowed);
        CreateFn original = nullptr;

        void* __fastcall CreateDetour(void* window, void* unused1, void* unused2, char windowed)
        {
            xt::hooks::Guard guard;
            xt::log::Info("window: made windowed (the game asked for {})", windowed ? "windowed" : "fullscreen");
            return original(window, unused1, unused2, 1);
        }

        bool GameWindowExists()
        {
            HWND found = nullptr;
            while ((found = FindWindowExA(nullptr, found, "_uengine_", nullptr)) != nullptr)
            {
                DWORD process = 0;
                GetWindowThreadProcessId(found, &process);
                if (process == GetCurrentProcessId())
                    return true;
            }
            return false;
        }

        // The menu's settings aren't read this early, so the row's value comes straight from the file. Its id is
        // settings.game.windowed, which the file keeps as [settings.game] windowed.
        bool Wanted()
        {
            const auto file = xt::tomlfile::Load("settings", "the game stays fullscreen");
            return file && (*file)["settings"]["game"]["windowed"].value_or(false);
        }
    }

    void Early()
    {
        if (!Wanted())
            return;
        if (GameWindowExists())
        {
            xt::log::Info("window: already made, windowed takes effect on the next start");
            return;
        }
        xt::hooks::CreateAt("window setup", CreatePattern, &CreateDetour, &original, "the game stays fullscreen");
    }
}
