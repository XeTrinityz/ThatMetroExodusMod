#pragma once

#include <cstdint>

// The player's guns.
namespace tmem::game::weapons
{
    // Hooks and patches for the options below. On the start thread.
    void Install();

    // Puts back the game's code the patches changed. When the mod unloads.
    void Uninstall();

    // Any thread. A pneumatic gun's pressure never goes down, so it never needs pumping.
    void SetKeepPressure(bool on);

    // These three swap bytes of the game's code. The game can be in the middle of those bytes on its own thread or a
    // worker's, and at the start of a frame nothing is running them. So game thread only, from a tick or a restore.

    // Firing doesn't take from the magazine, so there's nothing to reload.
    void SetUnlimitedClip(bool on);

    // Guns don't get dirty and never jam.
    void SetAlwaysClean(bool on);

    // Any thread. Shots don't kick the view or the gun.
    void SetNoRecoil(bool on);

    // Game thread, like the two above. The gun stays still when you turn.
    void SetNoSway(bool on);

    // Any thread. How many times faster the player's guns fire. 1 is normal.
    void SetFireRate(float rate);

    // Any thread. How many times more damage the player does. 1 is normal.
    void SetDamageScale(float scale);

    // Any thread. How many times more damage the player takes, from anything. 1 is normal.
    void SetDamageTakenScale(float scale);

    // Whether an entity takes hits the way people do. The creatures built on people, like the monsters, do too. Safe on
    // any entity and under the registry's lock, as it only reads.
    bool IsCreature(std::uintptr_t entity);

    // Whether an entity is a gun. Safe the same way.
    bool IsGun(std::uintptr_t entity);
}
