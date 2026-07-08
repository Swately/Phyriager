// framework/architecture/include/phyriad/architecture/detail/HolonDetail.hpp
// Internal TMP plumbing for L3 Holon<Logic>.
//
// Splits the verbose template metaprogramming out of Holon.hpp so the public
// header stays readable. Two responsibilities:
//
//   1. ChannelTupleOf<TypeList<Ts...>, ChannelTmpl> -> std::tuple<ChannelTmpl<T1>, ...>
//      The mechanism by which a Logic's typed type-list becomes a concrete
//      tuple storing one channel per declared type.
//
//   2. wire_publishers / wire_subscribers / wire_blackboards — captureless,
//      per-index-sequence helpers that invoke create_named / attach_named /
//      create_or_open against the channel layer (L2a / L2b) for every entry
//      in a HolonConfig's per-kind array. Failures are accumulated into a
//      bool; first-failure short-circuits.
//
// Pheromone channels are non-movable and have no named-attach surface, so
// they live in the Holon's tuple by direct in-place default construction;
// no wiring helper is needed for them.
//
// Dogma compliance:
//   1. Zero alloc on hot path: ✓ — TMP is compile-time; wire_* run only at
//                                  construction.
//   5. Static polymorphism:    ✓ — pure templates, no virtual.
//   9. Captureless funptrs:    ✓ — wiring uses fold-expressions, no
//                                  std::function or captures.
//
#pragma once

#include <phyriad/architecture/Blackboard.hpp>
#include <phyriad/architecture/PheromoneChannel.hpp>
#include <phyriad/architecture/Publisher.hpp>
#include <phyriad/architecture/Subscriber.hpp>
#include <phyriad/architecture/Substrate.hpp>
#include <phyriad/architecture/TypeList.hpp>

#include <cstddef>
#include <string_view>
#include <tuple>
#include <utility>

namespace phyriad::architecture::detail {

// ── ChannelTupleOf<TypeList<Ts...>, Tmpl> -> std::tuple<Tmpl<Ts>...> ────
template <typename TL, template <typename> class Tmpl> struct ChannelTupleOfImpl;

template <typename... Ts, template <typename> class Tmpl>
struct ChannelTupleOfImpl<TypeList<Ts...>, Tmpl> {
    using type = std::tuple<Tmpl<Ts>...>;
};

template <typename TL, template <typename> class Tmpl>
using ChannelTupleOf = typename ChannelTupleOfImpl<TL, Tmpl>::type;

// PheromoneChannel takes (T, GridSide=64). Bind the default to fit the
// single-arg ChannelTupleOf shape.
template <typename T>
using PheromoneChannelDefault = PheromoneChannel<T>;

// Category takes (Fact, SlotCount=64). Same default-bind.
// This is retained for any legacy ChannelTupleOf user that wants
// "bare-fact-only" BlackboardTypes; the preferred path going forward is
// BlackboardTupleOf below (handles `SlotSpec<F,N>` entries).
template <typename F>
using CategoryDefault = Category<F>;

// ── CategoryFromBlackboardEntry<X> — Category<...> for a TL entry ───────
// Primary: bare fact type X → Category<X> (default SlotCount = 64).
// Specialization: SlotSpec<F,N> wrapper → Category<F, N> (custom SlotCount).
//
// This is the per-entry compiler-time selector that lets BlackboardTypes
// carry mixed entries — some bare, some wrapped in SlotSpec to override
// the slot count.
template <typename X>
struct CategoryFromBlackboardEntry { using type = Category<X>; };

template <typename F, std::size_t N>
struct CategoryFromBlackboardEntry<SlotSpec<F, N>> { using type = Category<F, N>; };

template <typename X>
using CategoryFromBlackboardEntry_t = typename CategoryFromBlackboardEntry<X>::type;

// ── BlackboardTupleOf<TypeList<Xs...>> — std::tuple<Category<...>, ...> ─
// Builds a `std::tuple` of typed `Category<...>` storage from a Logic's
// BlackboardTypes. Each tuple element is a `Category<F, SlotCount>` where:
//   * bare entry `F` → `Category<F, kDefaultBlackboardSlotCount>` (64).
//   * `SlotSpec<F, N>` → `Category<F, N>`.
// Use this instead of `ChannelTupleOf<TL, CategoryDefault>` so the
// per-type SlotCount override path works.
template <typename TL> struct BlackboardTupleOfImpl;

template <typename... Xs>
struct BlackboardTupleOfImpl<TypeList<Xs...>> {
    using type = std::tuple<CategoryFromBlackboardEntry_t<Xs>...>;
};

template <typename TL>
using BlackboardTupleOf = typename BlackboardTupleOfImpl<TL>::type;

// ── FactsOnly<TypeList<Xs...>> — TypeList of fact_type_of_t<Xs>... ───────
// Projects a BlackboardTypes (which may mix bare types and SlotSpec
// wrappers) into a TypeList of pure fact types. Used by HolonContext to
// compute `index_of_v<F, FactsOnly<BlackboardTypes>>` so consumers can
// call `ctx.get_fact<F>(key)` with the bare fact type even when the
// declaring TypeList wrapped F in `SlotSpec<F, N>`.
template <typename TL> struct FactsOnlyImpl;

template <typename... Xs>
struct FactsOnlyImpl<TypeList<Xs...>> {
    using type = TypeList<fact_type_of_t<Xs>...>;
};

template <typename TL>
using FactsOnly = typename FactsOnlyImpl<TL>::type;

// Publisher / Subscriber default Cap=1024 already (one template arg suffices).
template <typename T>
using PublisherDefault = Publisher<T>;

template <typename T>
using SubscriberDefault = Subscriber<T>;

} // namespace phyriad::architecture::detail
// Made with my soul - Swately <3
