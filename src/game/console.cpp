#include "game/console.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>

#include "game/engine.h"
#include "xt/core/scan.h"

namespace tmem::game::console
{
    namespace
    {
        // Where the console looks up the command it was given: it loads the console, asks its table for the find
        // function, then takes the list of commands at +0x2338. The pattern holds that offset.
        constexpr const char* ConsolePattern =
            "48 8B 0D ?? ?? ?? ?? 48 8B 01 4C 8B 40 30 48 8D 05 ?? ?? ?? ?? 4C 3B C0 0F 85 ?? ?? ?? ?? 48 8D 99 38 23 00 00";
        constexpr std::ptrdiff_t CommandList = 0x2338;
        constexpr std::ptrdiff_t CommandCount = CommandList + 0xA;

        struct Listed
        {
            const char* name;
            std::uintptr_t command;
        };

        // A command's virtual run(arguments). Settings keep a pointer to their value.
        constexpr std::ptrdiff_t RunCall = 0x8;
        constexpr std::ptrdiff_t SettingValue = 0x18;
        // The console's virtual queue(format, ...).
        constexpr std::ptrdiff_t QueueCall = 0x50;

        const std::uintptr_t* Console()
        {
            static const auto* const console = [] {
                const auto at = Need("console", ConsolePattern, "the Visuals page and Weather won't work");
                return at ? reinterpret_cast<const std::uintptr_t*>(xt::scan::Rip(at, 3, 7)) : nullptr;
            }();
            return console;
        }

        std::uintptr_t Find(const char* name)
        {
            // Commands are never freed, so one that was found stays good.
            static std::unordered_map<std::string, std::uintptr_t> known;
            if (const auto found = known.find(name); found != known.end())
                return found->second;
            const auto* global = Console();
            const auto console = global ? *global : 0;
            if (!console)
                return 0;
            const auto* list = Field<const Listed*>(console, CommandList);
            const auto count = Field<std::uint16_t>(console, CommandCount);
            for (std::uint16_t i = 0; list && i < count; ++i)
                if (std::strcmp(list[i].name, name) == 0)
                    return known[name] = list[i].command;
            return 0;
        }

        template <class T>
        T* Value(const char* name)
        {
            const auto setting = Find(name);
            return setting ? Field<T*>(setting, SettingValue) : nullptr;
        }
    }

    void Install()
    {
        Console();
    }

    bool Has(const char* name)
    {
        return Find(name) != 0;
    }

    bool Run(const char* name, const char* arguments)
    {
        const auto command = Find(name);
        if (!command)
            return false;
        Call<void>(command, RunCall, arguments);
        return true;
    }

    bool Queue(const char* name, const char* arguments)
    {
        if (!Find(name))
            return false;
        Call<void>(*Console(), QueueCall, "%s %s", name, arguments);
        return true;
    }

    float* Number(const char* name)
    {
        return Value<float>(name);
    }

    int* Whole(const char* name)
    {
        return Value<int>(name);
    }

    bool* Flag(const char* name)
    {
        return Value<bool>(name);
    }

    void Override(const char* name, std::optional<float> value)
    {
        // The game's code reads the number where it is. Only the options and User.cfg go through the setting, so it's
        // pointed at a copy of the game's own value meanwhile.
        struct Copy
        {
            float* real = nullptr;
            float own = 0;
        };
        static std::unordered_map<std::string, Copy> copies;
        const auto setting = Find(name);
        if (!setting)
            return;
        auto& copy = copies[name];
        auto& pointer = Field<float*>(setting, SettingValue);
        if (value)
        {
            if (!copy.real)
            {
                copy.own = *pointer;
                copy.real = std::exchange(pointer, &copy.own);
            }
            *copy.real = *value;
        }
        else if (copy.real)
        {
            *copy.real = copy.own;
            pointer = std::exchange(copy.real, nullptr);
        }
    }
}
