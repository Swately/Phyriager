// framework/architecture/src/Substrate.cpp
// L1 — Substrate implementation. Header-only would be possible for the
// pre-§7.6 surface (it's all trivial string composition), but keeping a
// .cpp lets us validate at link time, gives the pillar a real STATIC
// library to depend on, and is mandatory once we host the process-static
// infrastructure-holon registry below.
//
// §7.6 (2026-05-27) — boot-time infrastructure-holon registry.
// Process-static, keyed by (substrate-namespace, holon-name). Used by
// `Substrate::register_infrastructure_holon<Logic>` (template body in
// detail/SubstrateInfraImpl.hpp).
//
#include <phyriad/architecture/Substrate.hpp>
#include <phyriad/hal/Cacheline.hpp>

#include <cstdio>
#include <cstring>
#include <new>

namespace phyriad::architecture {

namespace {

// Validate a name fragment: non-empty, ≤ max_len, no `.` (the delimiter),
// no NUL, printable ASCII only.
[[nodiscard]] bool is_valid_name_fragment(std::string_view name, std::size_t max_len) noexcept {
    if (name.empty() || name.size() > max_len) return false;
    for (char c : name) {
        if (c == '.' || c == '\0') return false;
        if (c < 0x20 || c > 0x7E)  return false;
    }
    return true;
}

// Same validation, but takes a NUL-terminated `const char*` and bounds it
// at `max_len`. Returns the resolved length on success, 0 on failure.
[[nodiscard]] std::size_t validate_infra_name(const char* name, std::size_t max_len) noexcept {
    if (name == nullptr) return 0;
    std::size_t n = 0;
    while (n <= max_len && name[n] != '\0') {
        const unsigned char c = static_cast<unsigned char>(name[n]);
        if (c == '.' || c < 0x20 || c > 0x7E) return 0;
        ++n;
    }
    if (n == 0 || n > max_len) return 0;
    return n;
}

// ── Infrastructure-holon registry (§7.6) ─────────────────────────────────
//
// The registry is process-static and keyed by (substrate-namespace,
// holon-name). Sixteen namespaces × eight holons gives a 128-slot
// upper bound — sufficient for Vitals + Voice + Danzig tray-mode + all
// foreseeable always-on resident maids across as many independent
// substrates as a Phyriad process actually runs.
//
// Slots within a namespace are kept sorted by name (lexicographic), so
// lookup is O(log N) via binary search. Insertion is O(N) — acceptable
// for kMaxInfrastructureHolons = 8 and a one-shot boot path.
//
// Thread-safety: registration and `finalize_boot` are NOT thread-safe.
// They run on the boot thread before the substrate goes multi-threaded.
// After `finalize_boot`, the registry is frozen and `lookup_infrastructure`
// is read-only and safe to call concurrently.

inline constexpr std::size_t kMaxNamespaceRegistries = 16;

struct InfrastructureSlot {
    char                     name[kMaxInfrastructureName + 1] = {};
    std::uint8_t             name_len = 0;
    void*                    holon_ptr = nullptr;
    detail::TickAdapterFn    tick_adapter = nullptr;
    detail::DestroyAdapterFn destroy_adapter = nullptr;
};

struct alignas(phyriad::hal::kDestructivePad) NamespaceRegistry {
    char                ns[kMaxSubstrateNamespace + 1] = {};
    std::uint8_t        ns_len      = 0;
    bool                occupied    = false;
    bool                finalized   = false;
    std::uint8_t        slot_count  = 0;
    std::uint64_t       sweep_index = 0;
    InfrastructureSlot  slots[kMaxInfrastructureHolons]{};
};

// Process-static table + destructor that tears down every registered holon
// at process exit. We do this in a Meyers singleton so static-init order
// is deterministic (constructed on first access; destroyed in LIFO order
// relative to other Meyers singletons).
struct RegistryTable {
    NamespaceRegistry entries[kMaxNamespaceRegistries] = {};

    ~RegistryTable() noexcept {
        constexpr std::align_val_t kAlign{phyriad::hal::kDestructivePad};
        for (auto& reg : entries) {
            if (!reg.occupied) continue;
            for (std::uint8_t i = 0; i < reg.slot_count; ++i) {
                auto& slot = reg.slots[i];
                if (slot.holon_ptr != nullptr && slot.destroy_adapter != nullptr) {
                    slot.destroy_adapter(slot.holon_ptr);
                    ::operator delete(slot.holon_ptr, kAlign);
                    slot.holon_ptr = nullptr;
                }
            }
            reg.slot_count = 0;
            reg.occupied   = false;
        }
    }
};

[[nodiscard]] RegistryTable& table() noexcept {
    static RegistryTable t;
    return t;
}

// Find the registry for `ns`, returning nullptr if absent.
[[nodiscard]] NamespaceRegistry* find_registry(std::string_view ns) noexcept {
    auto& t = table();
    for (auto& reg : t.entries) {
        if (!reg.occupied) continue;
        if (reg.ns_len == ns.size() &&
            std::memcmp(reg.ns, ns.data(), ns.size()) == 0) {
            return &reg;
        }
    }
    return nullptr;
}

// Find-or-create the registry for `ns`. Returns nullptr if the per-process
// table is full.
[[nodiscard]] NamespaceRegistry* find_or_create_registry(std::string_view ns) noexcept {
    if (auto* existing = find_registry(ns); existing != nullptr) {
        return existing;
    }
    auto& t = table();
    for (auto& reg : t.entries) {
        if (reg.occupied) continue;
        // Adopt this slot.
        std::memcpy(reg.ns, ns.data(), ns.size());
        reg.ns[ns.size()] = '\0';
        reg.ns_len        = static_cast<std::uint8_t>(ns.size());
        reg.occupied      = true;
        reg.finalized     = false;
        reg.slot_count    = 0;
        reg.sweep_index   = 0;
        return &reg;
    }
    return nullptr;
}

// Locate a holon slot within `reg` by name; returns the [0, slot_count)
// index on hit, or slot_count on miss. Linear scan — fine at N ≤ 8.
[[nodiscard]] std::size_t find_slot(const NamespaceRegistry& reg,
                                    const char*              name,
                                    std::size_t              name_len) noexcept {
    for (std::uint8_t i = 0; i < reg.slot_count; ++i) {
        const auto& s = reg.slots[i];
        if (s.name_len == name_len &&
            std::memcmp(s.name, name, name_len) == 0) {
            return i;
        }
    }
    return reg.slot_count;
}

// Insertion index for `name` in a sorted (by name) slot array.
[[nodiscard]] std::size_t insertion_index(const NamespaceRegistry& reg,
                                          const char*              name,
                                          std::size_t              name_len) noexcept {
    std::size_t i = 0;
    while (i < reg.slot_count) {
        const auto& s = reg.slots[i];
        const std::size_t cmp_len = (name_len < s.name_len) ? name_len : s.name_len;
        const int order = std::memcmp(name, s.name, cmp_len);
        if (order < 0) break;
        if (order == 0 && name_len < s.name_len) break;
        ++i;
    }
    return i;
}

} // namespace

namespace detail {

bool register_infrastructure_slot_(std::string_view ns,
                                   const char*      name,
                                   void*            holon_ptr,
                                   TickAdapterFn    tick_adapter,
                                   DestroyAdapterFn destroy_adapter,
                                   HolonHandle*     out_handle,
                                   ErrorCode*       out_err) noexcept
{
    const std::size_t name_len = validate_infra_name(name, kMaxInfrastructureName);
    if (name_len == 0) {
        *out_err = ErrorCode::InvalidArgument;
        return false;
    }
    if (holon_ptr == nullptr || tick_adapter == nullptr || destroy_adapter == nullptr) {
        *out_err = ErrorCode::InvalidArgument;
        return false;
    }

    NamespaceRegistry* reg = find_or_create_registry(ns);
    if (reg == nullptr) {
        // Per-process registry table is full (16 distinct substrate namespaces).
        *out_err = ErrorCode::ResourceExhausted;
        return false;
    }
    if (reg->finalized) {
        *out_err = ErrorCode::InvalidArgument;
        return false;
    }
    if (reg->slot_count >= kMaxInfrastructureHolons) {
        *out_err = ErrorCode::ResourceExhausted;
        return false;
    }
    if (find_slot(*reg, name, name_len) != reg->slot_count) {
        *out_err = ErrorCode::AlreadyConnected;
        return false;
    }

    // Sorted insertion: shift higher entries right by one and place new slot
    // at the computed index.
    const std::size_t pos = insertion_index(*reg, name, name_len);
    for (std::size_t i = reg->slot_count; i > pos; --i) {
        reg->slots[i] = reg->slots[i - 1];
    }
    auto& slot = reg->slots[pos];
    std::memcpy(slot.name, name, name_len);
    slot.name[name_len]  = '\0';
    slot.name_len        = static_cast<std::uint8_t>(name_len);
    slot.holon_ptr       = holon_ptr;
    slot.tick_adapter    = tick_adapter;
    slot.destroy_adapter = destroy_adapter;
    ++reg->slot_count;

    out_handle->holon_ptr       = holon_ptr;
    out_handle->tick_adapter    = tick_adapter;
    out_handle->destroy_adapter = destroy_adapter;
    return true;
}

} // namespace detail

// ── Construction ────────────────────────────────────────────────────────

Substrate::Substrate(std::string_view ns, uint32_t abi_version) noexcept
    : abi_version_(abi_version)
{
    // ns is already validated by create(); this ctor is private.
    const std::size_t n = ns.size();
    std::memcpy(ns_buf_, ns.data(), n);
    ns_buf_[n] = '\0';
    ns_len_    = static_cast<uint8_t>(n);
}

std::expected<Substrate, phyriad::Error>
Substrate::create(std::string_view ns, uint32_t abi_version) noexcept
{
    if (!is_valid_name_fragment(ns, kMaxSubstrateNamespace)) {
        return std::unexpected(phyriad::Error{
            ErrorCode::InvalidArgument, 0, 0});
    }
    return Substrate{ns, abi_version};
}

// ── Accessors ───────────────────────────────────────────────────────────

std::string_view Substrate::ns() const noexcept {
    return std::string_view{ns_buf_, ns_len_};
}

uint32_t Substrate::abi_version() const noexcept {
    return abi_version_;
}

// ── Name composition ────────────────────────────────────────────────────

bool Substrate::compose_segment_name(std::string_view segment_name,
                                     char*            out,
                                     std::size_t      out_cap) const noexcept
{
    if (out == nullptr || out_cap == 0) return false;
    if (!is_valid_name_fragment(segment_name, kMaxSegmentName)) return false;

    // Format: phyriad.architecture.<ns>.<segment_name>.v<abi_version>
    const int written = std::snprintf(
        out, out_cap,
        "%s%.*s.%.*s.v%u",
        kArchitectureNamePrefix,
        static_cast<int>(ns_len_), ns_buf_,
        static_cast<int>(segment_name.size()), segment_name.data(),
        abi_version_);

    if (written < 0) return false;
    if (static_cast<std::size_t>(written) >= out_cap) return false;
    if (static_cast<std::size_t>(written) > kMaxComposedNameLen) return false;
    return true;
}

// ── Infrastructure-holon registry — non-template methods ───────────────

std::expected<HolonHandle, phyriad::Error>
Substrate::lookup_infrastructure(const char* name) const noexcept
{
    const std::size_t name_len = validate_infra_name(name, kMaxInfrastructureName);
    if (name_len == 0) {
        return std::unexpected(phyriad::Error{ErrorCode::InvalidArgument, 0, 0});
    }
    NamespaceRegistry* reg = find_registry(ns());
    if (reg == nullptr) {
        return std::unexpected(phyriad::Error{ErrorCode::Unavailable, 0, 0});
    }
    const std::size_t idx = find_slot(*reg, name, name_len);
    if (idx >= reg->slot_count) {
        return std::unexpected(phyriad::Error{ErrorCode::Unavailable, 0, 0});
    }
    const auto& slot = reg->slots[idx];
    HolonHandle handle{};
    handle.holon_ptr       = slot.holon_ptr;
    handle.tick_adapter    = slot.tick_adapter;
    handle.destroy_adapter = slot.destroy_adapter;
    return handle;
}

std::expected<void, phyriad::Error>
Substrate::unregister_infrastructure_holon(const char* name) noexcept
{
    // Name validation mirrors register_infrastructure_slot_'s contract so
    // operator-side error messages stay symmetric.
    const std::size_t name_len = validate_infra_name(name, kMaxInfrastructureName);
    if (name_len == 0) {
        return std::unexpected(phyriad::Error{ErrorCode::InvalidArgument, 0, 0});
    }

    // No registry → nothing was ever registered in this namespace → caller
    // is unregistering something that doesn't exist. Treated as Unavailable
    // (same code lookup_infrastructure uses for the analogous lookup miss).
    NamespaceRegistry* reg = find_registry(ns());
    if (reg == nullptr) {
        return std::unexpected(phyriad::Error{ErrorCode::Unavailable, 0, 0});
    }

    // Post-finalize: registry is frozen. Mirrors register's post-finalize
    // path (returns InvalidArgument). This is deliberate — if tests want
    // to unregister, they must do so before finalize_boot. If a runtime
    // plug-out feature is wanted post-finalize, that's a separate design
    // decision (would weaken the "frozen registry" guarantee).
    if (reg->finalized) {
        return std::unexpected(phyriad::Error{ErrorCode::InvalidArgument, 0, 0});
    }

    // Locate slot by name. Linear scan over reg->slot_count (≤ 8).
    const std::size_t idx = find_slot(*reg, name, name_len);
    if (idx >= reg->slot_count) {
        return std::unexpected(phyriad::Error{ErrorCode::Unavailable, 0, 0});
    }

    // Tear down the Holon body: run the stored destroy_adapter (which
    // calls Holon<Logic>::~Holon via the typed adapter detail::destroy_adapter_for<Logic>)
    // then free the aligned storage that register_infrastructure_holon
    // allocated via `::operator new(sizeof(Holon<Logic>), kAlign)`.
    constexpr std::align_val_t kAlign{phyriad::hal::kDestructivePad};
    auto& victim = reg->slots[idx];
    if (victim.holon_ptr != nullptr && victim.destroy_adapter != nullptr) {
        victim.destroy_adapter(victim.holon_ptr);
        ::operator delete(victim.holon_ptr, kAlign);
    }

    // Shift remaining slots left by one to preserve the registry's
    // sorted-by-name invariant. Indices > idx all decrement by 1.
    for (std::size_t i = idx; i + 1 < reg->slot_count; ++i) {
        reg->slots[i] = reg->slots[i + 1];
    }
    // Zero the now-orphan tail slot so future lookups and ~RegistryTable's
    // teardown loop both see "empty" cleanly. (slot_count is the canonical
    // gate; this is belt-and-braces.)
    auto& tail = reg->slots[reg->slot_count - 1];
    tail.holon_ptr       = nullptr;
    tail.tick_adapter    = nullptr;
    tail.destroy_adapter = nullptr;
    tail.name_len        = 0;
    tail.name[0]         = '\0';
    --reg->slot_count;

    return {};
}

void Substrate::finalize_boot() noexcept
{
    // Lazily create the registry so a substrate that never registers
    // anything still has a well-defined "frozen" state after finalize_boot.
    NamespaceRegistry* reg = find_or_create_registry(ns());
    if (reg == nullptr) return;  // Table is full; treat as inert.
    reg->finalized = true;
}

bool Substrate::is_boot_finalized() const noexcept
{
    NamespaceRegistry* reg = find_registry(ns());
    return reg != nullptr && reg->finalized;
}

void Substrate::sweep_infrastructure(const Task& task) noexcept
{
    NamespaceRegistry* reg = find_registry(ns());
    if (reg == nullptr) return;
    const std::uint64_t sweep_index = reg->sweep_index;
    for (std::uint8_t i = 0; i < reg->slot_count; ++i) {
        auto& slot = reg->slots[i];
        if (slot.tick_adapter == nullptr || slot.holon_ptr == nullptr) continue;
        TickResult r = TickResult::Done;
        slot.tick_adapter(slot.holon_ptr, task, Role::Default, sweep_index, &r);
        (void)r;  // v0: Done / InProgress treated identically (matches Holarchy::sweep).
    }
    ++reg->sweep_index;
}

std::size_t Substrate::infrastructure_count() const noexcept
{
    NamespaceRegistry* reg = find_registry(ns());
    return reg == nullptr ? 0u : static_cast<std::size_t>(reg->slot_count);
}

} // namespace phyriad::architecture
// Made with my soul - Swately <3
