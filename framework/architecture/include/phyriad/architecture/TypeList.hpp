// framework/architecture/include/phyriad/architecture/TypeList.hpp
// Small TMP helper used by L3 Holon<Logic> to declare its typed channels.
//
// A Logic declares the message types it touches by typedef-ing four nested
// type-lists (PublisherTypes / SubscriberTypes / BlackboardTypes /
// PheromoneTypes). The Holon then materialises matching tuple storage and
// resolves `ctx.publisher<T>()` to a compile-time tuple index via
// `index_of_v<T, TL>`. Zero runtime cost.
//
// Design: HOLON_INTERFACE_DESIGN.md §3.1, §3.3.
//
// Dogma compliance:
//   1. Zero alloc:        ✓ — pure compile-time.
//   5. Static polymorphism: ✓ — no virtual, no type erasure.
//   9. Captureless funptrs: ✓ — N/A (no callables).
//
#pragma once

#include <cstddef>
#include <type_traits>

namespace phyriad::architecture {

// ── TypeList<Ts...> ──────────────────────────────────────────────────────
template <typename... Ts>
struct TypeList {
    static constexpr std::size_t size = sizeof...(Ts);
};

// ── index_of<T, TypeList<Ts...>>: position of T, or size on absent ──────
namespace detail {
template <typename T, typename TL> struct index_of_impl;

template <typename T>
struct index_of_impl<T, TypeList<>> {
    static constexpr std::size_t value = 0;  // not-found sentinel == size (0)
    static constexpr bool        found = false;
};

template <typename T, typename U, typename... Rest>
struct index_of_impl<T, TypeList<U, Rest...>> {
private:
    using TailRes = index_of_impl<T, TypeList<Rest...>>;
public:
    static constexpr bool        found = std::is_same_v<T, U> || TailRes::found;
    static constexpr std::size_t value =
        std::is_same_v<T, U> ? 0u : 1u + TailRes::value;
};
} // namespace detail

template <typename T, typename TL>
inline constexpr std::size_t index_of_v = detail::index_of_impl<T, TL>::value;

template <typename T, typename TL>
inline constexpr bool        contains_v = detail::index_of_impl<T, TL>::found;

} // namespace phyriad::architecture
// Made with my soul - Swately <3
