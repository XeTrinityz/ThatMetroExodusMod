#include "game/travel.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <string>
#include <vector>
#include <windows.h>

#include "xt/core/log.h"
#include "xt/core/scan.h"
#include "game/engine.h"
#include "game/entities.h"
#include "game/map.h"
#include "game/player.h"

namespace tmem::game::travel
{
    namespace
    {
        // entity::set_xform(matrix, force), a virtual. It moves the entity, its character controller and physics shell,
        // and clears what it was doing. The player's override then resets the player's own state.
        constexpr std::ptrdiff_t SetXformCall = 0x200;
        // What set_xform moves the player's body through: the movement part at +0x800, its controller at +0x10 with
        // set_position at vcall +168, and its own copy of the position at +0x18. The entity keeps another at +0xF18, and
        // its velocities from +0x6B8.
        constexpr std::ptrdiff_t EntityMovement = 0x800;
        constexpr std::ptrdiff_t MovementController = 0x10;
        constexpr std::ptrdiff_t ControllerSetPositionCall = 168;
        constexpr std::ptrdiff_t MovementPosition = 0x18;
        constexpr std::ptrdiff_t EntityPendingPosition = 0xF18;
        constexpr std::ptrdiff_t EntityVelocity = 0x6B8;
        constexpr std::size_t EntityVelocitySize = 0x20;

        // The physics scene. A cmp against it in the engine's physics code points at the global.
        constexpr const char* ScenePattern = "48 83 3D ?? ?? ?? ?? 00 75 06 8B 43 28 89";
        // PxScene's vtable, PhysX 3.4: raycast, then sweep, then overlap at +0x2D8, which the game calls inside a read
        // lock the same way.
        constexpr std::ptrdiff_t SceneRaycast = 0x2C8;
        constexpr std::ptrdiff_t SceneLockRead = 0x320;
        constexpr std::ptrdiff_t SceneUnlockRead = 0x328;

        // PxRaycastHit as this build lays it out: the hit position sits at +28, as the game's own results showed.
        struct RayHit
        {
            void* actor = nullptr;
            void* shape = nullptr;
            std::uint32_t faceIndex = 0;
            std::uint16_t flags = 0;
            std::uint32_t unknown = 0;
            float position[3] = {};
            float normal[3] = {};
            float distance = 0;
            float u = 0;
            float v = 0;
        };
        static_assert(sizeof(RayHit) == 64 && offsetof(RayHit, position) == 28);

        // PxShape::getQueryFilterData, the vcall the game's own query filter reads a shape's group through. Word 3 holds the
        // group in its low five bits, which the game tests against a query's group mask, and 0x80 on the volumes that
        // fill the level, which are no ground to stand on.
        constexpr std::ptrdiff_t ShapeQueryFilterCall = 160;
        constexpr std::uint32_t VolumeFlag = 0x80;
        constexpr std::uint32_t GroupMask = 0x1F;
        // The group of what the player's body collides with. Volumes in it are the invisible walls around places you
        // aren't meant to reach.
        constexpr std::uint32_t PlayerGroup = 10;
        // The level-wide floor under the water, which you wade on.
        constexpr std::uint32_t WaterGroup = 19;

        // Something a vertical ray passed through: its height, whether you can stand on it, its filter word and its shape.
        struct Surface
        {
            float y = 0;
            bool solid = false;
            std::uint32_t group = 0;
            const void* shape = nullptr;
            // How far along the ray.
            float distance = 0;
        };

        // A PxRaycastBuffer that keeps every surface under x z. PhysX hands it the hits in batches whenever its buffer
        // fills, as there are far more than fit.
        class RayBuffer
        {
        public:
            // Keeps only what's on the vertical line through x z.
            RayBuffer(float x, float z) : column(true), x(x), z(z) {}
            // Keeps everything along the ray.
            RayBuffer() = default;

            virtual bool ProcessTouches(const RayHit* hits, std::uint32_t count)
            {
                for (std::uint32_t i = 0; i < count; ++i)
                    Consider(hits[i]);
                return true;
            }
            virtual void FinalizeQuery() {}
            virtual ~RayBuffer() = default;

            void Consider(const RayHit& hit)
            {
                // The big volumes the ray starts inside report themselves at its start.
                if (hit.distance <= 0.05f || !hit.shape)
                    return;
                if (column && (std::abs(hit.position[0] - x) > 1.0f || std::abs(hit.position[2] - z) > 1.0f))
                    return;
                alignas(16) std::uint32_t data[4] = {};
                const auto* filterData =
                    Call<const std::uint32_t*>(reinterpret_cast<std::uintptr_t>(hit.shape), ShapeQueryFilterCall, static_cast<std::uint32_t*>(data));
                if (filterData)
                    surfaces.push_back({hit.position[1], !(filterData[3] & VolumeFlag), filterData[3], hit.shape, hit.distance});
            }

            RayHit block;
            bool hasBlock = false;
            RayHit* touches = nullptr;
            std::uint32_t maxTouches = 0;
            std::uint32_t touchCount = 0;

            // Past PhysX's view of the class.
            bool column = false;
            float x = 0;
            float z = 0;
            std::vector<Surface> surfaces;
        };

        // PxQueryFilterData: no shape filtering. PxQueryFlag: static, dynamic, and no block so every hit is a touch.
        constexpr std::uint16_t QueryStatic = 1;
        constexpr std::uint16_t QueryDynamic = 2;
        constexpr std::uint16_t QueryNoBlock = 0x20;
        constexpr std::uint32_t MaxTouches = 64;
        // The client is PhysX's owner id, 0 for the only one the game has. It has to be set: PhysX looks that client's
        // settings up by it.
        struct QueryFilter
        {
            std::uint32_t data[4] = {};
            std::uint16_t flags = QueryStatic;
            std::uint8_t client = 0;
        };

        // PxHitFlags has its own copy constructor, so MSVC passes it by pointer.
        using RaycastFn = bool(__fastcall*)(std::uintptr_t scene, const float* origin, const float* direction, float distance,
            RayBuffer* hits, const std::uint16_t* hitFlags, const QueryFilter* filter, void* filterCallback, const void* cache);

        // A fault inside the query must not skip the unlock that follows, or the next physics write waits forever.
        bool GuardedRaycast(RaycastFn raycast, std::uintptr_t scene, const float* origin, const float* direction, float distance,
            RayBuffer* hits, const std::uint16_t* hitFlags, const QueryFilter* filter, unsigned long& fault)
        {
            __try
            {
                return raycast(scene, origin, direction, distance, hits, hitFlags, filter, nullptr, nullptr);
            }
            __except (fault = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }
    }

    namespace
    {
        std::uintptr_t Scene()
        {
            static const std::uintptr_t* const sceneGlobal = [] {
                const auto at = Need("physics scene", ScenePattern, "Teleport To Place and Teleport To Objective find no ground");
                return at ? reinterpret_cast<const std::uintptr_t*>(xt::scan::Rip(at, 3, 8)) : nullptr;
            }();
            return sceneGlobal ? *sceneGlobal : 0;
        }
    }

    void Install()
    {
        Scene();
    }

    float* Position()
    {
        const auto entity = player::Entity();
        return entity ? &Field<float>(entity, entities::Position) : nullptr;
    }

    bool Teleport(const float* position)
    {
        const auto entity = player::Entity();
        if (!entity)
            return false;
        // The game reads the matrix with aligned loads.
        alignas(16) float matrix[16];
        std::memcpy(matrix, &Field<float>(entity, entities::Matrix), sizeof(matrix));
        matrix[12] = position[0];
        matrix[13] = position[1];
        matrix[14] = position[2];
        Call<void>(entity, SetXformCall, static_cast<const float*>(matrix), std::uint32_t{1});
        xt::log::Info("travel: teleport to {:.2f} {:.2f} {:.2f}", position[0], position[1], position[2]);
        return true;
    }

    bool Hold(const float* position)
    {
        // The parts of set_xform that move the player, without the rest of it, which turns the camera back to the
        // body's facing every time.
        const auto entity = player::Entity();
        const auto movement = entity ? Field<std::uintptr_t>(entity, EntityMovement) : 0;
        const auto controller = movement ? Field<std::uintptr_t>(movement, MovementController) : 0;
        if (!controller)
            return false;
        alignas(16) float at[4] = {position[0], position[1], position[2], 1.0f};
        Call<void>(controller, ControllerSetPositionCall, static_cast<const float*>(at));
        std::memcpy(&Field<float>(movement, MovementPosition), at, 3 * sizeof(float));
        std::memcpy(&Field<float>(entity, entities::Position), at, 3 * sizeof(float));
        std::memcpy(&Field<float>(entity, EntityPendingPosition), at, 3 * sizeof(float));
        // How fast it was moving, falls included.
        std::memset(&Field<std::uint8_t>(entity, EntityVelocity), 0, EntityVelocitySize);
        return true;
    }

    namespace
    {
        // Fills the buffer with everything along a ray. False when the query faulted. The physics step runs on other
        // threads, and a query that lands in the middle of it faults or comes back empty.
        bool Cast(const float* origin, const float* direction, float length, std::uint16_t kinds, RayBuffer& hits)
        {
            const auto scene = Scene();
            if (!scene)
                return false;
            // Every hit along the ray as a touch, not just the first: the whole area sits inside a big volume the ray
            // starts in.
            QueryFilter filter;
            filter.flags = kinds | QueryNoBlock;
            // Position, normal and distance.
            const std::uint16_t hitFlags = 1 | 2 | 4;
            RayHit touches[MaxTouches];
            hits.touches = touches;
            hits.maxTouches = MaxTouches;
            const auto raycast = *reinterpret_cast<const RaycastFn*>(Field<std::uintptr_t>(scene, 0) + SceneRaycast);
            Call<void>(scene, SceneLockRead, static_cast<const char*>(nullptr), std::uint32_t{0});
            unsigned long fault = 0;
            const bool answered = GuardedRaycast(raycast, scene, origin, direction, length, &hits, &hitFlags, &filter, fault);
            Call<void>(scene, SceneUnlockRead);
            if (!answered && fault)
                return false;
            // What's left in the buffer after the last batch.
            for (std::uint32_t i = 0; i < std::min(hits.touchCount, MaxTouches); ++i)
                hits.Consider(touches[i]);
            hits.touches = nullptr;
            return true;
        }

        // How high and how low a vertical ray goes.
        struct Heights
        {
            float top;
            float bottom;
        };

        // The level's own height range with room to spare, or nothing on a level without one.
        std::optional<Heights> LevelHeights()
        {
            const float* bounds = map::Bounds();
            if (!bounds)
                return std::nullopt;
            return Heights{bounds[4] + 50.0f, bounds[1] - 100.0f};
        }

        // Every surface on the vertical line through x z, as a ray going down or up meets them, or nothing when the query
        // faulted. Down finds the tops of things and up their undersides.
        std::optional<std::vector<Surface>> SurfacesAt(float x, float z, bool down, std::uint16_t kinds, const Heights& heights)
        {
            const float origin[3] = {x, down ? heights.top : heights.bottom, z};
            const float direction[3] = {0.0f, down ? -1.0f : 1.0f, 0.0f};
            RayBuffer hits(x, z);
            if (!Cast(origin, direction, heights.top - heights.bottom, kinds, hits))
                return std::nullopt;
            std::sort(hits.surfaces.begin(), hits.surfaces.end(), [](const Surface& a, const Surface& b) { return a.y > b.y; });
            return std::move(hits.surfaces);
        }

        // The tops and the undersides of everything static on the vertical line through x z, highest first.
        struct Column
        {
            std::vector<Surface> tops;
            std::vector<Surface> undersides;
        };

        std::optional<Column> ColumnAt(float x, float z, std::optional<Heights> heights = LevelHeights())
        {
            if (!heights)
                return std::nullopt;
            // Static shapes only: moving ones include the player's own body, and they're what the physics step is busy
            // changing.
            auto tops = SurfacesAt(x, z, true, QueryStatic, *heights);
            auto undersides = tops ? SurfacesAt(x, z, false, QueryStatic, *heights) : std::nullopt;
            if (!tops || !undersides)
                return std::nullopt;
            return Column{std::move(*tops), std::move(*undersides)};
        }

        // The player's body, with some slack: this far around and this high. A step up to StepHeight is walked over.
        constexpr float BodyRadius = 0.45f;
        constexpr float BodyHeight = 1.9f;
        constexpr float StepHeight = 0.4f;

        bool BlocksPlayer(const Surface& surface)
        {
            return surface.solid || (surface.group & GroupMask) == PlayerGroup;
        }

        // Whether something would be in the body's way on this line, standing at `floor`.
        bool Blocked(const Column& column, float floor, float step)
        {
            const float knee = floor + step, head = floor + BodyHeight;
            for (const auto& top : column.tops)
            {
                if (!BlocksPlayer(top) || top.y <= knee)
                    continue;
                if (top.y < head)
                    return true;
                // A top above the head is a roof over you, unless it's a volume that reaches down past the head: then
                // you'd be inside it. Only volumes are closed boxes, so only they are asked for an underside.
                if (top.solid)
                    continue;
                const auto under = std::find_if(column.undersides.begin(), column.undersides.end(),
                    [&](const Surface& each) { return each.shape == top.shape && each.y < top.y; });
                if (under != column.undersides.end() && under->y < head)
                    return true;
            }
            return false;
        }

        std::string Described(const std::vector<Surface>& surfaces)
        {
            std::string text;
            for (const auto& each : surfaces)
                text += std::format(" {:.2f}{}{:x}", each.y, each.solid ? "s" : "n", each.group);
            return text;
        }
    }

    std::optional<Landing> LandingNear(float x, float z)
    {
        const auto under = ColumnAt(x, z);
        if (!under || std::none_of(under->tops.begin(), under->tops.end(), [](const Surface& each) { return each.solid; }))
            return std::nullopt;

        // The highest surface with room to stand wins, so a roof beats the floor under it. The spot on the mark first,
        // then rings around it, as far as it takes to get off water. A surface is no good when something would be in
        // the body's way there, which is how you end up wedged in a roof or inside an invisible wall.
        constexpr float Rings[] = {0.0f, 1.5f, 3.0f, 5.0f, 8.0f, 12.0f, 18.0f, 26.0f, 36.0f};
        constexpr int Sides = 8;
        constexpr float FullTurn = 6.2831853f;
        for (const float ring : Rings)
        {
            const int directions = ring <= 0 ? 1 : ring < 10 ? 8 : 16;
            for (int direction = 0; direction < directions; ++direction)
            {
                const float angle = FullTurn * direction / directions;
                const float spotX = x + ring * std::cos(angle), spotZ = z + ring * std::sin(angle);
                const auto spot = ring > 0 ? ColumnAt(spotX, spotZ) : under;
                if (!spot)
                    return std::nullopt;
                std::optional<std::vector<Column>> around;
                for (const auto& floor : spot->tops)
                {
                    // Highest first, so once the water's floor comes up, everything left is under water.
                    if ((floor.group & GroupMask) == WaterGroup)
                        break;
                    if (!floor.solid || Blocked(*spot, floor.y, 0.1f))
                        continue;
                    // The lines around the body, asked for once a floor on the middle one looks free.
                    if (!around)
                    {
                        around.emplace();
                        for (int side = 0; side < Sides; ++side)
                        {
                            const float turn = FullTurn * side / Sides;
                            auto beside = ColumnAt(spotX + BodyRadius * std::cos(turn), spotZ + BodyRadius * std::sin(turn));
                            if (!beside)
                                return std::nullopt;
                            around->push_back(std::move(*beside));
                        }
                    }
                    if (std::any_of(around->begin(), around->end(), [&](const Column& beside) { return Blocked(beside, floor.y, StepHeight); }))
                        continue;
                    xt::log::Info("travel: landing for {:.1f} {:.1f} is {:.1f} {:.2f} {:.1f}, {:.1f} m off", x, z, spotX, floor.y, spotZ, ring);
                    xt::log::Info("travel: tops on the mark:{}", Described(under->tops));
                    xt::log::Info("travel: undersides on the mark:{}", Described(under->undersides));
                    if (ring > 0)
                    {
                        xt::log::Info("travel: tops at the landing:{}", Described(spot->tops));
                        xt::log::Info("travel: undersides at the landing:{}", Described(spot->undersides));
                    }
                    return Landing{spotX, floor.y, spotZ};
                }
            }
        }
        // Nowhere with room. The top surface on the mark is still better than not going.
        const auto top = std::find_if(under->tops.begin(), under->tops.end(), [](const Surface& each) { return each.solid; });
        xt::log::Warn("travel: no room to stand near {:.1f} {:.1f}, using the top surface at {:.2f}", x, z, top->y);
        xt::log::Info("travel: tops on the mark:{}", Described(under->tops));
        xt::log::Info("travel: undersides on the mark:{}", Described(under->undersides));
        return Landing{x, top->y, z};
    }

    std::optional<Landing> LandingAhead(const float* forward, float reach)
    {
        // Eye height, how far to stop short of a wall, and how far down the ground may be.
        constexpr float Eyes = 1.6f, Short = 0.7f, Drop = 60.0f;
        const float* here = Position();
        if (!here)
            return std::nullopt;
        const float eyes[3] = {here[0], here[1] + Eyes, here[2]};
        RayBuffer ahead;
        if (!Cast(eyes, forward, reach, QueryStatic, ahead))
            return std::nullopt;
        // An invisible wall stops you too, as past it is where you aren't meant to be.
        const Surface* first = nullptr;
        for (const auto& each : ahead.surfaces)
            if (BlocksPlayer(each) && (!first || each.distance < first->distance))
                first = &each;
        if (!first)
            return std::nullopt;
        const float along = std::max(first->distance - Short, 0.0f);
        const float x = eyes[0] + forward[0] * along, y = eyes[1] + forward[1] * along, z = eyes[2] + forward[2] * along;
        // Only the ground under the spot itself, so looking into a room doesn't end on its roof.
        const auto under = ColumnAt(x, z, Heights{y + BodyHeight, y - Drop});
        if (!under)
            return std::nullopt;
        for (const auto& floor : under->tops)
        {
            if (!floor.solid || floor.y > y + StepHeight)
                continue;
            if (Blocked(*under, floor.y, StepHeight))
                return std::nullopt;
            return Landing{x, floor.y, z};
        }
        return std::nullopt;
    }
}
