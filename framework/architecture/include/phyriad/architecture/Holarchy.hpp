// framework/architecture/include/phyriad/architecture/Holarchy.hpp
// L4 (P4) + §11 (arc 14) — `Holarchy<Root, MaxHolons>`: the fractal-star
// composition container that owns all `Holon<Logic>` instances, schedules
// deterministic post-order-DFS sweeps, and provides parent/child navigation.
// Fourth-most-consequential template in Phyriad per HOLARCHY_DESIGN §1.
//
// Public surface (see HOLARCHY_DESIGN §5.1):
//
//   template <HolonLogic Root, size_t MaxHolons = 256>
//   class alignas(kDestructivePad) Holarchy {
//     static expected<Holarchy, Error> create(Substrate&, HolonConfig, Root,
//                                             arena_bytes, enable_timing=false);
//     expected<HolonId, Error>  add_child<Logic>(parent_id, HolonConfig, Logic);
//     HolonId       root()             const noexcept;
//     HolonId       parent_of(id)      const noexcept;
//     uint8_t       depth_of(id)       const noexcept;
//     HolonIdRange  children_of(id)    const noexcept;
//     size_t        holon_count()      const noexcept;
//     bool          is_valid(id)       const noexcept;
//     Holon<Logic>* get_holon<Logic>(id)     noexcept;   // debug: tag-checks in debug
//     void          sweep(const Task&)       noexcept;
//     uint64_t      sweep_index()      const noexcept;
//     bool          timing_enabled()   const noexcept;   // §11
//     size_t        arena_used()       const noexcept;
//     size_t        arena_total()      const noexcept;
//   };
//
// §11 — HolonTiming publication:
//   Pass `enable_timing = true` to `create()`. The Holarchy will:
//     1. Open/create a Category<HolonTiming, 256> named "holon_timings" in the
//        supplied Substrate.
//     2. On each sweep(), measure RDTSC around every Logic's tick() call and
//        publish a HolonTiming fact keyed by holon_id.
//     3. Store EWMA state (mean_tick_ns, α=0.1) in the SlotEntry — zero-alloc.
//   Danzig (Area D3) reads the Category snapshot once per frame (§11.4).
//   Cost: ≤ 500 ns/put × N holons per sweep; ≈ 0.03 % CPU at 60 Hz for 10
//   holons (per DANZIG_DESIGN §11.1 analysis).
//   Default is OFF to keep existing tests unaffected.
//
// Capacities (HOLARCHY_DESIGN §4):
//   kMaxHolarchyDepth    = 8   — maximum nesting depth
//   kMaxChildrenPerHolon = 64  — maximum children per parent node
//   Default MaxHolons    = 256 — slot-table capacity (HolonId = slot index)
//   Default arena_bytes  = 1 MiB — holon body storage (bump-allocated)
//
// Dogma compliance matrix (HOLARCHY_DESIGN §3.0):
//   1. Zero alloc in steady state:    ✓ — sweep() allocates nothing; arena is
//                                        pre-allocated at create() time.
//   2. POD types for cross-boundary:  ✓ — L4 doesn't cross boundaries itself.
//   3. alignas(128) on multi-thread:  ✓ — Holarchy is alignas(kDestructivePad);
//                                        slot table is alignas(128).
//   4. Lock-free atomics over mutex:  ✓ — v0 is single-threaded; no atomics.
//   5. Static polymorphism, no virt:  ✓ — captureless function-pointer adapters
//                                        (detail::tick_adapter_for<Logic>).
//   6. noexcept on hot path:          ✓ — sweep() + navigation noexcept;
//                                        only add_child() returns expected.
//   7. [[nodiscard]] on error calls:  ✓ — add_child + create are [[nodiscard]].
//   8. HAL discipline:                ✓ — no std::memory_order_* in L4.
//   9. Captureless funptrs:           ✓ — adapters are free function templates.
//  10. Address-stable:                ✓ — arena/slot table never relocate.
//  11. Bridges on consumer side:      ✓ — includes only L1/L2/L3 arch + hal + schema.
//  12. Schema-hash gating:            ✓ — inherited from channels at L2a/b/c.
//  13. Documentation discipline:      ✓ — this header + HOLARCHY_DESIGN.md.
//
#pragma once

#include <phyriad/architecture/Emerge.hpp>
#include <phyriad/architecture/Holon.hpp>
#include <phyriad/architecture/HolonContext.hpp>
#include <phyriad/architecture/HolonTiming.hpp>   // §11 POD
#include <phyriad/architecture/Substrate.hpp>
#include <phyriad/architecture/detail/HolarchyDetail.hpp>
#include <phyriad/hal/Cacheline.hpp>
#include <phyriad/schema/Error.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <new>
#include <type_traits>

namespace phyriad::architecture {

// ── Constants ────────────────────────────────────────────────────────────────
inline constexpr std::size_t kMaxHolarchyDepth    = 8;
inline constexpr std::size_t kMaxChildrenPerHolon = 64;

// ── Holarchy<Root, MaxHolons> ─────────────────────────────────────────────────
template <HolonLogic Root, std::size_t MaxHolons = 256>
class alignas(hal::kDestructivePad) Holarchy {
public:
    static_assert(MaxHolons >= 2, "MaxHolons must be at least 2 (slot 0 reserved + root)");
    static_assert(MaxHolons <= 65535, "MaxHolons must fit in uint16_t for children_offset");

    // ── Construction ─────────────────────────────────────────────────────────
    // Factory. Returns a move-constructed Holarchy on success. Constructs the
    // root Holon (slot 1) and wires its channels. Caller provides arena_bytes
    // to size the holon body storage. Default 1 MiB is sufficient for 256
    // Logics averaging ≤ 4 KiB each.
    //
    // §11 — enable_timing (default false):
    //   When true, opens/creates a Category<HolonTiming, 256> named
    //   "holon_timings" in the supplied substrate. Each sweep() then measures
    //   RDTSC around every tick() call and publishes a HolonTiming fact. EWMA
    //   state lives in the SlotEntry (zero-alloc). Default OFF so existing
    //   tests are unaffected.
    [[nodiscard]] static std::expected<Holarchy, phyriad::Error>
    create(Substrate&         substrate,
           const HolonConfig& root_cfg,
           Root               root_logic,
           std::size_t        arena_bytes   = 1u << 20,
           bool               enable_timing = false) noexcept(std::is_nothrow_move_constructible_v<Root>)
    {
        Holarchy h;
        h.substrate_    = &substrate;
        h.arena_bytes_  = arena_bytes;

        h.arena_.reset(new (std::nothrow) std::byte[arena_bytes]);
        if (!h.arena_) {
            return std::unexpected(phyriad::Error{ErrorCode::ResourceExhausted, 0, 0});
        }

        // Slot 0: reserved (kInvalidHolonId).
        // Slot 1: root.
        const HolonId root_id = 1u;
        h.next_id_ = root_id + 1u;

        // Allocate root in arena.
        const std::size_t holon_bytes = arena_aligned_size<Root>();
        if (holon_bytes > arena_bytes) {
            return std::unexpected(phyriad::Error{ErrorCode::ResourceExhausted, 0, 0});
        }
        void* storage = h.arena_.get();
        h.arena_cursor_ = holon_bytes;

        // In-place construct.
        auto* root_holon = ::new (storage) Holon<Root>(
            root_id, kInvalidHolonId, std::uint8_t{0}, std::move(root_logic));

        // Wire channels.
        if (!root_holon->wire_publishers(root_cfg) ||
            !root_holon->wire_subscribers(root_cfg) ||
            !root_holon->wire_blackboards(substrate, root_cfg)) {
            root_holon->~Holon<Root>();
            return std::unexpected(phyriad::Error{ErrorCode::Unavailable, 0, 0});
        }

        // Populate slot 1.
        auto& slot              = h.slots_[root_id];
        slot.id                 = root_id;
        slot.parent_id          = kInvalidHolonId;
        slot.depth              = 0;
        slot.flags              = 0;
        slot.logic_size         = static_cast<std::uint16_t>(sizeof(Root));
        slot.children_count     = 0;
        slot.children_offset    = static_cast<std::uint16_t>(root_id * kMaxChildrenPerHolon);
        slot.holon_ptr          = storage;
        slot.tick_adapter       = &detail::tick_adapter_for<Root>;
        slot.destroy_adapter    = &detail::destroy_adapter_for<Root>;

        // §11 — timing wiring (opt-in; default OFF).
        if (enable_timing) {
            // Heap-allocate Category so the pointer stays valid after Holarchy move.
            auto cat_r = Category<HolonTiming, 256>::create_or_open(
                substrate, "holon_timings");
            if (!cat_r) {
                // Holarchy destructor will clean up root holon via destroy_adapter.
                return std::unexpected(phyriad::Error{ErrorCode::Unavailable, 0, 0});
            }
            h.timing_category_.reset(
                new (std::nothrow) Category<HolonTiming, 256>(std::move(*cat_r)));
            if (!h.timing_category_) {
                return std::unexpected(phyriad::Error{ErrorCode::ResourceExhausted, 0, 0});
            }
            h.timing_enabled_           = true;
            slot.timed_tick_adapter     = &detail::tick_timed_adapter_for<Root>;
            slot.timing_category        = h.timing_category_.get();
        }

        return h;
    }

    // Move-only. Address-stable holons mean we can't copy, but we must be
    // movable so the expected<Holarchy, Error> factory pattern works.
    Holarchy(Holarchy&&) noexcept            = default;
    Holarchy& operator=(Holarchy&&) noexcept = default;
    Holarchy(const Holarchy&)                = delete;
    Holarchy& operator=(const Holarchy&)     = delete;

    ~Holarchy() {
        if (!arena_) return;
        // Destroy in reverse insertion order (latest constructed first) so
        // children are destroyed before their parents.
        for (HolonId id = next_id_ - 1u; id >= 1u; --id) {
            auto& slot = slots_[id];
            if (slot.holon_ptr && slot.destroy_adapter) {
                slot.destroy_adapter(slot.holon_ptr);
                slot.holon_ptr = nullptr;
            }
        }
    }

    // ── Adders ───────────────────────────────────────────────────────────────
    // Constructs a new Holon<Logic> as a child of parent_id, wires channels
    // from cfg, and returns the assigned HolonId.  O(1) construction.
    // Returns ResourceExhausted if slot-table / arena / depth / children-count
    // limits are exceeded. Returns Unavailable if channel wiring fails.
    template <HolonLogic Logic>
    [[nodiscard]] std::expected<HolonId, phyriad::Error>
    add_child(HolonId            parent_id,
              const HolonConfig& cfg,
              Logic              logic) noexcept(std::is_nothrow_move_constructible_v<Logic>)
    {
        using E = phyriad::Error;
        using EC = ErrorCode;

        // Validate parent.
        if (parent_id == kInvalidHolonId || parent_id >= next_id_) {
            return std::unexpected(E{EC::InvalidArgument, 0, 0});
        }
        auto& parent_slot = slots_[parent_id];
        if (parent_slot.id == kInvalidHolonId) {
            return std::unexpected(E{EC::InvalidArgument, 0, 0});
        }

        // Bound checks.
        const HolonId child_id = next_id_;
        if (child_id >= static_cast<HolonId>(MaxHolons)) {
            return std::unexpected(E{EC::ResourceExhausted, 0, 0});
        }
        const std::size_t holon_bytes = arena_aligned_size<Logic>();
        if (arena_cursor_ + holon_bytes > arena_bytes_) {
            return std::unexpected(E{EC::ResourceExhausted, 0, 0});
        }
        const std::uint8_t depth = static_cast<std::uint8_t>(parent_slot.depth + 1u);
        if (depth >= kMaxHolarchyDepth) {
            return std::unexpected(E{EC::ResourceExhausted, 0, 0});
        }
        if (parent_slot.children_count >= kMaxChildrenPerHolon) {
            return std::unexpected(E{EC::ResourceExhausted, 0, 0});
        }

        // Allocate from arena (bump allocator).
        void* storage = arena_.get() + arena_cursor_;
        arena_cursor_ += holon_bytes;

        // In-place construct.
        auto* holon = ::new (storage) Holon<Logic>(
            child_id, parent_id, depth, std::move(logic));

        // Wire channels. On failure: roll back.
        if (!holon->wire_publishers(cfg) ||
            !holon->wire_subscribers(cfg) ||
            !holon->wire_blackboards(*substrate_, cfg)) {
            holon->~Holon<Logic>();
            arena_cursor_ -= holon_bytes;
            return std::unexpected(E{EC::Unavailable, 0, 0});
        }

        // Populate slot.
        auto& slot              = slots_[child_id];
        slot.id                 = child_id;
        slot.parent_id          = parent_id;
        slot.depth              = depth;
        slot.flags              = 0;
        slot.logic_size         = static_cast<std::uint16_t>(sizeof(Logic));
        slot.children_count     = 0;
        slot.children_offset    = static_cast<std::uint16_t>(child_id * kMaxChildrenPerHolon);
        slot.holon_ptr          = storage;
        slot.tick_adapter       = &detail::tick_adapter_for<Logic>;
        slot.destroy_adapter    = &detail::destroy_adapter_for<Logic>;

        // §11 — propagate timing wiring to new child slots.
        if (timing_enabled_) {
            slot.timed_tick_adapter = &detail::tick_timed_adapter_for<Logic>;
            slot.timing_category    = timing_category_.get();
        }

        // Register as child of parent.
        const std::size_t parent_children_base =
            static_cast<std::size_t>(parent_slot.children_offset);
        children_storage_[parent_children_base + parent_slot.children_count] = child_id;
        ++parent_slot.children_count;

        ++next_id_;
        return child_id;
    }

    // ── Navigation ───────────────────────────────────────────────────────────
    [[nodiscard]] HolonId root() const noexcept { return 1u; }

    [[nodiscard]] HolonId parent_of(HolonId id) const noexcept {
        if (!is_valid(id)) return kInvalidHolonId;
        return slots_[id].parent_id;
    }

    [[nodiscard]] std::uint8_t depth_of(HolonId id) const noexcept {
        if (!is_valid(id)) return 0u;
        return slots_[id].depth;
    }

    [[nodiscard]] HolonIdRange children_of(HolonId parent) const noexcept {
        if (!is_valid(parent)) return {};
        const auto& slot = slots_[parent];
        if (slot.children_count == 0) return {};
        const HolonId* base = children_storage_.data() + slot.children_offset;
        return HolonIdRange{base, slot.children_count};
    }

    [[nodiscard]] std::size_t holon_count() const noexcept {
        return static_cast<std::size_t>(next_id_ - 1u);  // next_id starts at 2 after root
    }

    [[nodiscard]] bool is_valid(HolonId id) const noexcept {
        return id != kInvalidHolonId
            && id < next_id_
            && slots_[id].id != kInvalidHolonId;
    }

    // Typed lookup. In debug builds: validates the slot's tick_adapter matches
    // the expected Logic type (different Logic types → different specialisations).
    // In release: direct cast with no check (caller must pass correct Logic).
    template <HolonLogic Logic>
    [[nodiscard]] Holon<Logic>* get_holon(HolonId id) noexcept {
        if (!is_valid(id)) return nullptr;
        auto& slot = slots_[id];
#ifndef NDEBUG
        if (slot.tick_adapter != &detail::tick_adapter_for<Logic>) return nullptr;
#endif
        return static_cast<Holon<Logic>*>(slot.holon_ptr);
    }

    template <HolonLogic Logic>
    [[nodiscard]] const Holon<Logic>* get_holon(HolonId id) const noexcept {
        if (!is_valid(id)) return nullptr;
        const auto& slot = slots_[id];
#ifndef NDEBUG
        if (slot.tick_adapter != &detail::tick_adapter_for<Logic>) return nullptr;
#endif
        return static_cast<const Holon<Logic>*>(slot.holon_ptr);
    }

    // ── Sweep ─────────────────────────────────────────────────────────────────
    // Iterative post-order DFS: children ticked before their parent (§3.4).
    // Pre-allocated sweep_stack_ — zero allocation per call.
    //
    // L5 v1 dispatch (arc 9 — 2026-05-28): per-holon Role is computed via
    // `emerge_default(task, props)` (Emerge.hpp) from the slot's structural
    // properties (depth, child_count, parent_id, sibling_count). The Role
    // returned is passed to `tick_adapter` so each Logic's
    // `ctx.current_role()` sees the HMAS-taxonomy assignment instead of the
    // legacy `Role::Default`. v0 -> v1 transition completed for
    // Holarchy::sweep. `Substrate::sweep_infrastructure` continues to
    // dispatch `Role::Default` (the §7.6 infrastructure-holon path is
    // orthogonal to holarchy structural-role assignment).
    //
    // Backward compatibility: every existing consumer Logic ignores
    // `ctx.current_role()` in its tick (verified by audit on arc 9), so the
    // dispatched-Role change is invisible to existing tests and production
    // code. Consumers can now opt into role-aware behaviour at any time
    // simply by branching on `ctx.current_role()` inside their tick.
    void sweep(const Task& task) noexcept {
        sweep_stack_.clear();
        sweep_stack_.push({root(), false});

        while (!sweep_stack_.empty()) {
            auto& top = sweep_stack_.back();
            if (!top.visited) {
                top.visited = true;
                // Push children in reverse insertion order so the leftmost child
                // is processed first (LIFO stack → correct left-to-right order).
                HolonIdRange kids = children_of(top.id);
                for (std::size_t i = kids.size(); i > 0u; --i) {
                    sweep_stack_.push({kids.begin()[i - 1u], false});
                }
            } else {
                // All children visited — now tick this node.
                auto& slot = slots_[top.id];

                // L5 v1 — derive structural HolonProps from slot info and let
                // emerge_default(task, props) pick the dispatched Role.
                const Role role = emerge_default(task, make_props_for(slot));

                TickResult result{};
                if (timing_enabled_) {
                    // §11: timed adapter takes slot_ptr (SlotEntry*) so it can
                    // access EWMA state + Category without extra indirection.
                    slot.timed_tick_adapter(static_cast<void*>(&slot),
                                            task, role, sweep_index_, &result);
                } else {
                    slot.tick_adapter(slot.holon_ptr, task, role,
                                      sweep_index_, &result);
                }
                (void)result;  // v0 treats Done and InProgress identically
                sweep_stack_.pop();
            }
        }
        ++sweep_index_;
    }

    [[nodiscard]] std::uint64_t sweep_index() const noexcept { return sweep_index_; }

    // ── §11 — Timing inspection ───────────────────────────────────────────────
    // True when the Holarchy was created with `enable_timing = true` and the
    // "holon_timings" Category is live. Danzig and tests can check this before
    // calling snapshot on the category.
    [[nodiscard]] bool timing_enabled() const noexcept { return timing_enabled_; }

    // ── Diagnostics ──────────────────────────────────────────────────────────
    [[nodiscard]] std::size_t arena_used()  const noexcept { return arena_cursor_; }
    [[nodiscard]] std::size_t arena_total() const noexcept { return arena_bytes_; }

private:
    // Default constructor for use inside create() only.
    Holarchy() noexcept = default;

    // Round up holon size to a multiple of kDestructivePad (128 B) for
    // alignment inside the arena (dogma 3: alignas on multi-thread structs).
    template <HolonLogic Logic>
    static constexpr std::size_t arena_aligned_size() noexcept {
        constexpr std::size_t sz = sizeof(Holon<Logic>);
        return (sz + (hal::kDestructivePad - 1u)) & ~(hal::kDestructivePad - 1u);
    }

    // L5 v1 helper — compose `HolonProps` for `emerge_default` from a slot.
    // sibling_count = number of children of this slot's parent, MINUS this
    // slot. For the root (parent_id == kInvalidHolonId) sibling_count is 0.
    // O(1) — every input is already on the slot or its parent's slot.
    [[nodiscard]] HolonProps make_props_for(const detail::SlotEntry& slot) const noexcept {
        HolonProps p{};
        p.depth        = static_cast<std::uint32_t>(slot.depth);
        p.child_count  = static_cast<std::uint32_t>(slot.children_count);
        p.parent_id    = slot.parent_id;
        if (slot.parent_id == kInvalidHolonId) {
            p.sibling_count = 0u;
        } else {
            const auto& parent_slot = slots_[slot.parent_id];
            p.sibling_count = parent_slot.children_count > 0u
                ? static_cast<std::uint32_t>(parent_slot.children_count - 1u)
                : 0u;
        }
        return p;
    }

    // ── State ────────────────────────────────────────────────────────────────
    // Slot table: fixed-size, aligned to 128 B. One cache line per holon.
    alignas(hal::kDestructivePad) std::array<detail::SlotEntry, MaxHolons> slots_{};

    // Flat children array: row per holon (kMaxChildrenPerHolon entries/row).
    std::array<HolonId, MaxHolons * kMaxChildrenPerHolon> children_storage_{};

    // Sweep stack: pre-allocated, zero alloc per sweep.
    detail::FixedSweepStack<MaxHolons> sweep_stack_{};

    // Holon body arena (heap, allocated once at create()).
    std::unique_ptr<std::byte[]> arena_;
    std::size_t arena_bytes_   = 0;
    std::size_t arena_cursor_  = 0;

    // Monotonically increasing ID counter: next_id_ == holon_count + 1
    // (slot 0 = invalid, slot 1 = root, 2… = children in add_child order).
    HolonId next_id_ = 1u;

    // Sweep counter (incremented after each full sweep).
    std::uint64_t sweep_index_ = 0u;

    // Borrowed reference to the substrate for blackboard wiring.
    Substrate* substrate_ = nullptr;

    // §11 — timing publication (opt-in; nullptr when disabled).
    // Heap-allocated so the raw pointer stored in SlotEntry::timing_category
    // remains valid after `Holarchy` is move-constructed (the unique_ptr
    // moves but the pointed-to object's address is stable — dogma 10).
    std::unique_ptr<Category<HolonTiming, 256>> timing_category_{nullptr};
    bool timing_enabled_ = false;
};

} // namespace phyriad::architecture
// Made with my soul - Swately <3
