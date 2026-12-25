#include "game/frame.h"

#include <string>
#include <vector>

#include "xt/core/guard.h"
#include "xt/core/log.h"

namespace tmem::game::frame
{
    namespace
    {
        struct Job
        {
            std::string name;
            std::function<void()> run;
            bool failed = false;
        };
        // Filled before the hook goes in, then only used on the game thread.
        std::vector<Job> jobs;
    }

    void Every(const char* name, std::function<void()> run)
    {
        jobs.push_back({name, std::move(run)});
    }

    void Run()
    {
        for (auto& job : jobs)
        {
            if (job.failed || xt::guard::Run(job.name, job.run))
                continue;
            job.failed = true;
            xt::log::Error("game: {} faulted and is off until the game restarts", job.name);
        }
    }
}
