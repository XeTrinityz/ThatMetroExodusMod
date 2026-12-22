#include "game/map.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string_view>
#include <windows.h>

#include "xt/core/hooks.h"
#include "xt/core/log.h"
#include "xt/core/scan.h"
#include "game/engine.h"
#include "game/entities.h"
#include "game/player.h"

namespace tmem::game::map
{
    namespace
    {
        // map_pad::level_map_mark(pad, &mark name, level part, do show), what the level scripts call. Finds the mark by
        // name in that part's list. Showing makes it visible and stores state 0. Hiding plays it out and stores 1. Queues
        // the call while the pad is put away.
        constexpr const char* MapMarkPattern = "48 89 5C 24 18 48 89 6C 24 20 56 57 41 56 48 83 EC 30 48 8B 81 20 06 00 00 41 8B E9 45 0F B6 F0 48 8B F2 48 8B F9 4C 8B 90 08 02 00 00";
        using MapMarkFn = std::int64_t(__fastcall*)(std::uintptr_t pad, const std::uint32_t* name, std::uint8_t part, std::uint32_t show);
        // On the level: how many parts its map has.
        constexpr std::ptrdiff_t LevelMapParts = 226;
        // On the pad, per part, two sheets: the map with its marks, and the legend. A ref to each sheet's marks sits at
        // +3192 + 8 * (2 * part + sheet). The marks list has its array at +448 and count at +458, and a mark keeps its
        // name handle at +80. The map sheet's first mark is the drawn map itself.
        constexpr std::ptrdiff_t PadMarks = 3192;
        constexpr std::ptrdiff_t MarksArray = 448;
        constexpr std::ptrdiff_t MarksCount = 458;
        constexpr std::ptrdiff_t MarkName = 80;
        // Per part and sheet, a dword per mark: 0 shown, 1 hidden.
        constexpr std::ptrdiff_t PadStates = 3352;
        constexpr std::ptrdiff_t PadStatesStride = 16;
        constexpr const char* MapSheetName = "map_base";
        constexpr std::string_view MarkPrefix = "mark_";
        // Quest markers, the main objective's X among them. Reveal never touches these, as they follow the story.
        constexpr std::string_view TaskPrefix = "mark_task";
        // A mark's map position, 0 to 1 across the map, through vcall +40 into a buffer it may or may not use.
        constexpr std::ptrdiff_t MarkMapPositionCall = 40;
        // On the pad: which part of the level the map shows.
        constexpr std::ptrdiff_t PadPart = 2987;

        // On the level: each map part's bounds, 56 bytes apart: min x y z, then max x y z.
        constexpr std::ptrdiff_t LevelMapPresets = 216;
        constexpr std::ptrdiff_t PresetSize = 56;
        // world_to_map(&position, part): the world position the map's arrow is drawn at, 0 to 1 each way. It scales by the
        // part's bounds and turns by its rotation, then clamps.
        constexpr const char* WorldToMapPattern = "4C 8B DC 49 89 5B 20 45 89 43 18 55 49 8D 6B A1 48 81 EC F0 00 00 00 0F B6 C2 48 8B D9 44 6B C0 38";
        using WorldToMapFn = std::uint64_t(__fastcall*)(float* position, std::uint8_t part);

        // map_pad::map_sheet(pad): the sheet's texture object. Its +2336 is the map's width over its height, which mark
        // positions are scaled by: x = u * aspect * 1024, y = (1 - v) * 768, in map pixels.
        constexpr const char* MapSheetPattern = "40 53 48 83 EC 20 48 81 C1 20 06 00 00 48 8B 01 48 8B 50 10 48 8D 05 ?? ?? ?? ?? 48 3B D0 0F 85";
        using MapSheetFn = std::uintptr_t(__fastcall*)(std::uintptr_t pad);
        constexpr std::ptrdiff_t SheetAspect = 2336;
        constexpr float MapPixelsWide = 1024.0f;
        constexpr float MapPixelsHigh = 768.0f;

        struct MapPoint
        {
            float u = 0;
            float v = 0;
        };

        MapPoint ToMap(WorldToMapFn toMap, float x, float y, float z, std::uint8_t part)
        {
            alignas(16) float position[4] = {x, y, z, 1.0f};
            const std::uint64_t packed = toMap(position, part);
            MapPoint point;
            std::memcpy(&point.u, &packed, 4);
            std::memcpy(&point.v, reinterpret_cast<const char*>(&packed) + 4, 4);
            return point;
        }

        // "mark_camp_3" reads "Camp 3".
        std::string Label(std::string_view name)
        {
            if (name.starts_with(MarkPrefix))
                name.remove_prefix(MarkPrefix.size());
            std::string label;
            bool wordStart = true;
            for (const char c : name)
            {
                if (c == '_')
                {
                    label += ' ';
                    wordStart = true;
                    continue;
                }
                label += wordStart && c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
                wordStart = false;
            }
            return label.starts_with("Int ") ? "Interest " + label.substr(4) : label;
        }

        Place::Task TaskOf(std::string_view name)
        {
            if (!name.starts_with(TaskPrefix))
                return Place::Task::None;
            const auto suffix = name.substr(TaskPrefix.size());
            const bool numbered = suffix.size() > 1 && suffix[0] == '_' &&
                std::all_of(suffix.begin() + 1, suffix.end(), [](char c) { return c >= '0' && c <= '9'; });
            return numbered ? Place::Task::Main : Place::Task::Side;
        }

        int Parts(std::uintptr_t level)
        {
            std::uintptr_t raw = 0;
            return Read(level + LevelMapParts, raw) ? static_cast<std::uint8_t>(raw) : 0;
        }

        // One sheet's marks: the array, how many, and the states, which can be null.
        struct Marks
        {
            std::uintptr_t array = 0;
            int count = 0;
            std::uintptr_t states = 0;
        };

        // The pad is rebuilt between levels, so everything on it is read as memory that may be gone. Nothing when the
        // sheet has no marks.
        std::optional<Marks> MarksOf(std::uintptr_t pad, int part, int sheet)
        {
            std::uintptr_t ref = 0, list = 0, array = 0, count = 0, states = 0;
            if (!Read(pad + PadMarks + 8 * (2 * part + sheet), ref) || !ref || !Read(ref, list) || !list ||
                !Read(list + MarksArray, array) || !array || !Read(list + MarksCount, count))
                return std::nullopt;
            Read(pad + PadStates + PadStatesStride * (2 * part + sheet), states);
            return Marks{array, static_cast<std::uint16_t>(count), states};
        }

        // The mark in a slot with its name handle, or false.
        bool MarkAt(const Marks& marks, int index, std::uintptr_t& mark, std::uint32_t& name)
        {
            std::uintptr_t raw = 0;
            if (!Read(marks.array + 8 * index, mark) || !mark || !Read(mark + MarkName, raw))
                return false;
            name = static_cast<std::uint32_t>(raw);
            return true;
        }

        // Whether the mark in a slot is on the map. False too when its state can't be read.
        bool Shown(const Marks& marks, int index)
        {
            std::uintptr_t state = 0;
            return marks.states && Read(marks.states + 4 * index, state) && static_cast<std::uint32_t>(state) == 0;
        }

        // The mark by that name in one sheet of a part, or 0.
        std::uintptr_t FindMark(std::uintptr_t pad, int part, int sheet, std::uint32_t name)
        {
            const auto marks = MarksOf(pad, part, sheet);
            for (int i = 0; marks && i < marks->count; ++i)
            {
                std::uintptr_t mark = 0;
                std::uint32_t found = 0;
                if (MarkAt(*marks, i, mark, found) && found == name)
                    return mark;
            }
            return 0;
        }

        // The level scripts' map actions, recorded as the level loads them, so Reveal can do what they do without running
        // the scripts. Running an action would also run whatever follows it in the script.
        //
        // level map mark (and its "ex" form): mark name +100, do show +104, level part +105, a link to the object it
        // marks +56 and an offset in map pixels +88. The ex form moves the mark onto that object.
        constexpr const char* MarkActionLoadPattern = "48 89 5C 24 18 48 89 74 24 20 57 48 83 EC 30 48 8B F2 41 0F B7 D8 48 8B F9 4C 8D 05";
        constexpr std::ptrdiff_t MarkActionName = 100;
        constexpr std::ptrdiff_t MarkActionShow = 104;
        constexpr std::ptrdiff_t MarkActionPart = 105;
        constexpr std::ptrdiff_t MarkActionLink = 56;
        constexpr std::ptrdiff_t MarkActionOffset = 88;
        // map text: key +96, icon (a legend mark's name) +116, type +108, order +109, group name +112, level part +124.
        constexpr const char* TextActionLoadPattern = "48 89 5C 24 18 55 56 57 41 54 41 57 48 8B EC 48 83 EC 40 48 8B F2 41 0F B7 D8 48 8B";
        constexpr std::ptrdiff_t TextActionKey = 96;
        constexpr std::ptrdiff_t TextActionType = 108;
        constexpr std::ptrdiff_t TextActionOrder = 109;
        constexpr std::ptrdiff_t TextActionGroup = 112;
        constexpr std::ptrdiff_t TextActionIcon = 116;
        constexpr std::ptrdiff_t TextActionPart = 124;

        // map_pad::place_mark(pad, &name, part, &object ref, &offset): moves a mark to where an object is on the map.
        constexpr const char* PlaceMarkPattern = "48 89 5C 24 10 48 89 6C 24 18 56 41 56 41 57 48 83 EC 50 4D 8B F9 41 0F B6 F0 4C 8B";
        using PlaceMarkFn = std::int64_t(__fastcall*)(std::uintptr_t pad, const std::uint32_t* name, std::uint8_t part, std::uintptr_t* ref,
            const float* offset);
        // map_pad::add_text(pad, &key, &icon, type, order, part, &group id).
        constexpr const char* AddTextPattern = "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 54 41 55 41 56 41 57 48 83 EC 50 0F B6 AC 24 A8 00 00 00 45 33 DB 4C";
        using AddTextFn = std::int64_t(__fastcall*)(std::uintptr_t pad, const std::uint32_t* key, const std::uint32_t* icon, std::uint8_t type,
            std::uint8_t order, std::uint8_t part, const std::uint32_t* group);
        // On the pad, per part: the map texts, 184 bytes each, with the key at +144.
        constexpr std::ptrdiff_t PadTexts = 3016;
        constexpr std::ptrdiff_t PadTextsCount = 3026;
        constexpr std::ptrdiff_t TextSize = 184;
        constexpr std::ptrdiff_t TextKey = 144;

        // resolve_link(&ref out, link, 0): a counted ref to what a script link names.
        constexpr const char* ResolveLinkPattern = "48 89 5C 24 18 55 56 57 41 56 41 57 48 8D AC 24 C0 FE FF FF 48 81 EC 40 02 00 00 45";
        using ResolveLinkFn = std::uintptr_t*(__fastcall*)(std::uintptr_t* ref, std::uintptr_t link, int flags);
        // Letting go of a ref, as the game does it all over: one off the count at +8, and the last owner marks the block
        // dead and calls the free, which puts it back on the engine's list. Over a hundred places match, and every one
        // calls the same free. The free itself can't be searched for: other pools have the same one, byte for byte.
        constexpr const char* ReleaseRefPattern = "F0 0F C1 41 08 83 F8 01 75 13 BA FD FF FF BF 33 C0 F0 0F B1 51 08 75 05 E8";
        constexpr std::ptrdiff_t ReleaseRefCall = 24;
        constexpr long DeadRef = static_cast<long>(0xBFFFFFFD);
        using FreeRefFn = void(__fastcall*)(std::uintptr_t ref);

        ResolveLinkFn ResolveLink()
        {
            static const auto resolve =
                reinterpret_cast<ResolveLinkFn>(Need("resolve link", ResolveLinkPattern, "places on objects show where their icon is instead"));
            return resolve;
        }

        FreeRefFn ReleaseRef()
        {
            static const auto release = reinterpret_cast<FreeRefFn>(
                NeedGlobal("ref release", ReleaseRefPattern, static_cast<int>(ReleaseRefCall), 1, 5, "reading the map leaks a little memory"));
            return release;
        }

        MapMarkFn MarkShow()
        {
            static const auto mark = reinterpret_cast<MapMarkFn>(Need("map mark", MapMarkPattern, "Reveal All Map Marks won't work"));
            return mark;
        }

        PlaceMarkFn MarkPlace()
        {
            static const auto place =
                reinterpret_cast<PlaceMarkFn>(Need("place mark", PlaceMarkPattern, "revealed marks stay where the map drew them"));
            return place;
        }

        AddTextFn TextAdd()
        {
            static const auto addText = reinterpret_cast<AddTextFn>(Need("map text", AddTextPattern, "Reveal All Map Marks adds no texts"));
            return addText;
        }

        WorldToMapFn WorldToMap()
        {
            static const auto toMap = reinterpret_cast<WorldToMapFn>(Need("world to map", WorldToMapPattern, "map places can't be found"));
            return toMap;
        }

        MapSheetFn MapSheet()
        {
            static const auto sheetOf =
                reinterpret_cast<MapSheetFn>(Need("map sheet", MapSheetPattern, "map places can be off on maps that aren't 4:3"));
            return sheetOf;
        }

        using ActionLoadFn = std::uint64_t(__fastcall*)(std::uintptr_t action, void* reader, std::uint32_t version);
        ActionLoadFn originalMarkLoad = nullptr;
        ActionLoadFn originalTextLoad = nullptr;

        struct Recorded
        {
            std::uintptr_t action = 0;
            // To tell a live action from freed memory: the vtable it had when recorded.
            std::uintptr_t table = 0;
        };
        std::mutex recordLock;
        std::vector<Recorded> markActions;
        std::vector<Recorded> textActions;
        std::uintptr_t recordedLevel = ~std::uintptr_t{0};

        void Record(std::vector<Recorded>& list, std::uintptr_t action)
        {
            std::scoped_lock guard(recordLock);
            // A new level loading, so the last one's actions are gone.
            if (const auto level = Level(); level != recordedLevel)
            {
                markActions.clear();
                textActions.clear();
                recordedLevel = level;
            }
            list.push_back({action, Field<std::uintptr_t>(action, 0)});
        }

        std::uint64_t __fastcall MarkLoadDetour(std::uintptr_t action, void* reader, std::uint32_t version)
        {
            xt::hooks::Guard guard;
            const auto result = originalMarkLoad(action, reader, version);
            Record(markActions, action);
            return result;
        }

        std::uint64_t __fastcall TextLoadDetour(std::uintptr_t action, void* reader, std::uint32_t version)
        {
            xt::hooks::Guard guard;
            const auto result = originalTextLoad(action, reader, version);
            Record(textActions, action);
            return result;
        }

        // The recorded actions that are still there.
        std::vector<std::uintptr_t> Live(const std::vector<Recorded>& list)
        {
            std::vector<std::uintptr_t> live;
            std::scoped_lock guard(recordLock);
            for (const auto& each : list)
            {
                std::uintptr_t table = 0;
                if (Read(each.action, table) && table == each.table)
                    live.push_back(each.action);
            }
            return live;
        }

        // A counted ref to what a mark action's link names, released when it goes.
        class LinkRef
        {
        public:
            explicit LinkRef(std::uintptr_t action)
            {
                if (const auto resolve = ResolveLink())
                    resolve(&ref_, action + MarkActionLink, 0);
            }
            ~LinkRef()
            {
                const auto release = ReleaseRef();
                if (!ref_)
                    return;
                auto* count = reinterpret_cast<volatile long*>(ref_ + 8);
                if (_InterlockedExchangeAdd(count, -1) == 1 && _InterlockedCompareExchange(count, DeadRef, 0) == 0 && release)
                    release(ref_);
            }
            LinkRef(const LinkRef&) = delete;
            LinkRef& operator=(const LinkRef&) = delete;

            std::uintptr_t* Get()
            {
                return &ref_;
            }
            // The linked object's world position, or null. The ref's block points at the object's ref slot.
            const float* Position() const
            {
                const auto slot = ref_ ? Field<std::uintptr_t>(ref_, 0) : 0;
                return slot ? &Field<float>(slot, entities::Position - entities::RefSlot) : nullptr;
            }

        private:
            std::uintptr_t ref_ = 0;
        };

        // The game's group ids are the CRC-32 of the group's name.
        std::uint32_t GroupId(std::uint32_t handle)
        {
            const std::string name = handle ? Name(handle) : std::string{};
            if (name.empty())
                return 0xFFFFFFFF;
            std::uint32_t crc = 0xFFFFFFFF;
            for (const unsigned char c : name)
            {
                crc ^= c;
                for (int bit = 0; bit < 8; ++bit)
                    crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
            }
            return ~crc;
        }

        bool HasText(std::uintptr_t pad, int part, std::uint32_t key)
        {
            const auto texts = Field<std::uintptr_t>(pad, PadTexts + 16 * part);
            const int count = Field<std::uint16_t>(pad, PadTextsCount + 16 * part);
            for (int i = 0; texts && i < count; ++i)
                if (Field<std::uint32_t>(texts + TextSize * i, TextKey) == key)
                    return true;
            return false;
        }

        // Where a mark placed on an object really is: the object's world position, by mark name.
        struct Linked
        {
            std::uint32_t name = 0;
            float position[3] = {};
        };

        std::vector<Linked> LinkedPositions()
        {
            std::vector<Linked> found;
            for (const auto action : Live(markActions))
            {
                LinkRef link(action);
                if (const float* at = link.Position())
                    found.push_back({Field<std::uint32_t>(action, MarkActionName), {at[0], at[1], at[2]}});
            }
            return found;
        }

        // A mark's model, from the mark through vcall +528. Its +372 is the flip between the "?" side and the found icon,
        // zero on marks with one side.
        constexpr std::ptrdiff_t MarkModelCall = 528;
        constexpr std::ptrdiff_t ModelFlip = 372;

        bool GuardedTwoSided(std::uintptr_t mark)
        {
            __try
            {
                const auto model = Call<std::uintptr_t>(mark, MarkModelCall);
                return model && *reinterpret_cast<const std::uint16_t*>(model + ModelFlip) != 0;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        bool TwoSided(std::uintptr_t pad, int part, std::uint32_t name)
        {
            const auto mark = FindMark(pad, part, 0, name);
            return mark && GuardedTwoSided(mark);
        }
    }

    void Install()
    {
        xt::hooks::CreateAt("map mark action load", MarkActionLoadPattern, &MarkLoadDetour, &originalMarkLoad, "Reveal All Map Marks is weaker");
        xt::hooks::CreateAt("map text action load", TextActionLoadPattern, &TextLoadDetour, &originalTextLoad, "Reveal All Map Marks is weaker");
        ResolveLink();
        ReleaseRef();
        MarkShow();
        MarkPlace();
        TextAdd();
        WorldToMap();
        MapSheet();
    }

    int RevealMarks()
    {
        const auto mark = MarkShow();
        const auto place = MarkPlace();
        const auto addText = TextAdd();
        const auto pad = player::MapPad();
        const auto level = Level();
        if (!mark || !pad || !level)
            return -1;
        const int parts = Parts(level);

        // The drawn map itself, the map sheet's first mark. Nothing in the game hides it, so if it's hidden it's a mistake
        // carried in a save, and the map shows empty.
        int restored = 0;
        for (int part = 0; part < parts; ++part)
        {
            const auto sheet = MarksOf(pad, part, 0);
            std::uintptr_t first = 0;
            std::uint32_t name = 0;
            if (!sheet || sheet->count == 0 || !sheet->states || Shown(*sheet, 0) || !MarkAt(*sheet, 0, first, name) ||
                Name(name) != MapSheetName)
                continue;
            mark(pad, &name, static_cast<std::uint8_t>(part), 1);
            ++restored;
        }
        if (restored)
            xt::log::Info("map: put the drawn map back on {} map parts", restored);

        // What the level scripts do as you find places, minus the story: every show first, so each place's mark is up as
        // a "?", then every flip to the discovered icon. Quest markers are left alone.
        const auto marks = Live(markActions);
        std::vector<std::uintptr_t> flips;
        int shown = 0, placed = 0, flipped = 0;
        for (const auto action : marks)
        {
            const std::uint32_t name = Field<std::uint32_t>(action, MarkActionName);
            const auto part = Field<std::uint8_t>(action, MarkActionPart);
            const std::string text = Name(name);
            if (text.empty() || text == MapSheetName || text.starts_with(TaskPrefix) || part >= parts)
                continue;
            if (!Field<std::uint8_t>(action, MarkActionShow))
            {
                flips.push_back(action);
                continue;
            }
            mark(pad, &name, part, 1);
            ++shown;
            LinkRef link(action);
            if (place && link.Position())
            {
                place(pad, &name, part, link.Get(), &Field<float>(action, MarkActionOffset));
                ++placed;
            }
        }
        for (const auto action : flips)
        {
            const std::uint32_t name = Field<std::uint32_t>(action, MarkActionName);
            const auto part = Field<std::uint8_t>(action, MarkActionPart);
            // Not showing a one-sided mark hides it, which the story does on its own schedule.
            if (!TwoSided(pad, part, name))
                continue;
            mark(pad, &name, part, 0);
            ++flipped;
        }

        // The map texts the scripts add, each with its own icon.
        const auto texts = Live(textActions);
        int added = 0;
        for (const auto action : texts)
        {
            const std::uint32_t key = Field<std::uint32_t>(action, TextActionKey);
            const auto part = Field<std::uint8_t>(action, TextActionPart);
            if (!addText || !key || part >= parts || HasText(pad, part, key))
                continue;
            const std::uint32_t icon = Field<std::uint32_t>(action, TextActionIcon);
            if (Name(icon).starts_with(TaskPrefix))
                continue;
            const std::uint32_t group = GroupId(Field<std::uint32_t>(action, TextActionGroup));
            addText(pad, &key, &icon, Field<std::uint8_t>(action, TextActionType), Field<std::uint8_t>(action, TextActionOrder), part, &group);
            ++added;
        }
        xt::log::Info("map: {} recorded mark actions: {} shown, {} placed on their objects, {} flipped to found; {} recorded map texts, {} "
                  "added",
            marks.size(), shown, placed, flipped, texts.size(), added);
        return shown + added + restored;
    }

    std::vector<Place> Places(bool quiet)
    {
        const auto toMap = WorldToMap();
        const auto sheetOf = MapSheet();
        std::vector<Place> places;
        const auto pad = player::MapPad();
        const float* bounds = Bounds();
        if (!toMap || !pad || !bounds)
            return places;
        // Bounds came back, so the level has this part. The game's own conversion doesn't check.
        const auto part = Field<std::uint8_t>(pad, PadPart);
        const auto sheet = sheetOf ? sheetOf(pad) : 0;
        const float aspect = sheet && Field<float>(sheet, SheetAspect) > 0.1f ? Field<float>(sheet, SheetAspect) : 0.75f;

        // The map is the world's x and z scaled and maybe turned, so three points pin it down and invert it.
        const float cx = (bounds[0] + bounds[3]) / 2, cz = (bounds[2] + bounds[5]) / 2;
        const float dx = (bounds[3] - bounds[0]) / 4, dz = (bounds[5] - bounds[2]) / 4;
        const float y = (bounds[1] + bounds[4]) / 2;
        const MapPoint centre = ToMap(toMap, cx, y, cz, part);
        const MapPoint alongX = ToMap(toMap, cx + dx, y, cz, part);
        const MapPoint alongZ = ToMap(toMap, cx, y, cz + dz, part);
        const float a = (alongX.u - centre.u) / dx, b = (alongZ.u - centre.u) / dz;
        const float c = (alongX.v - centre.v) / dx, d = (alongZ.v - centre.v) / dz;
        const float determinant = a * d - b * c;
        if (std::abs(determinant) < 1e-12f)
            return places;

        const auto marks = MarksOf(pad, part, 0);
        if (!marks || !marks->states)
            return places;
        const auto linked = LinkedPositions();
        for (int i = 0; i < marks->count; ++i)
        {
            std::uintptr_t mark = 0;
            std::uint32_t handle = 0;
            if (!MarkAt(*marks, i, mark, handle) || !Shown(*marks, i))
                continue;
            const std::string name = Name(handle);
            if (name.empty() || name == MapSheetName || !name.starts_with(MarkPrefix))
                continue;
            alignas(16) float buffer[4] = {};
            const auto* at = Call<const float*>(mark, MarkMapPositionCall, static_cast<float*>(buffer));
            if (!at)
                continue;
            const float du = at[0] / (aspect * MapPixelsWide) - centre.u;
            const float dv = (1.0f - at[1] / MapPixelsHigh) - centre.v;
            const float x = cx + (d * du - b * dv) / determinant;
            const float z = cz + (a * dv - c * du) / determinant;
            // A place off the map means the conversion is wrong, and a teleport there would leave the world.
            const float marginX = (bounds[3] - bounds[0]) / 10, marginZ = (bounds[5] - bounds[2]) / 10;
            if (x < bounds[0] - marginX || x > bounds[3] + marginX || z < bounds[2] - marginZ || z > bounds[5] + marginZ)
            {
                if (!quiet)
                    xt::log::Warn("map: place '{}' came out off the map at {:.1f} {:.1f}, left out", name, x, z);
                continue;
            }
            // A mark the scripts put on an object goes where the object is, not where its icon is drawn. Some marks, the
            // objective's among them, are put on a new object at each step, so the one nearest the icon is where it is now.
            Place place{Label(name), x, z};
            place.task = TaskOf(name);
            float nearest = -1;
            for (const auto& object : linked)
            {
                const float distance = std::hypot(object.position[0] - x, object.position[2] - z);
                if (object.name != handle || (nearest >= 0 && distance >= nearest))
                    continue;
                nearest = distance;
                place.x = object.position[0];
                place.y = object.position[1];
                place.z = object.position[2];
            }
            if (!quiet)
            {
                if (nearest >= 0)
                    xt::log::Info("map: place '{}' is on its object at {:.1f} {:.1f}, {:.1f} m from its icon", name, place.x, place.z, nearest);
                xt::log::Info("map: place '{}' map {:.3f} {:.3f} -> world {:.1f} {:.1f}", name, at[0], at[1], x, z);
            }
            places.push_back(std::move(place));
        }
        if (const auto self = quiet ? 0 : player::Entity())
        {
            const float* here = &Field<float>(self, entities::Position);
            const MapPoint me = ToMap(toMap, here[0], here[1], here[2], part);
            xt::log::Info("map: you are at {:.1f} {:.1f} {:.1f}, map {:.3f} {:.3f} ({:.0f} {:.0f} px), part {}, aspect {:.3f}", here[0], here[1],
                here[2], me.u, me.v, me.u * aspect * MapPixelsWide, (1.0f - me.v) * MapPixelsHigh, part, aspect);
        }
        return places;
    }

    std::optional<Place> Objective(const std::vector<Place>& places)
    {
        for (const auto wanted : {Place::Task::Main, Place::Task::Side})
            if (const auto found = std::ranges::find(places, wanted, &Place::task); found != places.end())
                return *found;
        return std::nullopt;
    }

    const float* Bounds()
    {
        const auto level = Level();
        const auto presets = level ? Field<std::uintptr_t>(level, LevelMapPresets) : 0;
        // Without the pad the first part still gives the level's height range.
        const auto pad = player::MapPad();
        const int part = pad ? Field<std::uint8_t>(pad, PadPart) : 0;
        // A level without a map has no parts, and a part past the last one is whatever memory comes next.
        if (!presets || part >= Parts(level))
            return nullptr;
        return &Field<float>(presets + PresetSize * part, 0);
    }
}
