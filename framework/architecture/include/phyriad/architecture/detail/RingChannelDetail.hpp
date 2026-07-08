// framework/architecture/include/phyriad/architecture/detail/RingChannelDetail.hpp
// L2a (P1) — template helpers for the named-channel registry.
//
// Internal header. Defines the captureless deleter template that the
// registry calls to destroy a type-erased ring instance at entry-release
// time. One specialisation per (T, Cap) used by Publisher<T, Cap>.
//
#pragma once

#include <phyriad/architecture/detail/RingChannelRegistry.hpp>
#include <phyriad/schema/PodMessage.hpp>
#include <phyriad/transport/Ring.hpp>

#include <cstddef>

namespace phyriad::architecture::detail {

// Captureless function-pointer deleter for a `transport::Ring<T, Cap>`.
// The address of this template specialisation is what the registry
// stores in `RingChannelEntry::deleter` per dogma 9 (captureless fn ptrs).
template <schema::PodMessage T, std::size_t Cap>
inline void ring_deleter_for(void* ring_ptr) noexcept {
    using Ring = transport::Ring<T, Cap>;
    delete static_cast<Ring*>(ring_ptr);
}

} // namespace phyriad::architecture::detail
// Made with my soul - Swately <3
