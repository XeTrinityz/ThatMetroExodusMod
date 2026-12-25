#include "game/entities.h"

#include <cmath>
#include <intrin.h>

#include "xt/core/scan.h"
#include "game/engine.h"

namespace tmem::game::entities
{
    namespace
    {
        // The game's own walk over every slot, which is what finds the registry's global. The table sits at +0x10 with a
        // spin lock at +8, which that walk skips but the game's searches take.
        constexpr const char* RegistryPattern = "48 89 5C 24 08 57 48 83 EC 20 48 8B 3D ?? ?? ?? ?? 33 DB 0F 1F 40 00";
        constexpr std::ptrdiff_t RegistryLock = 8;
        constexpr std::ptrdiff_t RegistryTable = 0x10;
        // Deep enough for a lamp on a gun on a holster on the player.
        constexpr int ParentDepth = 8;

        std::uintptr_t Registry()
        {
            static const std::uintptr_t* const global = [] {
                const auto at = Need("entity registry", RegistryPattern, "markers, lights and Give Gun won't work");
                return at ? reinterpret_cast<const std::uintptr_t*>(xt::scan::Rip(at + 10, 3, 7)) : nullptr;
            }();
            return global ? *global : 0;
        }
    }

    void Install()
    {
        Registry();
    }

    std::uintptr_t At(std::uint32_t id)
    {
        const auto registry = Registry();
        const auto table = registry ? Field<std::uintptr_t>(registry, RegistryTable) : 0;
        return table && id < Slots ? Field<std::uintptr_t>(table, 8 * id) : 0;
    }

    bool Hold(void* context, void (*visit)(void* context, const Table& table))
    {
        const auto registry = Registry();
        if (!registry)
            return false;
        // The game's own lock: 0 when free, -1 while held, and never taken twice by one thread.
        auto* lock = reinterpret_cast<volatile long*>(registry + RegistryLock);
        while (_InterlockedCompareExchange(lock, -1, 0) != 0)
            _mm_pause();
        __try
        {
            const Table table(Field<std::uintptr_t>(registry, RegistryTable));
            visit(context, table);
        }
        __finally
        {
            *lock = 0;
        }
        return true;
    }

    std::uintptr_t Referenced(std::uintptr_t address)
    {
        std::uintptr_t ref = 0, block = 0;
        if (!Read(address, ref) || !ref || !Read(ref, block) || block <= static_cast<std::uintptr_t>(RefSlot))
            return 0;
        return block - RefSlot;
    }

    bool CarriedBy(std::uintptr_t entity, std::uintptr_t holder)
    {
        for (int depth = 0; depth < ParentDepth; ++depth)
        {
            entity = Referenced(entity + Parent);
            if (!entity)
                return false;
            if (entity == holder)
                return true;
        }
        return false;
    }

    float Distance(std::uintptr_t entity, const float* here)
    {
        const float* at = &Field<float>(entity, Position);
        return std::hypot(at[0] - here[0], at[1] - here[1], at[2] - here[2]);
    }
}
