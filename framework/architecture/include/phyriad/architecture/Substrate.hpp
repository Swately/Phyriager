// framework/architecture/include/phyriad/architecture/Substrate.hpp
// L1 — SHM substrate facade. The ground floor of the architecture pillar.
//
// A Substrate is a NAMESPACED FACTORY for typed SHM Segments. It owns a
// (namespace, abi_version) pair and produces region names that follow the
// canonical convention:
//
//   phyriad.architecture.<namespace>.<segment_name>.v<abi_version>
//
// This guarantees that two consumers using the same namespace either share
// segments (intended) or fail-fast on schema mismatch (intended) — never
// silently collide.
//
// The Substrate itself does NOT own SHM. It is a lightweight handle that
// holds the convention. Each Segment<H,P> wraps one `ipc::ShmRegion<H,P>`
// with the composed name.
//
// L5 boot-time infrastructure-holon primitive (§7.6 of
// ARCHITECTURE_IMPLEMENTATION_STRATEGIES, shipped 2026-05-27): the Substrate
// also exposes `register_infrastructure_holon<Logic>` / `lookup_infrastructure`
// / `finalize_boot` for holons whose lifetime equals the substrate's (Vitals,
// Voice, Danzig tray-mode). These holons are owned by a process-static
// per-namespace registry, NOT by any `Holarchy`. They participate in
// `sweep_infrastructure()` — a separate sweep pass distinct from
// `Holarchy::sweep`.
//
// Design rationale: see docs/planning/ARCHITECTURE_IMPLEMENTATION_STRATEGIES.md §1, §7.6.
// Dogma compliance: dogma 2 (POD inputs), dogma 6 (noexcept), dogma 7
// ([[nodiscard]]), dogma 10 (Substrate is address-stable once constructed —
// it has no mutable internal state that consumers depend on the location of;
// the infrastructure-holon registry lives in process-static storage keyed by
// namespace, so copies of a Substrate see the same registry).
//
#pragma once

#include <phyriad/architecture/HolonHandle.hpp>
#include <phyriad/schema/Error.hpp>
#include <cstdint>
#include <cstring>
#include <expected>
#include <string_view>
#include <type_traits>

namespace phyriad::architecture {

// The maximum byte length of a substrate's namespace + segment name combined,
// after compose_segment_name. Caps total at 192 chars to leave headroom for
// the OS-level SHM name limits (POSIX shm_open: 255 incl. leading slash on
// Linux; Windows kernel objects: 260).
inline constexpr std::size_t kMaxSubstrateNamespace = 64;
inline constexpr std::size_t kMaxSegmentName       = 64;
inline constexpr std::size_t kMaxComposedNameLen   = 192;

// The full prefix every architecture-pillar segment uses.
inline constexpr const char* kArchitectureNamePrefix = "phyriad.architecture.";

// ── Boot-time infrastructure-holon registration (§7.6) ──────────────────
// Capacity of one substrate-namespace's infrastructure-holon registry. Eight
// is enough to host Vitals + Voice + Danzig tray-mode + headroom for future
// always-on resident maids. Exhausting it returns ResourceExhausted.
inline constexpr std::size_t kMaxInfrastructureHolons = 8;

// Maximum name length (excluding NUL) accepted by
// `Substrate::register_infrastructure_holon` / `lookup_infrastructure`.
inline constexpr std::size_t kMaxInfrastructureName  = 64;

class Substrate {
public:
    // Construct a Substrate handle for a given (namespace, abi_version).
    // Validates namespace length and characters; no SHM is allocated.
    //
    // Returns InvalidArgument if `ns` is empty, longer than
    // kMaxSubstrateNamespace, or contains a `.` (which would collide with
    // the name-composition delimiter).
    [[nodiscard]] static std::expected<Substrate, phyriad::Error>
        create(std::string_view ns, uint32_t abi_version) noexcept;

    // Substrate is copyable and movable (it's a small POD-like handle).
    // Address stability matters for Holon<Logic> but NOT for Substrate —
    // consumers receive a value, not a pointer.
    Substrate(const Substrate&)            = default;
    Substrate(Substrate&&) noexcept         = default;
    Substrate& operator=(const Substrate&) = default;
    Substrate& operator=(Substrate&&) noexcept = default;
    ~Substrate()                            = default;

    // ── Accessors ────────────────────────────────────────────────────────
    [[nodiscard]] std::string_view ns()          const noexcept;
    [[nodiscard]] uint32_t         abi_version() const noexcept;

    // ── Name composition ─────────────────────────────────────────────────
    // Composes the full SHM region name for a segment under this substrate.
    // `out` must point to a buffer of at least kMaxComposedNameLen+1 bytes.
    // Writes a NUL-terminated string. Returns true on success; false if
    // segment_name is invalid (empty, too long, or contains `.`).
    //
    // Format: phyriad.architecture.<ns>.<segment_name>.v<abi_version>
    [[nodiscard]] bool compose_segment_name(std::string_view segment_name,
                                            char*            out,
                                            std::size_t      out_cap) const noexcept;

    // ── Boot-time infrastructure-holon registry (§7.6) ───────────────────
    //
    // Register an infrastructure holon at substrate-attach time. The
    // registered holon is heap-allocated (address-stable) and owned by a
    // process-static per-namespace registry; its lifetime equals the
    // process's. The handle returned is type-erased and can be invoked
    // directly via `HolonHandle::tick` (used by `sweep_infrastructure`).
    //
    // Pre-conditions for success:
    //   * `name` is non-null, non-empty, ≤ kMaxInfrastructureName chars,
    //     printable ASCII excluding `.` and NUL.
    //   * `finalize_boot()` has NOT been called on this substrate's namespace.
    //   * No infrastructure holon is already registered under `name` within
    //     this substrate's namespace.
    //   * Fewer than kMaxInfrastructureHolons slots are in use.
    //   * The process can allocate the holon body (sizeof(Holon<Logic>)).
    //
    // Error codes:
    //   * InvalidArgument  — invalid name, or boot already finalized.
    //   * AlreadyConnected — a holon is already registered under `name`.
    //   * ResourceExhausted — registry is full / allocation failed / the
    //                         per-process namespace table is full.
    //
    // Thread-safety: NOT thread-safe with respect to concurrent registration
    // / finalize. The caller (typically the main thread at boot) must
    // serialise all `register_infrastructure_holon` / `finalize_boot` calls.
    // After `finalize_boot`, `lookup_infrastructure` is read-only and safe
    // to call from any thread.
    template <typename Logic>
    [[nodiscard]] std::expected<HolonHandle, phyriad::Error>
        register_infrastructure_holon(const char* name, Logic logic) noexcept;

    // Look up a previously-registered infrastructure holon by name. Returns
    // `Unavailable` if no holon is registered under that name in this
    // substrate's namespace. Returns `InvalidArgument` if `name` is null /
    // empty / too long / contains forbidden characters.
    [[nodiscard]] std::expected<HolonHandle, phyriad::Error>
        lookup_infrastructure(const char* name) const noexcept;

    // Unregister an infrastructure holon by name (arc 43, 2026-05-28).
    //
    // Removes the named slot from this substrate's per-namespace registry,
    // runs the stored destroy_adapter on the Holon body, frees the aligned
    // storage allocated at `register_infrastructure_holon` time, and shifts
    // the remaining slots down to preserve the registry's sorted-by-name
    // invariant. Returns void on success or an Error on failure.
    //
    // CLOSES IM_REAL §9 Entry -36 structural bug:
    //   Pre-arc-43, the only way to destroy an infrastructure holon was
    //   `~RegistryTable()` at process exit (Meyers singleton). Test-local
    //   Publishers + Subscribers backing the holon's channels could be
    //   destroyed BEFORE that exit, leaving the holon's stored channel
    //   pointers dangling — leading to segfaults documented by Sonnet B
    //   in Entry -36. Tests worked around this by allocating
    //   `Holon<Logic>` on the stack and calling `wire_subscribers` +
    //   `tick_once` directly (bypassing the registry). With explicit
    //   unregister, tests can use the normal §7.6 register path AND
    //   tear down before the test-local channels disappear.
    //
    // Error semantics (mirrors `register_infrastructure_holon`):
    //   * `InvalidArgument` — `name` null/empty/too long/illegal chars,
    //     OR the substrate's namespace has been finalize_boot'd (frozen
    //     registry; unregister forbidden post-freeze, same as register).
    //   * `Unavailable`     — name not found in this substrate's registry,
    //     or the registry doesn't exist yet (nothing was ever registered).
    //
    // Thread-safety: NOT thread-safe with respect to concurrent
    // register/finalize/unregister/sweep on the same namespace. Caller
    // (typically main-thread test code) must serialise.
    [[nodiscard]] std::expected<void, phyriad::Error>
        unregister_infrastructure_holon(const char* name) noexcept;

    // Freeze the infrastructure-holon registry for this substrate's
    // namespace. Subsequent `register_infrastructure_holon` calls return
    // `InvalidArgument`. Idempotent — calling on an already-finalized
    // namespace is a no-op. After finalize, the registry is read-only.
    void finalize_boot() noexcept;

    // Query whether `finalize_boot()` has been called on this substrate's
    // namespace.
    [[nodiscard]] bool is_boot_finalized() const noexcept;

    // Substrate-level sweep over all registered infrastructure holons in
    // this substrate's namespace. Holons are ticked in lexicographic name
    // order (the registry is sorted by name). Distinct from
    // `Holarchy::sweep` — infrastructure holons live OUTSIDE any holarchy.
    // Uses sweep index taken from an internal monotonic counter.
    void sweep_infrastructure(const Task& task) noexcept;

    // Number of infrastructure holons currently registered in this
    // substrate's namespace. For diagnostics / tests.
    [[nodiscard]] std::size_t infrastructure_count() const noexcept;

private:
    Substrate(std::string_view ns, uint32_t abi_version) noexcept;

    char     ns_buf_[kMaxSubstrateNamespace + 1]{};
    uint8_t  ns_len_{0};
    uint32_t abi_version_{0};
};

} // namespace phyriad::architecture

// Note: the definition of `Substrate::register_infrastructure_holon<Logic>`
// requires `Holon<Logic>` to be complete and so lives in
// `detail/SubstrateInfraImpl.hpp`. Including it here would race with the
// Holon ⇄ Substrate include cycle (Substrate.hpp reaches its own bottom
// while it is *itself* being pulled in from the middle of Holon.hpp's
// transitive chain — `HolonDetail` → `Blackboard` → `Substrate`). Instead,
// the impl header is included at the end of `Holon.hpp`, where Holon's
// class body and the HolonLogic concept are both fully parsed.
//
// Practical consequence for callers: to instantiate
// `register_infrastructure_holon<MyLogic>` you must `#include
// <phyriad/architecture/Holon.hpp>`. Including `Substrate.hpp` alone is
// sufficient for `lookup_infrastructure` / `finalize_boot` /
// `sweep_infrastructure` and the existing pre-§7.6 surface.
// Made with my soul - Swately <3
