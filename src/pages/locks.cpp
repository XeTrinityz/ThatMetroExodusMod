#include "pages/locks.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <string>
#include <vector>

#include "game/console.h"
#include "game/player.h"
#include "xt/core/log.h"
#include "xt/core/scan.h"
#include "xt/features/feature.h"

namespace tmem::pages::locks
{
    namespace
    {
        struct Lock
        {
            const xt::Feature* row = nullptr;
            std::vector<const char*> needs;
            std::vector<const char*> console;
            // Set once on the start thread, read by the menu.
            std::atomic<bool> absent = false;
            // Set on the game thread, read by the menu. Goes away if the console gets the name after all.
            std::atomic<bool> consoleAbsent = false;
            bool consoleFound = false;
        };

        // A deque, so the blocks can keep pointers into it. Filled before the first frame.
        std::deque<Lock> rows;
        std::atomic<bool> hookFailed = false;
        std::atomic<bool> loaded = false;

        std::string Reason(const Lock& lock)
        {
            if (lock.absent.load(std::memory_order_relaxed) || lock.consoleAbsent.load(std::memory_order_relaxed))
                return "Not in this game version. Check for an update";
            if (hookFailed.load(std::memory_order_relaxed))
                return "Couldn't hook the game. Check the log";
            if (!loaded.load(std::memory_order_relaxed))
                return "Load a save first";
            return {};
        }
    }

    void Gameplay(xt::Feature* row, Needs needs)
    {
        Lock& lock = rows.emplace_back();
        lock.row = row;
        lock.needs = needs;
        // A browser's action comes with a block of the kit's own, which still counts once the row isn't locked here.
        row->block = [&lock, before = std::move(row->block)] {
            std::string why = Reason(lock);
            return why.empty() && before ? before() : why;
        };
    }

    void Console(const xt::Feature* row, Needs names)
    {
        if (const auto lock = std::ranges::find(rows, row, &Lock::row); lock != rows.end())
            lock->console = names;
    }

    namespace
    {
        void CheckConsole()
        {
            for (Lock& lock : rows)
            {
                if (lock.absent || lock.consoleFound)
                    continue;
                const auto missing = std::ranges::find_if_not(lock.console, &game::console::Has);
                lock.consoleFound = missing == lock.console.end();
                const bool was = lock.consoleAbsent.exchange(!lock.consoleFound);
                if (!was && !lock.consoleFound)
                    xt::log::Warn("feature {} locked: the console has no {}", lock.row->Id(), *missing);
                else if (was && lock.consoleFound)
                    xt::log::Info("feature {} unlocked", lock.row->Id());
            }
        }
    }

    void Check(bool hooked)
    {
        hookFailed = !hooked;
        // Without the level there's no player to find, so nothing here can work.
        const bool noLevel = xt::scan::Missed("level global");
        for (Lock& lock : rows)
        {
            if (noLevel)
            {
                lock.absent = true;
                continue;
            }
            for (const char* need : lock.needs)
                if (xt::scan::Missed(need))
                {
                    // The log keeps what was missing for bug reports. The menu says what a player can act on.
                    lock.absent = true;
                    xt::log::Warn("feature {} locked: {} not found", lock.row->Id(), need);
                    break;
                }
        }
        if (noLevel)
            xt::log::Warn("every game row locked: level global not found");
    }

    void Refresh()
    {
        const bool now = game::player::Entity() != 0;
        static std::chrono::steady_clock::time_point checked;
        if (const auto time = std::chrono::steady_clock::now(); now && time - checked >= std::chrono::seconds(1))
        {
            checked = time;
            CheckConsole();
        }
        if (now != loaded.exchange(now))
            xt::log::Info("save {}", now ? "loaded" : "gone");
    }
}
