// framework/architecture/include/phyriad/architecture/Holon.hpp
// L3 (P3) — `Holon<Logic>`: the uniform holon interface that wraps any
// `Logic` satisfying the `HolonLogic` concept. The second-most-consequential
// template in Phyriad (after `transport::Ring`) per HOLON_INTERFACE_DESIGN
// §1: every consumer of the architecture pillar (workspace_events_holon,
// danzig, future GPU/LLM holons) instantiates this template.
//
// Public surface (see HOLON_INTERFACE_DESIGN §5.3):
//
//   template <HolonLogic Logic>
//   class alignas(hal::kDestructivePad) Holon {
//       Holon(HolonId self, HolonId parent, uint8_t depth, Logic logic);
//       HolonId id() / parent_id() / depth();
//       TickResult tick_once(const Task& task, Role role, uint64_t sweep);
//       Logic& logic() / const Logic& logic();
//       // Channel wiring (called by Holarchy at add_child time; for v0
//       // callable by tests/early consumers directly):
//       bool wire_publishers(const HolonConfig&);
//       bool wire_subscribers(const HolonConfig&);
//       bool wire_blackboards(const Substrate&, const HolonConfig&);
//   };
//
// v0 status (per strategy A in SESSION_LOG arch-P3 row):
//   - Concept + typed channel storage + tick dispatch + address stability:
//     fully shipping.
//   - HolonContext::parent_id() / self_id() / current_role() / current_task():
//     fully functional.
//   - HolonContext::children_id_range(): returns empty until L4 lands.
//   - Wire helpers (wire_publishers/subscribers/blackboards): exposed
//     directly on Holon. L4 Holarchy will call them from add_child<Logic>.
//   - Pheromone channels are constructed in place (default-constructed) as
//     part of the tuple; PheromoneChannel has no named-attach surface.
//
// Dogma compliance matrix (HOLON_INTERFACE_DESIGN §3.0):
//   1. Zero alloc in steady state:    ✓ — Holon allocates exactly at
//                                        construction (Logic + tuples).
//                                        tick_once() allocates never.
//   2. POD types cross-boundary:      ✓ — channel payloads gated by
//                                        PodMessage<>; Logic state private.
//   3. alignas(128) on multi-thread:  ✓ — Holon is alignas(kDestructivePad).
//   4. Lock-free atomics over mutex:  ✓ — channels own all sync; Holon has
//                                        none.
//   5. Static polymorphism over virt: ✓ — template; Logic::tick non-virtual.
//   6. noexcept on hot path:          ✓ — tick_once + accessors noexcept;
//                                        HolonLogic requires noexcept tick.
//   7. [[nodiscard]] on error calls:  ✓ — wire_* return bool [[nodiscard]].
//   8. HAL discipline:                ✓ — no atomics here.
//   9. Captureless funptrs:           ✓ — no std::function anywhere.
//   10. Address-stable:               ✓ — non-movable, non-copyable.
//   11. Bridges on consumer side:     ✓ — Holon depends only on L2a/L2b/L2c
//                                        + schema + hal.
//   12. Schema-hash gating at attach: ✓ — inherited from channel APIs.
//   13. Documentation discipline:     ✓ — this header + HOLON_INTERFACE_DESIGN.
//
#pragma once

#include <phyriad/architecture/HolonContext.hpp>
#include <phyriad/architecture/Substrate.hpp>
#include <phyriad/architecture/TypeList.hpp>
#include <phyriad/architecture/detail/HolonDetail.hpp>
#include <phyriad/hal/Cacheline.hpp>
#include <phyriad/schema/PodMessage.hpp>

#include <array>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <tuple>
#include <type_traits>
#include <utility>

namespace phyriad::architecture {

// ── HolonConfig — channel wiring spec ────────────────────────────────────
// Passed to Holon::wire_* (or future Holarchy::add_child<Logic>). Each
// per-kind array is fixed-size; entries with empty `name` are skipped.
struct HolonConfig {
    static constexpr std::size_t kMaxChannelsPerKind = 8;

    struct ChannelSpec {
        char          name[64]   = {};
        std::uint32_t capacity   = 0;
        std::uint16_t window_ms  = 0;
        std::uint8_t  flags      = 0;
        std::uint8_t  reserved   = 0;

        [[nodiscard]] bool empty() const noexcept { return name[0] == '\0'; }
        [[nodiscard]] std::string_view sv() const noexcept {
            std::size_t n = 0;
            while (n < sizeof(name) && name[n] != '\0') ++n;
            return std::string_view{name, n};
        }
    };

    std::array<ChannelSpec, kMaxChannelsPerKind> publishers{};
    std::array<ChannelSpec, kMaxChannelsPerKind> subscribers{};
    std::array<ChannelSpec, kMaxChannelsPerKind> blackboards{};
    std::array<ChannelSpec, kMaxChannelsPerKind> pheromones{};
};

// ── HolonLogic concept ───────────────────────────────────────────────────
// A Logic type must:
//   (1) Expose four type-lists naming the channel payloads it touches.
//   (2) Provide a noexcept `tick(HolonContext<Self>&)` returning TickResult.
//   (3) Be nothrow-move-constructible (Logic is moved into the Holon).
//   (4) Fit within 4 KiB (sizeof(Logic) <= 4096) per §11.1.
//
template <typename L>
concept HolonLogic = requires {
    typename L::PublisherTypes;
    typename L::SubscriberTypes;
    typename L::BlackboardTypes;
    typename L::PheromoneTypes;
} && requires(L l, HolonContext<L>& ctx) {
    { l.tick(ctx) } noexcept -> std::same_as<TickResult>;
} && std::is_nothrow_move_constructible_v<L> && (sizeof(L) <= 4096u);

// ── Holon<Logic> ─────────────────────────────────────────────────────────
template <HolonLogic Logic>
class alignas(hal::kDestructivePad) Holon {
public:
    using LogicType         = Logic;
    using Context           = HolonContext<Logic>;
    using PublisherStorage  = typename Context::PublisherStorage;
    using SubscriberStorage = typename Context::SubscriberStorage;
    using BlackboardStorage = typename Context::BlackboardStorage;
    using PheromoneStorage  = typename Context::PheromoneStorage;

    // ── Construction ─────────────────────────────────────────────────────
    // Constructed in place by the Holarchy's slot table (or directly by
    // tests / early consumers prior to L4 landing).
    Holon(HolonId self_id,
          HolonId parent_id,
          std::uint8_t depth,
          Logic logic) noexcept(std::is_nothrow_move_constructible_v<Logic>)
        : logic_(std::move(logic))
        , self_id_(self_id)
        , parent_id_(parent_id)
        , depth_(depth)
    {}

    // Address-stable: deleted copy + move (dogma 10).
    Holon(const Holon&)            = delete;
    Holon(Holon&&)                 = delete;
    Holon& operator=(const Holon&) = delete;
    Holon& operator=(Holon&&)      = delete;
    ~Holon()                       = default;

    // ── Identity ─────────────────────────────────────────────────────────
    [[nodiscard]] HolonId      id()        const noexcept { return self_id_; }
    [[nodiscard]] HolonId      parent_id() const noexcept { return parent_id_; }
    [[nodiscard]] std::uint8_t depth()     const noexcept { return depth_; }

    // ── Tick (called by Holarchy::sweep; for v0 callable by tests) ──────
    [[nodiscard]] TickResult tick_once(const Task&   task,
                                        Role          role,
                                        std::uint64_t sweep_index) noexcept
    {
        Context ctx{
            self_id_, parent_id_, role, task, sweep_index, now_ns_(),
            &publishers_, &subscribers_, &blackboards_, &pheromones_
        };
        return logic_.tick(ctx);
    }

    // ── Logic accessor (tests / debug only) ──────────────────────────────
    [[nodiscard]] const Logic& logic() const noexcept { return logic_; }
    [[nodiscard]] Logic&       logic()       noexcept { return logic_; }

    // ── Channel-storage accessors (for L4 + tests) ───────────────────────
    [[nodiscard]] PublisherStorage&  publishers()  noexcept { return publishers_; }
    [[nodiscard]] SubscriberStorage& subscribers() noexcept { return subscribers_; }
    [[nodiscard]] BlackboardStorage& blackboards() noexcept { return blackboards_; }
    [[nodiscard]] PheromoneStorage&  pheromones()  noexcept { return pheromones_; }

    // ── Wire helpers ─────────────────────────────────────────────────────
    // Replace the i-th publisher / subscriber / blackboard in the typed
    // tuple by invoking the channel's named-create / named-attach factory.
    // Returns true on full success; on first failure short-circuits and
    // returns false (the partially-wired tuple remains; caller may inspect
    // which slot is invalid via the channel's valid() accessor).
    //
    // Pheromone channels are not wired here — they live in the tuple as
    // default-constructed in-place objects (PheromoneChannel has no
    // named-attach surface in v0).
    [[nodiscard]] bool wire_publishers(const HolonConfig& cfg) noexcept {
        return wire_pub_impl(cfg,
            std::make_index_sequence<std::tuple_size_v<PublisherStorage>>{});
    }

    [[nodiscard]] bool wire_subscribers(const HolonConfig& cfg) noexcept {
        return wire_sub_impl(cfg,
            std::make_index_sequence<std::tuple_size_v<SubscriberStorage>>{});
    }

    [[nodiscard]] bool wire_blackboards(const Substrate&   s,
                                         const HolonConfig& cfg) noexcept {
        return wire_bb_impl(s, cfg,
            std::make_index_sequence<std::tuple_size_v<BlackboardStorage>>{});
    }

private:
    // ── Wire impls (fold over index_sequence) ────────────────────────────
    template <std::size_t... Is>
    bool wire_pub_impl(const HolonConfig& cfg,
                       std::index_sequence<Is...>) noexcept
    {
        bool ok = true;
        ((ok = ok && wire_pub_one<Is>(cfg.publishers[Is])), ...);
        return ok;
    }

    template <std::size_t I>
    bool wire_pub_one(const HolonConfig::ChannelSpec& spec) noexcept {
        if (spec.empty()) return true;  // skip unused slots
        using Pub = std::tuple_element_t<I, PublisherStorage>;
        auto r = Pub::create_named(spec.sv());
        if (!r.has_value()) return false;
        std::get<I>(publishers_) = std::move(*r);
        return true;
    }

    template <std::size_t... Is>
    bool wire_sub_impl(const HolonConfig& cfg,
                       std::index_sequence<Is...>) noexcept
    {
        bool ok = true;
        ((ok = ok && wire_sub_one<Is>(cfg.subscribers[Is])), ...);
        return ok;
    }

    template <std::size_t I>
    bool wire_sub_one(const HolonConfig::ChannelSpec& spec) noexcept {
        if (spec.empty()) return true;
        using Sub = std::tuple_element_t<I, SubscriberStorage>;
        auto r = Sub::attach_named(spec.sv());
        if (!r.has_value()) return false;
        std::get<I>(subscribers_) = std::move(*r);
        return true;
    }

    template <std::size_t... Is>
    bool wire_bb_impl(const Substrate&   s,
                      const HolonConfig& cfg,
                      std::index_sequence<Is...>) noexcept
    {
        bool ok = true;
        ((ok = ok && wire_bb_one<Is>(s, cfg.blackboards[Is])), ...);
        return ok;
    }

    template <std::size_t I>
    bool wire_bb_one(const Substrate&                s,
                     const HolonConfig::ChannelSpec& spec) noexcept {
        if (spec.empty()) return true;
        using Cat = std::tuple_element_t<I, BlackboardStorage>;
        auto r = Cat::create_or_open(s, spec.sv());
        if (!r.has_value()) return false;
        std::get<I>(blackboards_) = std::move(*r);
        return true;
    }

    // ── Time source ──────────────────────────────────────────────────────
    static std::uint64_t now_ns_() noexcept {
        using clk = std::chrono::steady_clock;
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                clk::now().time_since_epoch()).count());
    }

    // ── State ────────────────────────────────────────────────────────────
    Logic              logic_;
    HolonId            self_id_;
    HolonId            parent_id_;
    std::uint8_t       depth_;

    // Channel storage — typed tuples sized from Logic's type-lists.
    // Default-constructed; populated by wire_* (or remains default for
    // Logics that declare empty type-lists).
    PublisherStorage   publishers_{};
    SubscriberStorage  subscribers_{};
    BlackboardStorage  blackboards_{};
    PheromoneStorage   pheromones_{};
};

} // namespace phyriad::architecture

// Trailing include — definition of `Substrate::register_infrastructure_holon
// <Logic>`. Lives outside of Substrate.hpp because the impl needs `Holon<
// Logic>` to be complete and the HolonLogic concept to be in scope; both
// are only true once this header's body is fully parsed. Pulling it in here
// (after the Holon class is closed) means callers who `#include
// <phyriad/architecture/Holon.hpp>` get the full registration API; callers
// who include `Substrate.hpp` alone still see the non-template surface
// (lookup_infrastructure / finalize_boot / sweep_infrastructure / etc.).
#include <phyriad/architecture/detail/SubstrateInfraImpl.hpp>

// Made with my soul - Swately <3
