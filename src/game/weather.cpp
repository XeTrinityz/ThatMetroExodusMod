#include "game/weather.h"

#include <algorithm>
#include <cstdint>
#include <format>

#include "game/console.h"
#include "game/engine.h"
#include "xt/core/log.h"

namespace tmem::game::weather
{
    namespace
    {
        // The weather manager, on the cgame. Its presets are in a hash table of 199 arrays, 16 bytes each with the count
        // at +0xA. The name of the weather last asked for is at +17232.
        constexpr std::ptrdiff_t GameWeather = 0x28;
        constexpr std::ptrdiff_t PresetTable = 0x10;
        constexpr std::ptrdiff_t PresetArraySize = 0x10;
        constexpr std::ptrdiff_t PresetArrayCount = 0xA;
        constexpr int PresetArrays = 199;
        constexpr std::ptrdiff_t CurrentName = 17232;
        constexpr std::ptrdiff_t PresetName = 6840;
        // Set on a preset that only goes on top of another one.
        constexpr std::ptrdiff_t PresetModifier = 6865;
        constexpr int BlendSeconds = 5;
    }

    std::vector<Preset> Presets()
    {
        std::vector<Preset> presets;
        const auto game = Game();
        const auto manager = game && Level() ? Field<std::uintptr_t>(game, GameWeather) : 0;
        if (!manager)
            return presets;
        const auto current = Field<std::uint32_t>(manager, CurrentName);
        for (int i = 0; i < PresetArrays; ++i)
        {
            const auto array = manager + PresetTable + i * PresetArraySize;
            const auto* list = Field<const std::uintptr_t*>(array, 0);
            const auto count = Field<std::uint16_t>(array, PresetArrayCount);
            for (std::uint16_t each = 0; list && each < count; ++each)
            {
                const auto preset = list[each];
                if (!preset || Field<std::uint8_t>(preset, PresetModifier))
                    continue;
                const auto handle = Field<std::uint32_t>(preset, PresetName);
                if (auto name = Name(handle); !name.empty())
                    presets.push_back({std::move(name), handle == current});
            }
        }
        std::ranges::sort(presets, {}, &Preset::name);
        return presets;
    }

    bool Set(const std::string& name)
    {
        // The seconds have to be there. Without them the command drops the name too.
        if (!console::Run("weather", std::format("{},{}", name, BlendSeconds).c_str()))
            return false;
        xt::log::Info("weather: set to '{}'", name);
        return true;
    }
}
