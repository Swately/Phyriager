// framework/architecture/include/phyriad/architecture/HolonHandle.hpp
// Core architecture-pillar atom types: the small POD enums + structs the
// rest of the holon machinery is built on top of.
//
// Lives in a dedicated header (separate from HolonContext.hpp) so that
// `Substrate.hpp` — the lowest-layer pillar header — can include these
// atoms without pulling in `HolonContext.hpp`'s transitive chain of
// `Blackboard.hpp` / `Publisher.hpp` / etc. (which themselves reference
// `Substrate`, producing a circular include).
//
// What lives here:
//   * `HolonId` + `kInvalidHolonId`
//   * `Role`       enum (legacy + HMAS taxonomy; see HolonContext.hpp comment)
//   * `TickResult` enum
//   * `Task`       POD (per-tick descriptor)
//   * `HolonIdRange`
//   * `detail::TickAdapterFn` / `detail::DestroyAdapterFn` aliases
//   * `HolonHandle`
//
// What stays in HolonContext.hpp:
//   * `HolonContext<Logic>` (the per-tick handle templated on Logic).
//
// Dogma compliance:
//   1. Zero alloc:           ✓ — all types are PODs / refs.
//   5. Static polymorphism:  ✓ — no virtual, no type erasure here.
//   9. Captureless funptrs:  ✓ — the adapter aliases name function-pointer
//                                types; consumers (Holarchy slots,
//                                infrastructure-holon registry) instantiate
//                                them with free function templates.
//
#pragma once

#include <cstddef>
#include <cstdint>

namespace phyriad::architecture {

// ── HolonId ──────────────────────────────────────────────────────────────
// 32-bit identifier assigned monotonically by the Holarchy starting from 1.
// 0 reserved for "invalid / no parent" (root holon's parent_id).
using HolonId = std::uint32_t;
inline constexpr HolonId kInvalidHolonId = 0u;

// ── Role (L5 — HMAS taxonomy + legacy v0 values) ────────────────────────
// Two value ranges in one enum, kept stable for ABI continuity:
//
//   0–3  legacy v0 values shipped before L5's emerge() landed. Holarchy::
//        sweep dispatches with Role::Default for backward-compat tick paths;
//        existing consumers (workspace_events_holon tests, vitals tests)
//        still reference these names.
//
//   1, 4–6  HMAS taxonomy per HOLON_INTERFACE_DESIGN §6 / ARCHITECTURE_IMPL_
//        STRATEGIES §7. `emerge()` returns one of these four roles. Leader
//        keeps value 1 so legacy Leader-using code agrees with HMAS Leader.
//        Autonomous / Cooperator / Delegator are new (4 / 5 / 6).
//
// The two ranges intentionally overlap on Leader=1 — legacy Leader IS the
// HMAS Leader. The other legacy values (Default, Worker, Observer) are
// orthogonal to HMAS and remain available for non-L5 consumers; a future
// migration may collapse them, but doing so is its own pillar work.
enum class Role : std::uint8_t {
    // Legacy v0 (pre-L5)
    Default  = 0,
    Worker   = 2,
    Observer = 3,

    // HMAS taxonomy (returned by L5 emerge() — see Emerge.hpp)
    Leader     = 1,   // (same value as legacy Leader — intentional alignment)
    Autonomous = 4,   // handle task locally, no coordination needed
    Cooperator = 5,   // work laterally with peers under shared parent
    Delegator  = 6,   // assign work to a subset of children
};

// ── TickResult ───────────────────────────────────────────────────────────
// One-byte return slot. Phase III may use InProgress to signal async work;
// v0 always returns Done and the sweep treats both identically.
enum class TickResult : std::uint8_t {
    Done       = 0,
    InProgress = 1,
};

// ── Task POD (per-tick handoff from sweep to Logic) ──────────────────────
// v0 carries no Task payload; the struct exists so L4's sweep can pass
// `current_task()` through to Logic without an ABI break.
struct Task {
    std::uint32_t kind  = 0;
    std::uint32_t flags = 0;
    std::uint64_t arg0  = 0;
    std::uint64_t arg1  = 0;
};
static_assert(sizeof(Task) == 24, "Task POD layout drift");

// ── HolonIdRange — read-only iteration over a child-id span ─────────────
// v0 always returns an empty range (no Holarchy yet). L4 populates with a
// pointer + length into the holarchy's child-id table; iteration order is
// insertion order.
class HolonIdRange {
public:
    HolonIdRange() noexcept = default;
    HolonIdRange(const HolonId* data, std::size_t count) noexcept
        : data_(data), count_(count) {}

    [[nodiscard]] const HolonId* begin() const noexcept { return data_; }
    [[nodiscard]] const HolonId* end()   const noexcept { return data_ + count_; }
    [[nodiscard]] std::size_t    size()  const noexcept { return count_; }
    [[nodiscard]] bool           empty() const noexcept { return count_ == 0u; }

private:
    const HolonId* data_  = nullptr;
    std::size_t    count_ = 0u;
};

// ── Adapter signatures (used by L4 Holarchy slots + L5 HolonHandle) ─────
// Captureless function-pointer aliases for the type-erased tick/destroy
// dispatch (dogma 9). Defined here so that `HolonHandle` (below) and
// `Substrate::register_infrastructure_holon` (§7.6 boot-time primitive)
// can both name them. The actual function-template specialisations
// (`tick_adapter_for<Logic>`, `destroy_adapter_for<Logic>`) live in
// detail/HolarchyDetail.hpp — where Holon<Logic> is complete.
namespace detail {
using TickAdapterFn    = void (*)(void*, const Task&, Role, std::uint64_t,
                                  TickResult*) noexcept;
using DestroyAdapterFn = void (*)(void*) noexcept;
} // namespace detail

// ── HolonHandle — type-erased handle to a registered Holon<Logic> ────────
// Returned by `Substrate::register_infrastructure_holon` and
// `Substrate::lookup_infrastructure` (per ARCHITECTURE_IMPLEMENTATION_
// STRATEGIES §7.6 — boot-time infrastructure-holon registration).
//
// The handle is small (3 pointers / 24 B on x86_64); it carries enough
// type erasure to invoke `tick` on the underlying holon without the caller
// needing Logic at compile time. A caller that *does* know Logic can
// `static_cast<Holon<Logic>*>(handle.holon_ptr)` to access the typed body.
//
// HolonHandle does NOT own the underlying storage. The owning party is the
// `Substrate`'s infrastructure-holon registry (which heap-allocates the
// Holon body at registration time and tears it down at process exit).
struct HolonHandle {
    void*                    holon_ptr        = nullptr;
    detail::TickAdapterFn    tick_adapter     = nullptr;
    detail::DestroyAdapterFn destroy_adapter  = nullptr;

    [[nodiscard]] bool valid() const noexcept { return holon_ptr != nullptr; }

    // Tick the underlying holon once. Safe to call on an invalid handle
    // (returns TickResult::Done without doing anything). Used by
    // substrate-level sweep passes (`Substrate::sweep_infrastructure`)
    // and by consumers that prefer "lookup and tick directly" over
    // routing through sweep.
    TickResult tick(const Task&   task,
                    Role          role,
                    std::uint64_t sweep_index) const noexcept {
        TickResult r = TickResult::Done;
        if (tick_adapter && holon_ptr) {
            tick_adapter(holon_ptr, task, role, sweep_index, &r);
        }
        return r;
    }
};

} // namespace phyriad::architecture
// Made with my soul - Swately <3
