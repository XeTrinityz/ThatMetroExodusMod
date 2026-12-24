#include "game/player.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

#include "xt/core/hooks.h"
#include "xt/core/log.h"
#include "game/engine.h"
#include "game/entities.h"

namespace tmem::game::player
{
    namespace
    {
        constexpr std::ptrdiff_t LevelPlayer = 0x28;
        // Turns the level's player into the entity that holds health and the inventory.
        constexpr std::ptrdiff_t PlayerEntityCall = 0x860;
        constexpr std::ptrdiff_t EntityInventory = 0x10F0;
        // Stamina, 0 to 1, and whether sprinting is allowed. The second goes off when stamina runs out and only comes
        // back on a timer.
        constexpr std::ptrdiff_t EntityStamina = 0x2A1C;
        constexpr std::ptrdiff_t EntityCanSprint = 0x2A21;
        // Scripts slow the player and then stop sprinting, like when running with the gas mask on. Seven movement speed
        // factors (walk, run, sprint, crouch and the rest) each ease toward a target, and five bytes allow each move.
        // The game's default for every factor and target is 1.
        constexpr std::ptrdiff_t EntityMoveSpeeds = 0x24F0;
        constexpr std::ptrdiff_t EntityMoveTargets = 0x250C;
        constexpr int MoveFactors = 7;
        constexpr std::ptrdiff_t EntityMoveAllowed = 0x2528;
        // The movement actions held, set and cleared by the game's press and release handlers.
        constexpr std::ptrdiff_t EntityHeldMoves = 0x1D54;
        // Which factor is which: the first four scale walking, running, sprinting and crouching. The fifth scales the
        // speed a jump starts with.
        constexpr int RunFactors = 4;
        constexpr int JumpFactor = 4;
        constexpr int MoveAllowBytes = 5;

        // The stamina drain: (entity, &stamina, amount). Sprinting and jumping both go through it.
        constexpr const char* DrainPattern = "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 20 57 48 83 EC 40 F3 0F 10 02 0F 57 DB F3 0F 5C C2";
        using DrainFn = std::int64_t(__fastcall*)(std::uintptr_t entity, float* stamina, float amount);
        DrainFn originalDrain = nullptr;
        std::atomic<bool> infiniteStamina = false;

        // Script actions that slow the player or switch moves off: (entity, block, ...). The block holds seven speed
        // targets at +0x10, or five allow bytes at +0 (2 means leave as is).
        constexpr const char* MoveTargetsPattern = "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 40 F3 0F 10 62 10 49 8B F0";
        // The allow bytes are set from inside a script action's run function, reached through its vtable. The setter
        // itself can't be hooked: the action keeps a pointer in r9 across that call, which a detour would wipe.
        // The block sits at action +0x28.
        constexpr const char* MoveAllowActionPattern = "40 53 48 83 EC 30 48 8B 12 48 8B D9 48 85 D2 0F 84 ?? ?? ?? ?? 48 8B 12 48 85 D2 0F 84 ?? ?? ?? ?? 48 8D 82 20 FF FF FF 48 F7 DA 48 1B C9 48 23 C8 48 8B 01 FF 90 60 08 00 00 48 85 C0 74 ?? 4C 8D 4B C8";
        constexpr std::ptrdiff_t ActionMoveAllowBlock = 0x28;
        using MoveTargetsFn = std::uint64_t(__fastcall*)(std::uintptr_t entity, const std::uint8_t* block, const char* name);
        using MoveAllowActionFn = void(__fastcall*)(std::uintptr_t action, void* target);
        MoveTargetsFn originalMoveTargets = nullptr;
        MoveAllowActionFn originalMoveAllowAction = nullptr;
        // The player while Unlimited Stamina is on, from the last Rest, so the detours leave everyone else alone.
        std::atomic<std::uintptr_t> restedEntity = 0;

        bool Resting(std::uintptr_t entity)
        {
            return infiniteStamina && entity && entity == restedEntity;
        }

        // What the scripts want for the player while Unlimited Stamina holds its own values: the speed targets and the
        // allowed moves, as they stood when it went on and as each script action since would have left them. They go
        // back to the player when it goes off, so a place the game makes you walk in is one again.
        struct Scripted
        {
            std::uintptr_t entity = 0;
            float targets[MoveFactors] = {};
            std::uint8_t allowed[MoveAllowBytes] = {};
        };
        // The script actions run on the game's own threads.
        std::mutex scriptedLock;
        Scripted scripted;
        // The game's setter takes a target this close to zero as zero.
        constexpr float MoveTargetDeadZone = 0.05f;
        // An allow byte that leaves the move as it is.
        constexpr std::uint8_t MoveAllowKeep = 2;

        std::uint64_t __fastcall MoveTargetsDetour(std::uintptr_t entity, const std::uint8_t* block, const char* name)
        {
            xt::hooks::Guard guard;
            if (Resting(entity))
            {
                static std::atomic<bool> logged = false;
                if (!logged.exchange(true))
                {
                    const auto* targets = reinterpret_cast<const float*>(block + 0x10);
                    xt::log::Info("player: kept a script from setting move speeds {:.2f} {:.2f} {:.2f} {:.2f} {:.2f} {:.2f} {:.2f}", targets[0],
                        targets[1], targets[2], targets[3], targets[4], targets[5], targets[6]);
                }
                std::scoped_lock held(scriptedLock);
                if (scripted.entity == entity)
                    for (int i = 0; i < MoveFactors; ++i)
                    {
                        const float target = reinterpret_cast<const float*>(block + 0x10)[i];
                        scripted.targets[i] = std::fabs(target) < MoveTargetDeadZone ? 0.0f : target;
                    }
                return 0;
            }
            return originalMoveTargets(entity, block, name);
        }

        void AllowAllMoves(std::uintptr_t entity)
        {
            for (int i = 0; i < MoveAllowBytes; ++i)
                Field<std::uint8_t>(entity, EntityMoveAllowed + i) = 1;
        }

        // The action may free itself on the way out, so its block is read first.
        void __fastcall MoveAllowActionDetour(std::uintptr_t action, void* target)
        {
            xt::hooks::Guard guard;
            std::uint8_t block[MoveAllowBytes]{};
            std::memcpy(block, reinterpret_cast<const void*>(action + ActionMoveAllowBlock), sizeof(block));
            originalMoveAllowAction(action, target);
            const auto entity = restedEntity.load();
            if (!Resting(entity))
                return;
            static std::atomic<bool> logged = false;
            if (!logged.exchange(true))
                xt::log::Info("player: a script set allowed moves {} {} {} {} {}, switched them back on", block[0], block[1], block[2],
                    block[3], block[4]);
            {
                std::scoped_lock held(scriptedLock);
                if (scripted.entity == entity)
                    for (int i = 0; i < MoveAllowBytes; ++i)
                        if (block[i] != MoveAllowKeep)
                            scripted.allowed[i] = block[i] == 1;
            }
            AllowAllMoves(entity);
        }

        // Run Speed and Jump Height write the targets too, so nothing above the game's own 1 is taken for a script's.
        void KeepScripted(std::uintptr_t entity)
        {
            std::scoped_lock held(scriptedLock);
            if (scripted.entity == entity)
                return;
            scripted.entity = entity;
            for (int i = 0; i < MoveFactors; ++i)
                scripted.targets[i] = std::min(Field<float>(entity, EntityMoveTargets + 4 * i), 1.0f);
            for (int i = 0; i < MoveAllowBytes; ++i)
                scripted.allowed[i] = Field<std::uint8_t>(entity, EntityMoveAllowed + i);
        }

        // The speeds ease to their targets on their own.
        void HandBackScripted()
        {
            std::scoped_lock held(scriptedLock);
            const auto entity = Entity();
            if (entity && entity == scripted.entity)
            {
                for (int i = 0; i < MoveFactors; ++i)
                    Field<float>(entity, EntityMoveTargets + 4 * i) = scripted.targets[i];
                for (int i = 0; i < MoveAllowBytes; ++i)
                    Field<std::uint8_t>(entity, EntityMoveAllowed + i) = scripted.allowed[i];
            }
            scripted.entity = 0;
        }

        std::int64_t __fastcall DrainDetour(std::uintptr_t entity, float* stamina, float amount)
        {
            xt::hooks::Guard guard;
            if (infiniteStamina)
                return 0;
            return originalDrain(entity, stamina, amount);
        }

        // inventory->what's in a slot (slot, 0).
        constexpr std::ptrdiff_t InventorySlotCall = 0x60;
        // Typed views of what's in a slot.
        constexpr std::ptrdiff_t SlotItemCall = 0xF8;
        constexpr std::ptrdiff_t SlotChargerCall = 0x138;
        // The mask takes hits like any entity, so its condition sits where an entity keeps health.
        constexpr std::ptrdiff_t SlotMaskCall = 0x88;
        constexpr std::ptrdiff_t SlotMapPadCall = 0x128;

        // The count functions of an item's inventory part.
        constexpr std::ptrdiff_t CountSetCall = 0x340;
        constexpr std::ptrdiff_t CountGetCall = 0x348;

        constexpr std::ptrdiff_t ChargerBattery = 0xB58;

        std::uintptr_t InSlot(Slot slot)
        {
            const auto inventory = Inventory();
            if (!inventory)
                return 0;
            return Call<std::uintptr_t>(inventory, InventorySlotCall, static_cast<std::uint64_t>(slot), std::uint64_t{0});
        }

        std::uintptr_t Typed(Slot slot, std::ptrdiff_t view)
        {
            const auto held = InSlot(slot);
            return held ? Call<std::uintptr_t>(held, view) : 0;
        }

        std::uintptr_t CountPart(Slot slot)
        {
            const auto item = Typed(slot, SlotItemCall);
            return item ? item + entities::ItemPart : 0;
        }

        // Karma is a list of what was given so far, 8 bytes each: the points, then a string pool handle that says what for.
        // The adder is (entity, points, &reason), and its pattern holds the list's offset.
        constexpr const char* AddKarmaPattern =
            "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 41 56 48 83 EC 30 48 8D 99 68 36 00 00 8B FA 0F B7 53 0A";
        constexpr std::ptrdiff_t EntityKarma = 0x3668;
        constexpr std::ptrdiff_t EntityKarmaCount = EntityKarma + 0xA;
        struct KarmaPoints
        {
            std::int32_t points;
            std::uint32_t reason;
        };
        using AddKarmaFn = void(__fastcall*)(std::uintptr_t entity, int points, const std::uint32_t* reason);

        AddKarmaFn KarmaAdder()
        {
            static const auto add = reinterpret_cast<AddKarmaFn>(Need("karma", AddKarmaPattern, "karma can't be read or changed"));
            return add;
        }

        float* FieldOf(std::uintptr_t object, std::ptrdiff_t offset)
        {
            return object ? &Field<float>(object, offset) : nullptr;
        }

        void SetFactors(int first, int count, float scale)
        {
            const auto entity = Entity();
            if (!entity)
                return;
            for (int i = first; i < first + count; ++i)
            {
                Field<float>(entity, EntityMoveTargets + 4 * i) = scale;
                Field<float>(entity, EntityMoveSpeeds + 4 * i) = scale;
            }
        }
    }

    std::uintptr_t Object()
    {
        const auto level = Level();
        return level ? Field<std::uintptr_t>(level, LevelPlayer) : 0;
    }

    std::uintptr_t Entity()
    {
        const auto player = Object();
        return player ? Call<std::uintptr_t>(player, PlayerEntityCall) : 0;
    }

    bool Is(std::uintptr_t object)
    {
        const auto player = Object();
        return object && player && (object == player || object == Call<std::uintptr_t>(player, PlayerEntityCall));
    }

    std::uintptr_t Inventory()
    {
        const auto entity = Entity();
        return entity ? Field<std::uintptr_t>(entity, EntityInventory) : 0;
    }

    float* Health()
    {
        return FieldOf(Entity(), entities::Health);
    }

    void Install()
    {
        constexpr const char* Loss = "Unlimited Stamina is weaker";
        xt::hooks::CreateAt("stamina drain", DrainPattern, &DrainDetour, &originalDrain, Loss);
        xt::hooks::CreateAt("script move speeds", MoveTargetsPattern, &MoveTargetsDetour, &originalMoveTargets, Loss);
        xt::hooks::CreateAt("script allowed moves", MoveAllowActionPattern, &MoveAllowActionDetour, &originalMoveAllowAction, Loss);
        KarmaAdder();
    }

    void SetInfiniteStamina(bool on)
    {
        if (infiniteStamina.exchange(on) && !on)
            HandBackScripted();
    }

    void Rest()
    {
        const auto entity = Entity();
        restedEntity = entity;
        if (!entity)
            return;
        KeepScripted(entity);
        Field<float>(entity, EntityStamina) = 1.0f;
        Field<std::uint8_t>(entity, EntityCanSprint) = 1;
        for (int i = 0; i < MoveFactors; ++i)
        {
            float& target = Field<float>(entity, EntityMoveTargets + 4 * i);
            float& speed = Field<float>(entity, EntityMoveSpeeds + 4 * i);
            target = std::max(target, 1.0f);
            speed = std::max(speed, 1.0f);
        }
        AllowAllMoves(entity);
    }

    std::uint32_t HeldMoves()
    {
        const auto entity = Entity();
        return entity ? Field<std::uint32_t>(entity, EntityHeldMoves) : 0;
    }

    void SetRunSpeed(float scale)
    {
        SetFactors(0, RunFactors, scale);
    }

    void SetJumpHeight(float scale)
    {
        // The factor scales the jump's starting speed, and the height goes with its square.
        SetFactors(JumpFactor, 1, std::sqrt(scale));
    }

    Battery* Charger()
    {
        const auto charger = Typed(Slot::Charger, SlotChargerCall);
        return charger ? &Field<Battery>(charger, ChargerBattery) : nullptr;
    }

    std::uintptr_t MapPad()
    {
        return Typed(Slot::Map, SlotMapPadCall);
    }

    float* MaskCondition()
    {
        return FieldOf(Typed(Slot::GasMask, SlotMaskCall), entities::Health);
    }

    std::optional<int> Karma()
    {
        const auto entity = Entity();
        if (!entity || !KarmaAdder())
            return std::nullopt;
        const auto* list = Field<const KarmaPoints*>(entity, EntityKarma);
        const auto count = Field<std::uint16_t>(entity, EntityKarmaCount);
        int total = 0;
        for (std::uint16_t i = 0; list && i < count; ++i)
            total += list[i].points;
        return total;
    }

    bool AddKarma(int points)
    {
        const auto entity = Entity();
        const auto add = KarmaAdder();
        if (!entity || !add)
            return false;
        const std::uint32_t reason = 0;
        add(entity, points, &reason);
        xt::log::Info("player: karma {:+}, now {}", points, Karma().value_or(0));
        return true;
    }

    std::optional<int> Count(Slot slot)
    {
        const auto part = CountPart(slot);
        if (!part)
            return std::nullopt;
        return static_cast<int>(Call<std::uint32_t>(part, CountGetCall));
    }

    bool SetCount(Slot slot, int count)
    {
        const auto part = CountPart(slot);
        if (!part)
            return false;
        Call<void>(part, CountSetCall, static_cast<std::uint64_t>(std::clamp(count, 0, 0xFFFF)));
        return true;
    }
}
