#pragma once

#include <span>

// The story's chapters, each one its own level. Game thread only.
namespace tmem::game::chapters
{
    struct Chapter
    {
        const char* name;
        // The level's name, as LevelName gives it.
        const char* level;
    };

    // In story order. The two DLC stories aren't in it.
    std::span<const Chapter> All();

    // Loads a chapter's level from its start, once the frame is over. False when the console can't do it.
    bool Start(const Chapter& chapter);
}
