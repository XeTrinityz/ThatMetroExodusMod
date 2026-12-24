#include "game/chapters.h"

#include "game/console.h"
#include "xt/core/log.h"

namespace tmem::game::chapters
{
    namespace
    {
        constexpr Chapter Story[] = {
            {"Moscow", "m3\\01_dead_moscow"},
            {"Winter", "m3\\05_winter"},
            {"The Volga", "m3\\06_bridge"},
            {"Spring", "m3\\06_spring"},
            {"Yamantau", "m3\\07_yamantau"},
            {"The Caspian", "m3\\08_desert"},
            {"Summer", "m3\\08_summer"},
            {"The Taiga", "m3\\12_valley"},
            {"Autumn", "m3\\12_autumn"},
            {"The Dead City", "m3\\13_deadcity"},
            {"Finale", "m3\\14_outro"},
        };
    }

    std::span<const Chapter> All()
    {
        return Story;
    }

    bool Start(const Chapter& chapter)
    {
        // The game's own new_game picks a save slot and overwrites it. This is how one chapter leads to the next.
        if (!console::Queue("change_map", chapter.level))
            return false;
        xt::log::Info("chapters: starting '{}'", chapter.level);
        return true;
    }
}
