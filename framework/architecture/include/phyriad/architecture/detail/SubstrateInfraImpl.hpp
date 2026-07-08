// framework/architecture/include/phyriad/architecture/detail/SubstrateInfraImpl.hpp
// L5 — trailing-include companion to Substrate.hpp. Hosts the out-of-class
// definition of `Substrate::register_infrastructure_holon<Logic>`, which
// requires `Holon<Logic>` (Holon.hpp) to be a complete type.
//
// Why this lives in a separate header instead of Substrate.hpp:
//   * `Holon.hpp` already includes `Substrate.hpp` (for `wire_blackboards`).
//     If Substrate.hpp pulled in Holon.hpp directly, every translation unit
//     including Substrate.hpp would see a Holon ⇄ Substrate cycle.
//   * Splitting the template impl into a trailing include — pulled in at
//     the bottom of Substrate.hpp, AFTER class Substrate's body is fully
//     parsed — breaks the cycle: this file's transitive include of
//     Substrate.hpp loops back to the existing guard and is a no-op.
//
// Public API users include `Substrate.hpp`; they never include this file
// directly.
//
#pragma once

#include <phyriad/architecture/Holon.hpp>
#include <phyriad/architecture/Substrate.hpp>
#include <phyriad/architecture/detail/HolarchyDetail.hpp>
#include <phyriad/hal/Cacheline.hpp>

#include <new>
#include <utility>

namespace phyriad::architecture::detail {

// Implemented in Substrate.cpp. Inserts (name, holon_ptr, adapters) into the
// per-namespace registry. Caller has already allocated and constructed the
// Holon<Logic> body; on failure this routine sets `*out_err` and returns
// false WITHOUT touching the storage (caller frees + destructs as needed).
[[nodiscard]] bool register_infrastructure_slot_(
    std::string_view ns,
    const char*      name,
    void*            holon_ptr,
    TickAdapterFn    tick_adapter,
    DestroyAdapterFn destroy_adapter,
    HolonHandle*     out_handle,
    ErrorCode*       out_err) noexcept;

} // namespace phyriad::architecture::detail

namespace phyriad::architecture {

template <typename Logic>
std::expected<HolonHandle, phyriad::Error>
Substrate::register_infrastructure_holon(const char* name, Logic logic) noexcept
{
    static_assert(HolonLogic<Logic>,
                  "Substrate::register_infrastructure_holon: Logic must satisfy HolonLogic");
    static_assert(alignof(Holon<Logic>) == phyriad::hal::kDestructivePad,
                  "Infrastructure holon storage assumes alignof(Holon<Logic>) == kDestructivePad");

    // Allocate aligned storage for the Holon body. Heap-allocated and
    // address-stable — Holon<Logic> is non-movable (dogma 10), so the
    // returned pointer is the canonical address for the entire process
    // lifetime. The per-namespace registry retains ownership; the
    // RegistryTable destructor (Substrate.cpp) tears storage + dtor down at
    // process exit.
    constexpr std::align_val_t kAlign{phyriad::hal::kDestructivePad};
    void* raw = ::operator new(sizeof(Holon<Logic>), kAlign, std::nothrow);
    if (raw == nullptr) {
        return std::unexpected(phyriad::Error{ErrorCode::ResourceExhausted, 0, 0});
    }

    // In-place construct. Infrastructure holons live outside any Holarchy:
    // self_id = kInvalidHolonId (no slot-table position), parent_id = kInvalidHolonId,
    // depth = 0. Tests that inspect ctx.self_id() should not depend on a
    // specific value.
    auto* h = ::new (raw) Holon<Logic>(
        /*self_id=*/kInvalidHolonId,
        /*parent_id=*/kInvalidHolonId,
        /*depth=*/static_cast<std::uint8_t>(0),
        std::move(logic));

    HolonHandle handle{};
    ErrorCode   err = ErrorCode::InvalidArgument;
    const bool  ok  = detail::register_infrastructure_slot_(
        ns(),
        name,
        static_cast<void*>(h),
        &detail::tick_adapter_for<Logic>,
        &detail::destroy_adapter_for<Logic>,
        &handle,
        &err);

    if (!ok) {
        // Roll back: destruct then free the aligned storage.
        h->~Holon<Logic>();
        ::operator delete(raw, kAlign);
        return std::unexpected(phyriad::Error{err, 0, 0});
    }
    return handle;
}

} // namespace phyriad::architecture
// Made with my soul - Swately <3
