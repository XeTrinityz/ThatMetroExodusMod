#include "game/collectibles.h"

#include <cstdint>

#include "xt/core/log.h"
#include "xt/core/scan.h"
#include "game/engine.h"
#include "game/player.h"

namespace tmem::game::collectibles
{
    namespace
    {
        // The setter behind the net_prop script actions: (player, unused, property, bit, value, name, add). A bit and a
        // non-zero value set that bit. The name is only read by the debug log.
        constexpr const char* SetPattern =
            "48 89 5C 24 08 44 89 4C 24 20 48 89 54 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 80 FB FF FF 48 81 EC 80 05 00 00";
        using SetFn = void(__fastcall*)(std::uintptr_t player, std::int64_t unused, std::uint32_t property, std::uint32_t bit,
            std::uint32_t value, const std::uint32_t* name, int add);

        // The profile lookup. It checks a multiplayer byte at +2, and in single player returns the first profile, read
        // through the pointer at +0x16.
        constexpr const char* ProfilePattern = "80 3D ?? ?? ?? ?? 00 4C 8B C2 74 ?? 48 8B 02 4C 8B 1D ?? ?? ?? ?? 4C 8B 05";
        // On a profile: the property values, one dword each, and how many there are.
        constexpr std::ptrdiff_t ProfileValues = 0x10;
        constexpr std::ptrdiff_t ProfileValueCount = 0x1C;

        // The cgame's content holds both lists, loaded from content\scripts\diary_m3 and postcards_m3. Each is an array
        // of chapters with a u16 count at +10.
        constexpr std::ptrdiff_t GameContent = 0x30;
        constexpr std::ptrdiff_t ContentNotes = 0x18;
        constexpr std::ptrdiff_t ContentPostcards = 0x40;
        constexpr std::ptrdiff_t ListCount = 10;
        constexpr std::ptrdiff_t ChapterSize = 80;
        constexpr std::ptrdiff_t ChapterEntries = 0x40;
        constexpr std::ptrdiff_t ChapterEntryCount = 0x4A;
        // Each entry names its property by index and its bit in it. Unset ones hold -1 and 0xFF.
        constexpr std::ptrdiff_t EntrySize = 20;
        constexpr std::ptrdiff_t EntryProperty = 0;
        constexpr std::ptrdiff_t EntryBit = 4;

        SetFn Set()
        {
            static const auto set =
                reinterpret_cast<SetFn>(Need("net property setter", SetPattern, "Collect All Notes and Postcards won't work"));
            return set;
        }

        // The single player profile, or 0 when it can't be read. Then every entry counts as new.
        std::uintptr_t Profile()
        {
            struct Globals
            {
                const std::uint8_t* multiplayer = nullptr;
                const std::uintptr_t* profiles = nullptr;
            };
            static const Globals globals = [] {
                const auto at = Need("profile lookup", ProfilePattern, "Collect All can't tell what you already have");
                if (!at)
                    return Globals{};
                return Globals{reinterpret_cast<const std::uint8_t*>(xt::scan::Rip(at, 2, 7)),
                    reinterpret_cast<const std::uintptr_t*>(xt::scan::Rip(at + 0x16, 3, 7))};
            }();
            if (!globals.profiles || *globals.multiplayer)
                return 0;
            return *globals.profiles;
        }

        bool Found(std::uintptr_t profile, std::uint32_t property, std::uint8_t bit)
        {
            if (!profile || property >= Field<std::uint32_t>(profile, ProfileValueCount))
                return false;
            const auto values = Field<const std::uint32_t*>(profile, ProfileValues);
            return values && ((values[property] >> bit) & 1) != 0;
        }
    }

    void Install()
    {
        Set();
        Profile();
    }

    int CollectAll(Kind kind)
    {
        const auto player = player::Object();
        const auto gameObject = Game();
        const SetFn set = Set();
        const auto content = gameObject ? Field<std::uintptr_t>(gameObject, GameContent) : 0;
        if (!player || !content || !set)
            return -1;

        const auto list = content + (kind == Kind::Notes ? ContentNotes : ContentPostcards);
        const auto chapters = Field<std::uintptr_t>(list, 0);
        const auto chapterCount = Field<std::uint16_t>(list, ListCount);
        const auto profile = Profile();
        const std::uint32_t noName = 0;
        int added = 0;
        int total = 0;
        for (std::uint16_t c = 0; chapters && c < chapterCount; ++c)
        {
            const auto chapter = chapters + static_cast<std::uintptr_t>(c) * ChapterSize;
            const auto entries = Field<std::uintptr_t>(chapter, ChapterEntries);
            const auto entryCount = Field<std::uint16_t>(chapter, ChapterEntryCount);
            for (std::uint16_t e = 0; entries && e < entryCount; ++e)
            {
                const auto entry = entries + static_cast<std::uintptr_t>(e) * EntrySize;
                const auto property = Field<std::uint32_t>(entry, EntryProperty);
                const auto bit = Field<std::uint8_t>(entry, EntryBit);
                if (property == 0xFFFFFFFF || bit >= 32)
                    continue;
                ++total;
                if (Found(profile, property, bit))
                    continue;
                set(player, 0, property, bit, 1, &noName, 0);
                ++added;
            }
        }
        xt::log::Info("collectibles: {} {} in {} chapters, {} newly found", total, kind == Kind::Notes ? "notes" : "postcards", chapterCount,
            added);
        return added;
    }
}
