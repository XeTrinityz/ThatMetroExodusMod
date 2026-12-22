#pragma once

#include <cstddef>
#include <cstdint>

// What every entity has in common, and the registry that lists them all. Game thread only.
namespace tmem::game::entities
{
    // The world matrix, four rows of four floats. The last row is the position, x y z, with y up.
    inline constexpr std::ptrdiff_t Matrix = 0x110;
    inline constexpr std::ptrdiff_t Position = 0x140;
    // State bits. Hidden is set while the entity isn't in the world, like an enemy a script hasn't brought in yet. The
    // player and carried items have it set too.
    inline constexpr std::ptrdiff_t Flags = 0x174;
    inline constexpr std::uint32_t Hidden = 0x20;
    // The entity's name, a string pool handle. Scripts find entities by it.
    inline constexpr std::ptrdiff_t NameHandle = 0x238;
    // 0 to 1 for the living. Things that break, like the gas mask, keep their condition here too.
    inline constexpr std::ptrdiff_t Health = 0x3B8;
    // Which side it's on, the "friend_type" every entity loads.
    inline constexpr std::ptrdiff_t Team = 0x3D9;
    // What it hangs on, like a gun on the player's back, as a ref. A null parent means it's free in the world.
    inline constexpr std::ptrdiff_t Parent = 384;
    // Where the entity keeps its ref block. A ref anywhere in the game points at a block, and the block points back at
    // this slot in its entity.
    inline constexpr std::ptrdiff_t RefSlot = 0xE0;
    // An item's inventory part, built into the item. Its vcall +8 gives the item type.
    inline constexpr std::ptrdiff_t ItemPart = 0x620;
    inline constexpr std::ptrdiff_t ItemTypeCall = 0x8;

    // The registry has a slot for every 16-bit id.
    inline constexpr std::uint32_t Slots = 0xFFFF;

    // Finds the registry. On the start thread.
    void Install();

    // The entity in a registry slot, or 0 once it's gone.
    std::uintptr_t At(std::uint32_t id);

    // The registry's slots, for as long as its lock is held.
    class Table
    {
    public:
        explicit Table(std::uintptr_t slots) : slots_(slots) {}

        std::uintptr_t At(std::uint32_t id) const
        {
            return slots_ && id < Slots ? *reinterpret_cast<const std::uintptr_t*>(slots_ + 8 * id) : 0;
        }

    private:
        std::uintptr_t slots_;
    };

    // Runs `visit(context, table)` holding the registry's lock, the way the game holds it around its own walks. The
    // lock is let go even when the visit faults, as the game would hang on it for good. False when the registry wasn't
    // found.
    bool Hold(void* context, void (*visit)(void* context, const Table& table));

    // Calls `visit(table)` under the registry's lock. Nothing under it may call into the game, which takes the same
    // lock.
    template <class Visit>
    bool Locked(Visit visit)
    {
        return Hold(&visit, [](void* context, const Table& table) { (*static_cast<Visit*>(context))(table); });
    }

    // Calls `each(id, entity)` for every entity, under the registry's lock. False when the registry wasn't found.
    template <class Each>
    bool ForEach(Each each)
    {
        return Locked([&](const Table& table) {
            for (std::uint32_t id = 0; id < Slots; ++id)
                if (const auto entity = table.At(id))
                    each(id, entity);
        });
    }

    // The entity a ref points at, or 0. `address` is where the ref is kept, like an entity's parent field. Safe on
    // memory that may not be there.
    std::uintptr_t Referenced(std::uintptr_t address);

    // Whether the entity hangs off `holder` somewhere up its parents, like the lighter in the player's hand.
    bool CarriedBy(std::uintptr_t entity, std::uintptr_t holder);

    // How far the entity is from a position, x y z, in metres.
    float Distance(std::uintptr_t entity, const float* here);
}
