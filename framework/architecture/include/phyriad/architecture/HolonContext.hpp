// framework/architecture/include/phyriad/architecture/HolonContext.hpp
// L3 (P3) — `HolonContext<Logic>` exposes channel access + identity to the
// Logic's `tick()` method. Constructed per-tick by `Holon<Logic>::tick_once`.
//
// Templated on Logic so that channel handle lookup (`ctx.publisher<T>()`,
// `ctx.put_fact<F>(...)`, etc.) resolves to a compile-time tuple index via
// `index_of_v<T, Logic::PublisherTypes>` — zero runtime cost, no
// type erasure, no virtual.
//
// Refinement of design pseudocode: HOLON_INTERFACE_DESIGN §5.1 shows the
// Logic writing `tick(HolonContext& ctx)` non-templated for brevity. To
// preserve dogma 5 (static polymorphism — no virtual on hot path) and dogma
// 1 (zero alloc — no type-erased indirection table) the actual class is
// `HolonContext<Logic>`. Logic authors write either:
//   (a) `tick(HolonContext<MyLogic>& ctx) noexcept` — explicit, or
//   (b) `tick(auto& ctx) noexcept`                 — abbreviated (recommended).
//
// L4 Holarchy is forward-declared and held as `void*` for the lifetime of
// v0; it carries no in-class meaning until L4 lands and revisits this slot.
// v0 implementations of `parent_id()` / `children_id_range()` return the
// values the Holon was constructed with (parent_id_ as stored;
// children_id_range() empty). L4 wires real holarchy navigation through
// this slot without breaking ABI.
//
// Dogma compliance:
//   1. Zero alloc:           ✓ — context is stack-only, fields are PODs/refs.
//   2. POD payloads:         ✓ — gated by channel APIs (Publisher<T> etc.).
//   5. Static polymorphism:  ✓ — templated on Logic; no virtual.
//   6. noexcept on hot path: ✓ — every accessor is noexcept.
//   7. [[nodiscard]] on err: ✓ — N/A (no error returns; failures bubble via
//                                channel APIs' bool/optional returns).
//   8. HAL discipline:       ✓ — no atomic ops here; channels own them.
//   9. Captureless funptrs:  ✓ — N/A.
//   10. Address-stable:      ✓ — context is per-tick stack object; never
//                                pointed-to across ticks.
//
#pragma once

#include <phyriad/architecture/HolonHandle.hpp>
#include <phyriad/architecture/TypeList.hpp>
#include <phyriad/architecture/detail/HolonDetail.hpp>
#include <phyriad/schema/PodMessage.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <tuple>
#include <utility>   // std::forward for for_each_fact callback perfect-forwarding

namespace phyriad::architecture {

// Core atom types (HolonId, Role, TickResult, Task, HolonIdRange,
// HolonHandle, detail::TickAdapterFn, detail::DestroyAdapterFn) live in
// `HolonHandle.hpp`. They moved out of this header so that `Substrate.hpp`
// can include them without dragging in the rest of HolonContext's
// dependency chain (HolonDetail → Blackboard → Substrate cycle).

// ── HolonContext<Logic> ──────────────────────────────────────────────────
template <typename Logic>
class HolonContext {
public:
    using LogicType = Logic;

    using PublisherStorage  = detail::ChannelTupleOf<typename Logic::PublisherTypes,
                                                     detail::PublisherDefault>;
    using SubscriberStorage = detail::ChannelTupleOf<typename Logic::SubscriberTypes,
                                                     detail::SubscriberDefault>;
    // BlackboardStorage uses BlackboardTupleOf (not ChannelTupleOf) so that
    // any `SlotSpec<F, N>` entries in BlackboardTypes produce
    // `Category<F, N>` instead of `Category<F, kDefaultBlackboardSlotCount>`.
    // Backward-compatible: bare fact types in BlackboardTypes still produce
    // 64-slot Categories (the SlotSpec specialization is opt-in).
    using BlackboardStorage = detail::BlackboardTupleOf<typename Logic::BlackboardTypes>;
    using PheromoneStorage  = detail::ChannelTupleOf<typename Logic::PheromoneTypes,
                                                     detail::PheromoneChannelDefault>;

    HolonContext(HolonId          self_id,
                 HolonId          parent_id,
                 Role             role,
                 const Task&      task,
                 std::uint64_t    sweep_index,
                 std::uint64_t    now_ns,
                 PublisherStorage*  publishers,
                 SubscriberStorage* subscribers,
                 BlackboardStorage* blackboards,
                 PheromoneStorage*  pheromones) noexcept
        : self_id_(self_id), parent_id_(parent_id), role_(role),
          task_(&task), sweep_index_(sweep_index), now_ns_(now_ns),
          publishers_(publishers), subscribers_(subscribers),
          blackboards_(blackboards), pheromones_(pheromones)
    {}

    HolonContext(const HolonContext&)            = delete;
    HolonContext(HolonContext&&)                 = delete;
    HolonContext& operator=(const HolonContext&) = delete;
    HolonContext& operator=(HolonContext&&)      = delete;

    // ── Identity ─────────────────────────────────────────────────────────
    [[nodiscard]] HolonId       self_id()      const noexcept { return self_id_; }
    [[nodiscard]] HolonId       parent_id()    const noexcept { return parent_id_; }
    [[nodiscard]] Role          current_role() const noexcept { return role_; }
    [[nodiscard]] std::uint64_t sweep_index()  const noexcept { return sweep_index_; }
    [[nodiscard]] std::uint64_t now_ns()       const noexcept { return now_ns_; }

    // Templated `current_task<T>()` returns the Task reinterpreted as a
    // user-defined POD payload. v0 only carries the base `Task` POD; this
    // accessor reserves the slot for Phase III typed tasks.
    template <typename TaskT>
    [[nodiscard]] const TaskT& current_task() const noexcept {
        static_assert(sizeof(TaskT) <= sizeof(Task),
                      "current_task<T>: T must fit inside the Task POD slot");
        return *reinterpret_cast<const TaskT*>(task_);
    }

    [[nodiscard]] const Task& current_task() const noexcept { return *task_; }

    // ── Children navigation ──────────────────────────────────────────────
    // v0: always empty (no Holarchy yet). L4 populates.
    [[nodiscard]] HolonIdRange children_id_range() const noexcept {
        return HolonIdRange{};
    }

    // ── Channel access (compile-time index resolution) ───────────────────
    template <schema::PodMessage T>
    [[nodiscard]] auto& publisher() noexcept {
        constexpr std::size_t idx = index_of_v<T, typename Logic::PublisherTypes>;
        static_assert(contains_v<T, typename Logic::PublisherTypes>,
                      "publisher<T>(): T is not in Logic::PublisherTypes");
        return std::get<idx>(*publishers_);
    }

    template <schema::PodMessage T>
    [[nodiscard]] auto& subscriber() noexcept {
        constexpr std::size_t idx = index_of_v<T, typename Logic::SubscriberTypes>;
        static_assert(contains_v<T, typename Logic::SubscriberTypes>,
                      "subscriber<T>(): T is not in Logic::SubscriberTypes");
        return std::get<idx>(*subscribers_);
    }

    template <schema::PodMessage F>
    [[nodiscard]] auto& blackboard() noexcept {
        // Use FactsOnly projection so callers pass the bare fact type even
        // when Logic::BlackboardTypes wraps the entry in SlotSpec<F, N>.
        using FactsTL = detail::FactsOnly<typename Logic::BlackboardTypes>;
        constexpr std::size_t idx = index_of_v<F, FactsTL>;
        static_assert(contains_v<F, FactsTL>,
                      "blackboard<F>(): F is not in Logic::BlackboardTypes");
        return std::get<idx>(*blackboards_);
    }

    template <typename P>
    [[nodiscard]] auto& pheromone() noexcept {
        constexpr std::size_t idx = index_of_v<P, typename Logic::PheromoneTypes>;
        static_assert(contains_v<P, typename Logic::PheromoneTypes>,
                      "pheromone<P>(): P is not in Logic::PheromoneTypes");
        return std::get<idx>(*pheromones_);
    }

    // ── Direct-action helpers (most common case) ─────────────────────────
    template <schema::PodMessage T>
    bool publish(const T& msg) noexcept {
        return publisher<T>().publish(msg);
    }

    template <schema::PodMessage T>
    [[nodiscard]] bool try_receive(T* out) noexcept {
        return subscriber<T>().try_receive(out);
    }

    template <schema::PodMessage F>
    bool put_fact(FactKey k, const F& f, std::uint16_t ttl_seconds = 0) noexcept {
        return blackboard<F>().put(k, f, ttl_seconds);
    }

    template <schema::PodMessage F>
    [[nodiscard]] std::optional<F> get_fact(FactKey k) const noexcept {
        // const-cast: blackboard<F>() returns non-const ref (the channel's
        // get() is const but the accessor is non-const for symmetry with
        // put_fact). Safe because Category::get is internally const-correct.
        // FactsOnly projection: bare or SlotSpec-wrapped entries resolve
        // identically — caller passes the fact type, we look up by it.
        using FactsTL = detail::FactsOnly<typename Logic::BlackboardTypes>;
        constexpr std::size_t idx = index_of_v<F, FactsTL>;
        static_assert(contains_v<F, FactsTL>,
                      "get_fact<F>(): F is not in Logic::BlackboardTypes");
        return std::get<idx>(*blackboards_).get(k);
    }

    // ── for_each_fact — iterate every live (key, fact) pair via callback ─
    // Symmetric with get_fact / put_fact: caller passes the bare fact type
    // `F`; the shim resolves the slot via `FactsOnly<BlackboardTypes>` and
    // delegates to `Category<F, N>::for_each(cb)` (arc 24 primitive,
    // commit 24b63e4).
    //
    // Callback contract is inherited from Category::for_each: signature
    // `void cb(FactKey, const F&)` (or compatible), must be noexcept-invocable.
    // The compile-time `static_assert` inside Category::for_each enforces it
    // — the shim doesn't repeat the check, but the failure message routes
    // through this call site.
    //
    // Return value: number of live slots visited (forwarded from the
    // underlying Category::for_each). `[[nodiscard]]` so callers don't
    // silently discard the live-count when they need it (a common pattern
    // — see apps/voice/src/VoiceLogic.cpp slot-3 / slot-5 blocks).
    template <schema::PodMessage F, typename Callback>
    [[nodiscard]] std::size_t for_each_fact(Callback&& cb) const noexcept {
        using FactsTL = detail::FactsOnly<typename Logic::BlackboardTypes>;
        constexpr std::size_t idx = index_of_v<F, FactsTL>;
        static_assert(contains_v<F, FactsTL>,
                      "for_each_fact<F>(): F is not in Logic::BlackboardTypes");
        return std::get<idx>(*blackboards_).for_each(std::forward<Callback>(cb));
    }

    template <typename P>
    void deposit_pheromone(std::uint32_t x, std::uint32_t y, P payload) noexcept {
        pheromone<P>().deposit(x, y, payload);
    }

private:
    HolonId        self_id_;
    HolonId        parent_id_;
    Role           role_;
    const Task*    task_;
    std::uint64_t  sweep_index_;
    std::uint64_t  now_ns_;

    PublisherStorage*  publishers_;
    SubscriberStorage* subscribers_;
    BlackboardStorage* blackboards_;
    PheromoneStorage*  pheromones_;
};

} // namespace phyriad::architecture
// Made with my soul - Swately <3
