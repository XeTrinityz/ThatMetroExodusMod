#include "game/weapons.h"

#include <atomic>
#include <cstdint>
#include <windows.h>

#include "xt/core/hooks.h"
#include "xt/core/log.h"
#include "xt/core/patch.h"
#include "game/engine.h"
#include "game/entities.h"
#include "game/player.h"

namespace tmem::game::weapons
{
    namespace
    {
        // weapon::set_air_pressure(weapon, pressure, also set the target). Shooting, pumping and the overcharge drain
        // all go through it. Only pneumatic guns (Tikhar, Helsing) have pressure. The pattern holds the pressure's
        // offset, so a build that moves it fails the search instead of writing somewhere else.
        constexpr const char* SetPressurePattern = "40 57 48 83 EC 60 0F 29 7C 24 ?? 48 8B F9 F3 0F 10 B9 40 1B 00 00 F3 0F 11 89 40 1B 00 00";
        // weapon +0x1B40, as a float index.
        constexpr int PressureIndex = 0x1B40 / 4;

        // The shot: `movzx esi, byte [weapon+1279h]` (rounds in the magazine), `sub esi, ebx` (rounds fired), then
        // set_clip. The patch turns the subtract into a two-byte nop.
        constexpr const char* ClipPattern = "0F B6 B7 ?? ?? 00 00 48 8B 07 2B F3 44 0F B6 C5 4C 89 74 24 ?? 8B D6 48 8B CF FF 90 ?? ?? 00 00";
        constexpr std::ptrdiff_t ClipSubtract = 10;

        // weapon::set_jammed(weapon, jammed): `test edx, edx` then stores whether to jam. As `xor edx, edx` it never
        // jams.
        constexpr const char* JamPattern = "40 53 48 83 EC 40 85 D2 48 8B D9 0F 95 C0 88 81 ?? ?? 00 00 E8";
        constexpr std::ptrdiff_t JamTest = 6;

        // The update of an entity's four shader values, half floats from +0xB0, which every kind of entity runs. On a gun
        // and on each part fitted to it the first one is the dirt, and the gun shows the mean of its own and its parts'.
        constexpr const char* DirtPattern = "48 8B C4 48 89 70 10 48 89 78 18 55 48 8D 68 A1 48 81 EC B0 00 00 00 48 8B B1 80 02 00 00";
        constexpr std::ptrdiff_t DirtAmount = 0xB0;

        // weapon::recoil(weapon, amount, axis) gives how far a shot kicks on one axis (0 up, 1 sideways, 2 shake),
        // after attachments, crouching and aiming. Everything that moves the view or the gun on a shot reads it.
        constexpr const char* RecoilPattern = "48 8B C4 53 56 41 54 41 56 41 57 48 81 EC 90 00 00 00 0F 29 78 A8 33 F6 44 0F 29 40 98 0F 28 F9 44 0F 29 48 88 4C 8B F1";

        // The gun sway from turning: two floats on the player clamped to -1..1, then loaded into xmm6 and xmm7 for the
        // animation. The patch loads zero instead.
        constexpr const char* SwayPattern = "F3 41 0F 10 97 ?? ?? 00 00 F3 0F 5D 94 24 ?? 00 00 00 F3 0F 5F 94 24 ?? 00 00 00 F3 41 0F 11 97 ?? ?? 00 00 F3 41 0F 10 B7 ?? ?? 00 00 F3 41 0F 10 BF ?? ?? 00 00";
        constexpr std::ptrdiff_t SwayLoads = 36;

        // weapon::shot_interval(weapon part at +0x9B0) gives the seconds between shots. The config's rpm is turned into
        // 60 / rpm on load, and attachments apply here. Every gun has a fire part built in at +0x9B0, and this is slot
        // +0xD0 of that part's vtable, which is what tells a gun from everything else.
        constexpr const char* ShotIntervalPattern = "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 40 0F B6 81 5A FF FF FF 48 8D B9 50 F6 FF FF 33 F6 48 8B D9 3C 37 77";
        // The Gatling's own version, which goes by how fast the barrels spin. The flamethrower is built on the Gatling.
        constexpr const char* SpinIntervalPattern = "48 83 EC 28 85 D2 74 47 48 81 C1 50 F6 FF FF 80 B9 67 1B 00 00 00 74 16";
        constexpr std::ptrdiff_t ShotIntervalPart = 0x9B0;
        constexpr std::ptrdiff_t ShotIntervalCall = 0xD0;
        // Who holds a gun, the way the game's own owner lookup walks it: weapon +0x638 points at a pointer to a node + 8,
        // the node's +0x18 holds the holder at +8. At the workbench the holder is the workbench's gun rack, not a person.
        constexpr std::ptrdiff_t WeaponHolderRef = 0x638;
        constexpr std::ptrdiff_t HolderNodeLink = 0x18;
        constexpr std::ptrdiff_t HolderLinkObject = 0x8;

        using ShotIntervalFn = float(__fastcall*)(std::uintptr_t part);
        ShotIntervalFn originalShotInterval = nullptr;
        std::atomic<float> fireRate = 1.0f;

        // The shot interval is asked for on more threads than the game's, like the workbench's preview, where any link in
        // the chain can be missing or on its way out, the player too. A fault here would take the game down with it.
        // The holder is only compared: calling into it assumed it was a person, and at the workbench it isn't.
        bool HeldByPlayer(std::uintptr_t weapon)
        {
            __try
            {
                const auto ref = Field<std::uintptr_t>(weapon, WeaponHolderRef);
                if (!ref)
                    return false;
                const auto inner = Field<std::uintptr_t>(ref, 0);
                if (inner <= 8)
                    return false;
                const auto link = Field<std::uintptr_t>(inner - 8, HolderNodeLink);
                const auto holder = link ? Field<std::uintptr_t>(link, HolderLinkObject) : 0;
                return holder && player::Is(holder);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        float __fastcall ShotIntervalDetour(std::uintptr_t part)
        {
            xt::hooks::Guard guard;
            const float interval = originalShotInterval(part);
            const float rate = fireRate;
            if (rate == 1.0f)
                return interval;
            return HeldByPlayer(part - ShotIntervalPart) ? interval / rate : interval;
        }

        // Taking a hit off health, (damage part, hit, &health, ...): one version for most things, one for human NPCs with
        // stagger on top, and a bare one. Callers reach them through vtables or a tail jump, so hooks are safe even on
        // the leaves. Each takes hit +0x14 off the health. The hit starts with a ref to who caused it.
        constexpr const char* DamageApplyPattern = "F3 41 0F 10 18 0F 28 D3 F3 0F 5C 52 14 F3 41 0F 11 10 44 8B 49 68 41 F6 C1 01 75 14 0F B7 42 36";
        constexpr const char* NpcDamageApplyPattern = "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 30 F3 41 0F 10 18 49 8B F0 0F 28 D3 48 8B FA F3 0F 5C 52 14";
        constexpr const char* BareDamageApplyPattern = "F3 41 0F 10 00 F3 0F 5C 42 14 F3 41 0F 11 00 C3";
        constexpr std::ptrdiff_t HitAmount = 0x14;
        // The part that takes hits is built into the entity, so +0x3B0 is its vtable. The vtable's +8 is the damage
        // function. People and the creatures built on them use the NPC one.
        constexpr std::ptrdiff_t EntityHitPart = 0x3B0;
        constexpr std::ptrdiff_t HitPartDamageCall = 8;
        // Kept from the hook, since the hook changes the bytes the pattern matches.
        std::uintptr_t npcDamageApply = 0;
        std::uintptr_t shotInterval = 0;
        std::uintptr_t spinInterval = 0;

        using DamageApplyFn = std::uint64_t(__fastcall*)(std::uintptr_t part, std::uintptr_t hit, float* health, std::uintptr_t extra);
        DamageApplyFn originalDamageApply = nullptr;
        DamageApplyFn originalNpcDamageApply = nullptr;
        DamageApplyFn originalBareDamageApply = nullptr;
        std::atomic<float> damageScale = 1.0f;
        std::atomic<float> damageTakenScale = 1.0f;

        // Anything can cause a hit, a grenade or fire too, so the object is compared as is, never called into.
        bool CausedByPlayer(std::uintptr_t hit)
        {
            return player::Is(entities::Referenced(hit));
        }

        // A hit that comes off the player's own health, like the blast of their own grenade.
        bool OnPlayer(const float* health)
        {
            return health == player::Health();
        }

        template <DamageApplyFn* Original>
        std::uint64_t __fastcall DamageApplyDetour(std::uintptr_t part, std::uintptr_t hit, float* health, std::uintptr_t extra)
        {
            xt::hooks::Guard guard;
            const float dealt = damageScale, taken = damageTakenScale;
            if (dealt == 1.0f && taken == 1.0f)
                return (*Original)(part, hit, health, extra);
            const float scale = OnPlayer(health) ? taken : dealt != 1.0f && CausedByPlayer(hit) ? dealt : 1.0f;
            if (scale == 1.0f)
                return (*Original)(part, hit, health, extra);
            float& amount = Field<float>(hit, HitAmount);
            const float original = amount;
            amount = original * scale;
            const auto result = (*Original)(part, hit, health, extra);
            amount = original;
            return result;
        }

        using RecoilFn = float(__fastcall*)(std::uintptr_t weapon, float amount, std::uint8_t axis);
        RecoilFn originalRecoil = nullptr;
        std::atomic<bool> noRecoil = false;
        xt::patch::Patch sway;

        float __fastcall RecoilDetour(std::uintptr_t weapon, float amount, std::uint8_t axis)
        {
            xt::hooks::Guard guard;
            if (noRecoil)
                return 0.0f;
            return originalRecoil(weapon, amount, axis);
        }

        using SetPressureFn = void(__fastcall*)(float* weapon, float pressure, int setTarget);
        SetPressureFn originalSetPressure = nullptr;
        using DirtFn = std::int64_t(__fastcall*)(std::uintptr_t entity);
        DirtFn originalDirt = nullptr;

        std::atomic<bool> keepPressure = false;
        std::atomic<bool> alwaysClean = false;
        xt::patch::Patch clip;
        xt::patch::Patch jam;

        void __fastcall SetPressureDetour(float* weapon, float pressure, int setTarget)
        {
            xt::hooks::Guard guard;
            if (keepPressure && pressure < weapon[PressureIndex])
            {
                static std::atomic<bool> logged = false;
                if (!logged.exchange(true))
                    xt::log::Info("weapons: kept pressure at {:.3f} instead of {:.3f}", weapon[PressureIndex], pressure);
                pressure = weapon[PressureIndex];
            }
            originalSetPressure(weapon, pressure, setTarget);
        }

        // Whether the part built into an entity at `part` has `function` at `slot` of its vtable. Not every class is as
        // big as the ones that do, so the reads are guarded.
        bool PartCalls(std::uintptr_t part, std::ptrdiff_t slot, std::uintptr_t function)
        {
            std::uintptr_t table = 0, call = 0;
            return function && Read(part, table) && table && Read(table + slot, call) && call == function;
        }

        // Deep enough for a part fitted to a part of a gun.
        constexpr int GunPartDepth = 4;

        // Whether the entity is a gun or hangs on one, like a sight or a magazine.
        bool OnGun(std::uintptr_t entity)
        {
            for (int depth = 0; entity && depth < GunPartDepth; ++depth)
            {
                if (IsGun(entity))
                    return true;
                entity = entities::Referenced(entity + entities::Parent);
            }
            return false;
        }

        // Everything else keeps its value, which is something other than dirt there.
        std::int64_t __fastcall DirtDetour(std::uintptr_t entity)
        {
            xt::hooks::Guard guard;
            if (alwaysClean && Field<std::uint16_t>(entity, DirtAmount) != 0 && OnGun(entity))
                Field<std::uint16_t>(entity, DirtAmount) = 0;
            return originalDirt(entity);
        }
    }

    void Install()
    {
        xt::hooks::CreateAt("set_air_pressure", SetPressurePattern, &SetPressureDetour, &originalSetPressure, "Pressure Never Drops won't work");
        xt::hooks::CreateAt("weapon dirt", DirtPattern, &DirtDetour, &originalDirt, "Always Clean won't keep guns clean");
        xt::hooks::CreateAt("weapon recoil", RecoilPattern, &RecoilDetour, &originalRecoil, "No Recoil won't work");
        shotInterval = xt::hooks::CreateAt("shot interval", ShotIntervalPattern, &ShotIntervalDetour, &originalShotInterval,
            "Fire Rate, Find Guns and weapon markers won't work");
        spinInterval = Need("spin interval", SpinIntervalPattern, "The Gatling won't be listed or marked");
        xt::hooks::CreateAt("damage apply", DamageApplyPattern, &DamageApplyDetour<&originalDamageApply>, &originalDamageApply,
            "Damage won't work on some targets");
        npcDamageApply = xt::hooks::CreateAt("npc damage apply", NpcDamageApplyPattern, &DamageApplyDetour<&originalNpcDamageApply>,
            &originalNpcDamageApply, "Damage won't work on people, and enemy and friend markers are off");
        xt::hooks::CreateAt("bare damage apply", BareDamageApplyPattern, &DamageApplyDetour<&originalBareDamageApply>,
            &originalBareDamageApply, "Damage won't work on some objects");

        clip.Find("weapon clip", ClipPattern, ClipSubtract, {0x66, 0x90}, "Unlimited Clip won't work");
        jam.Find("weapon jam", JamPattern, JamTest, {0x31, 0xD2}, "Always Clean won't stop jams");
        // xorps xmm6, xmm6 and xorps xmm7, xmm7, each padded with a 6-byte nop.
        sway.Find("weapon sway", SwayPattern, SwayLoads,
            {0x0F, 0x57, 0xF6, 0x66, 0x0F, 0x1F, 0x44, 0x00, 0x00, 0x0F, 0x57, 0xFF, 0x66, 0x0F, 0x1F, 0x44, 0x00, 0x00},
            "No Turn Sway won't work");
    }

    void Uninstall()
    {
        clip.Apply(false);
        jam.Apply(false);
        sway.Apply(false);
    }

    void SetKeepPressure(bool on)
    {
        keepPressure = on;
    }

    void SetUnlimitedClip(bool on)
    {
        clip.Apply(on);
    }

    void SetAlwaysClean(bool on)
    {
        alwaysClean = on;
        jam.Apply(on);
    }

    void SetNoRecoil(bool on)
    {
        noRecoil = on;
    }

    void SetNoSway(bool on)
    {
        sway.Apply(on);
    }

    void SetFireRate(float rate)
    {
        fireRate = rate;
    }

    void SetDamageScale(float scale)
    {
        damageScale = scale;
    }

    void SetDamageTakenScale(float scale)
    {
        damageTakenScale = scale;
    }

    bool IsCreature(std::uintptr_t entity)
    {
        return PartCalls(entity + EntityHitPart, HitPartDamageCall, npcDamageApply);
    }

    bool IsGun(std::uintptr_t entity)
    {
        const auto part = entity + ShotIntervalPart;
        return PartCalls(part, ShotIntervalCall, shotInterval) || PartCalls(part, ShotIntervalCall, spinInterval);
    }
}
