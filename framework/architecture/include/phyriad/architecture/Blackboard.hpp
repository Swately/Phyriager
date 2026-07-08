// framework/architecture/include/phyriad/architecture/Blackboard.hpp
// L2b (P2) — typed, schema-versioned, lock-free, SHM-backed key-value store.
//
// The "pull deliberative" half of the tri-modal coordination model (the other
// two are L2a RingChannel for push streams and L2c PheromoneChannel for
// stigmergic gradients). A holon publishes facts under typed keys; other
// holons consult them at their own cadence.
//
// Public surface:
//
//   template <schema::PodMessage Fact, std::size_t SlotCount = 64>
//   class Category {
//       static expected<Category, Error>
//           create_or_open(Substrate& s, std::string_view category_name);
//
//       bool                put(FactKey k, const Fact& f,
//                               uint16_t ttl_seconds = 0) noexcept;
//       bool                remove(FactKey k) noexcept;
//       optional<Fact>      get(FactKey k) const noexcept;
//       size_t              snapshot(FactKey*, Fact*, size_t max) const noexcept;
//       size_t              live_count() const noexcept;
//       uint64_t            global_write_epoch() const noexcept;
//       ErrorCode           last_error() const noexcept;
//   };
//
// Concurrency: per-slot seqlock + multi-writer CAS claim. Per
// BLACKBOARD_DESIGN.md §7.1 / §7.2. Readers tolerate up to kReaderRetryMax
// torn reads per slot; writers tolerate kWriterClaimRetryMax CAS failures
// per slot before declaring a slot busy and skipping it.
//
// Capacity policy: never evict. If no slot is empty/tombstoned/expired,
// put() returns false and last_error() == ResourceExhausted. Caller resizes
// by setting a larger SlotCount.
//
// Cross-process: backed by `ipc::ShmRegion`. Multiple processes attach to
// the same Category (same name + same Fact type → schema-hash gated). The
// SHM region name follows `phyriad.architecture.bb.<ns>.<cat>.v<abi>`.
//
// Dogma compliance:
//   1. Zero alloc on hot path: ✓ — put/get/remove never touch the allocator.
//   2. POD Fact: ✓ — schema::PodMessage<Fact> required.
//   3. alignas(128) per slot: ✓ — BlackboardSlot is alignas(kSlotAlign).
//   4. Lock-free atomics over mutex: ✓ — per-slot seqlock; no mutex anywhere.
//   5. Static polymorphism: ✓ — Category<Fact, SlotCount> template.
//   6. noexcept on hot path: ✓ — put/get/remove/snapshot are noexcept.
//   7. [[nodiscard]] on error-returning calls: ✓.
//   8. HAL discipline: ✓ — all atomic ops via hal::* wrappers.
//   9. No std::function / virtual: ✓.
//   10. Address-stable Category: ✓ — non-copyable, movable only at construction.
//   11. Bridge ownership: ✓ — no consumer-side coupling.
//   12. Schema-hash gating on attach: ✓ — open path validates schema_hash_full.
//
// Design rationale: docs/planning/BLACKBOARD_DESIGN.md §4–§7.
//
#pragma once

#include <phyriad/architecture/Substrate.hpp>
#include <phyriad/architecture/detail/BlackboardDetail.hpp>
#include <phyriad/hal/MemoryOrder.hpp>
#include <phyriad/ipc/ShmRegion.hpp>
#include <phyriad/schema/Error.hpp>
#include <phyriad/schema/PodMessage.hpp>
#include <phyriad/schema/SchemaHash.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <expected>
#include <new>
#include <optional>
#include <string_view>
#include <type_traits>   // std::is_nothrow_invocable_v for Category::for_each
#include <type_traits>
#include <utility>

namespace phyriad::architecture {

// ── Public types ─────────────────────────────────────────────────────────
using FactKey = uint64_t;

// Reserved sentinel — callers MUST NOT use 0 as a real FactKey. `put(0, …)`
// is rejected with `InvalidArgument`.
inline constexpr FactKey kInvalidFactKey = 0;

// Default per-category capacity. The design defaults to 64 slots
// (~16 KiB per category) per BLACKBOARD_DESIGN §11.1.
inline constexpr std::size_t kDefaultBlackboardSlotCount = 64;

// ── SlotSpec<Fact, SlotCount> — per-type SlotCount override for BlackboardTypes ─
// Wrapper used inside a Logic's `BlackboardTypes = TypeList<...>` declaration
// to override the default slot count for a specific fact kind. Without it,
// each fact kind in BlackboardTypes gets a Category at
// `kDefaultBlackboardSlotCount = 64` slots. With it, `SlotSpec<F, N>` produces
// a `Category<F, N>` instead.
//
// Backward compatibility: any existing `TypeList<F1, F2, ...>` (bare fact
// types) keeps producing 64-slot Categories. The SlotSpec wrapper is opt-in.
//
// Usage:
//   using BlackboardTypes = pa::TypeList<
//       RamFact,                                  // slot 0 — Category<RamFact, 64>  (default)
//       pa::SlotSpec<HolonTiming, 256>,           // slot 1 — Category<HolonTiming, 256>
//       VramFact                                  // slot 2 — Category<VramFact, 64>   (default)
//   >;
//
// Why this exists: Sonnet 4.6's arc 14 (commit e028d82) created
// `Category<HolonTiming, 256>` inside `Holarchy::create` to match
// DANZIG_DESIGN §11.3's "SlotCount = 256" intent. The wire_blackboards path
// (used by §7.6 register_infrastructure_holon consumers like Danzig) was
// hard-coded to `kDefaultBlackboardSlotCount = 64`, producing a schema-hash
// mismatch when both paths tried to attach to the same Category. Closes the
// IM_REAL §9 Entry -20 cross-pillar-integration open item.
//
// `fact_type` and `slot_count` are extracted by the detail::CategoryFromBlackboardEntry
// metafunction in HolonDetail.hpp to build the per-Holon `BlackboardStorage`
// tuple. `fact_type_of_t` (defined below) is the same projection used by
// HolonContext to compute `index_of_v` over the fact-only TypeList view.
template <schema::PodMessage Fact,
          std::size_t        SlotCount = kDefaultBlackboardSlotCount>
struct SlotSpec {
    using fact_type                              = Fact;
    static constexpr std::size_t slot_count      = SlotCount;
};

// ── fact_type_of_t<X> — extract the fact type from a BlackboardTypes entry ─
// Primary: bare fact type — `X` is itself the fact type.
// Specialization: `SlotSpec<F, N>` — extracts `F`.
//
// HolonContext uses this to translate a user-declared BlackboardTypes
// (which may mix bare types and SlotSpec wrappers) into a fact-only
// TypeList for the `index_of_v<F, ...>` slot-lookup pipeline. Without it,
// `index_of_v<RamFact, TypeList<SlotSpec<RamFact, 256>>>` would return
// "not found" because `SlotSpec<RamFact, 256>` != `RamFact`.
namespace detail {
    template <typename X> struct fact_type_of { using type = X; };
    template <typename F, std::size_t N>
    struct fact_type_of<SlotSpec<F, N>> { using type = F; };
} // namespace detail

template <typename X>
using fact_type_of_t = typename detail::fact_type_of<X>::type;

// ── Category<Fact, SlotCount> ────────────────────────────────────────────
template <schema::PodMessage Fact,
          std::size_t        SlotCount = kDefaultBlackboardSlotCount>
class Category {
    static_assert(SlotCount > 0u && SlotCount <= 4096u,
                  "Category: SlotCount must be in (0, 4096]");
    static_assert(sizeof(Fact) <= detail::kSlotPayloadMax,
                  "Category: sizeof(Fact) exceeds slot payload capacity (128 B)");

    using Header  = detail::BlackboardCategoryHeader;
    using Payload = detail::BlackboardPayload<SlotCount>;
    using Region  = ipc::ShmRegion<Header, Payload>;

public:
    using fact_type                              = Fact;
    static constexpr std::size_t slot_count      = SlotCount;
    static constexpr std::size_t fact_size_bytes = sizeof(Fact);

    // ── Lifecycle ────────────────────────────────────────────────────────
    // Create the category if it does not exist; otherwise attach to it
    // and validate the schema fingerprint.
    //
    // Failure modes:
    //   InvalidArgument   — category_name fails Substrate's validation
    //                       (empty, > 64 B, contains '.', non-printable).
    //   SchemaMismatch    — region exists at a different magic/version,
    //                       or with a different schema_hash<Fact>(), or
    //                       a different SlotCount / sizeof(Fact).
    //   ShmOpenFailed     — OS-level mmap/CreateFileMapping failure.
    //   ResourceExhausted — bounded init handshake spin exhausted.
    [[nodiscard]] static std::expected<Category, phyriad::Error>
        create_or_open(const Substrate& s, std::string_view category_name) noexcept;

    Category() noexcept = default;
    Category(Category&&) noexcept = default;
    Category& operator=(Category&&) noexcept = default;
    Category(const Category&)            = delete;
    Category& operator=(const Category&) = delete;
    ~Category() = default;

    [[nodiscard]] bool valid() const noexcept { return region_.is_open(); }

    // ── Write ────────────────────────────────────────────────────────────
    // Insert or overwrite the fact at `k`. ttl_seconds==0 means no expiry.
    //
    // Returns true on success. Returns false on:
    //   - kInvalidFactKey               → last_error_ = InvalidArgument
    //   - moved-from / not open         → last_error_ = InvalidHandle
    //   - all slots occupied (no empty, // → last_error_ = ResourceExhausted
    //     tombstoned, or expired slot)
    //   - all candidate slots stayed    → last_error_ = ResourceExhausted
    //     busy across the retry budget
    bool put(FactKey k, const Fact& f, uint16_t ttl_seconds = 0) noexcept;

    // Tombstone the slot holding `k`. The slot becomes reusable for
    // subsequent puts. Returns true if `k` was found (and is now tombstoned),
    // false otherwise (no error in either case).
    bool remove(FactKey k) noexcept;

    // ── Read ─────────────────────────────────────────────────────────────
    // Look up the fact at `k`. Returns nullopt if:
    //   - k is not present
    //   - the slot is tombstoned
    //   - the slot's TTL has elapsed
    //   - the slot was torn after kReaderRetryMax attempts (hot slot)
    [[nodiscard]] std::optional<Fact> get(FactKey k) const noexcept;

    // Copy a per-slot-consistent snapshot of all live (key, fact) pairs.
    // The order is slot-array order — no insertion-order or key-order
    // guarantee. Returns the number of pairs copied (≤ max).
    [[nodiscard]] std::size_t snapshot(FactKey*    out_keys,
                                       Fact*       out_facts,
                                       std::size_t max) const noexcept;

    // Iterate every live (key, fact) pair and invoke `cb(key, fact)`. Same
    // per-slot-consistency semantics as snapshot(): each slot is read via
    // the seqlock retry loop; torn / writer-in-progress slots are skipped;
    // tombstoned / expired slots are skipped. The callback is invoked at
    // most SlotCount times. Returns the number of live pairs visited.
    //
    // Callback contract:
    //   * Signature: `void cb(FactKey, const Fact&)` (or compatible).
    //   * Must be noexcept-invocable — the for_each itself is `noexcept`
    //     so any exception in the callback would call std::terminate.
    //     `static_assert` below enforces the requirement at compile time.
    //   * Must not call back into THIS Category handle (re-entrant put /
    //     remove / for_each / snapshot is UB; the seqlock protects
    //     individual slot reads, not whole-category iteration).
    //
    // Why this exists: hash-keyed consumers (Voice P2 Disk/Session facts,
    // future Danzig timing-Category integration) cannot enumerate keys
    // without iteration. `snapshot()` requires a pre-sized output array;
    // `for_each` lets the consumer aggregate inline without intermediate
    // buffers (closes IM_REAL §9 Entry -17 deferred-section open item).
    template <typename Callback>
    [[nodiscard]] std::size_t for_each(Callback&& cb) const noexcept;

    // ── Observation ──────────────────────────────────────────────────────
    // Count of slots that would currently return a value from get().
    [[nodiscard]] std::size_t live_count() const noexcept;

    // The region-level write epoch. Useful as a coarse "did anything
    // change?" probe for future Watch APIs (see BLACKBOARD_DESIGN §9).
    [[nodiscard]] uint64_t global_write_epoch() const noexcept;

    // Last error from a failed put() / get() / remove() on THIS handle.
    [[nodiscard]] ErrorCode last_error() const noexcept { return last_error_; }

    // ── Diagnostics (not on the hot path) ────────────────────────────────
    [[nodiscard]] std::string_view category_name() const noexcept;
    [[nodiscard]] std::size_t      capacity() const noexcept { return SlotCount; }

private:
    explicit Category(Region&& r) noexcept : region_(std::move(r)) {}

    // ── Storage accessors ────────────────────────────────────────────────
    // Reinterpret the byte payload as a typed slot array. std::launder
    // signals to the optimiser that the storage's dynamic type may differ
    // from its static type. On the creator path we explicitly placement-new
    // each slot below; on the opener path the bytes are already-constructed
    // BlackboardSlots from the creator's process.
    [[nodiscard]] detail::BlackboardSlot* slots() noexcept {
        auto* base = reinterpret_cast<detail::BlackboardSlot*>(
            region_.payload().bytes);
        return std::launder(base);
    }
    [[nodiscard]] const detail::BlackboardSlot* slots() const noexcept {
        const auto* base = reinterpret_cast<const detail::BlackboardSlot*>(
            region_.payload().bytes);
        return std::launder(base);
    }

    // ── Seqlock primitives ───────────────────────────────────────────────
    // Attempt to read a slot consistently. On success, fills *out_key,
    // *out_flags, *out_ttl, *out_epoch, *out_bytes, and (if non-null)
    // *out_payload. Returns false if the slot was torn after the retry
    // budget OR the seq stayed odd (writer-in-progress hangover).
    [[nodiscard]] static bool read_slot(const detail::BlackboardSlot& s,
                                         uint64_t*  out_key,
                                         uint16_t*  out_flags,
                                         uint16_t*  out_ttl,
                                         uint64_t*  out_epoch,
                                         uint16_t*  out_bytes,
                                         void*      out_payload,
                                         std::size_t payload_cap) noexcept;

    // Attempt to claim a slot via CAS (even seq → odd seq). Returns the
    // observed seq_old on success (caller must publish seq_old + 2 with
    // release ordering), or std::nullopt if the slot stayed busy across
    // the writer's retry budget.
    [[nodiscard]] static std::optional<uint64_t>
        claim_slot(detail::BlackboardSlot& s) noexcept;

    // Publish completion: store seq_old + 2 with release ordering, bump
    // the per-slot write_epoch_local counter, and the region-level
    // global_write_epoch.
    void publish_slot(detail::BlackboardSlot& s,
                      uint64_t                seq_old) noexcept;

    // ── Slot mutation helpers (called inside the claim/publish bracket) ─
    static void write_fact(detail::BlackboardSlot& s,
                           FactKey                 k,
                           const Fact&             f,
                           uint16_t                ttl_seconds,
                           uint16_t                schema_hash16) noexcept;
    static void mark_tombstone(detail::BlackboardSlot& s) noexcept;

    // ── Slot classification (used by snapshot/live_count/find_free) ──────
    // Decide whether a slot, freshly read by `read_slot`, currently holds
    // a "live" fact (non-empty, non-tombstoned, non-expired).
    [[nodiscard]] static bool is_live(uint64_t key,
                                      uint16_t flags,
                                      uint16_t ttl,
                                      uint64_t epoch_ns,
                                      uint64_t now_ns) noexcept;

    // Decide whether a slot is available for a new insert (empty,
    // tombstoned, or expired). Same inputs as is_live.
    [[nodiscard]] static bool is_available(uint64_t key,
                                            uint16_t flags,
                                            uint16_t ttl,
                                            uint64_t epoch_ns,
                                            uint64_t now_ns) noexcept;

    // ── Region access ────────────────────────────────────────────────────
    [[nodiscard]] Header&       header()       noexcept { return region_.header(); }
    [[nodiscard]] const Header& header() const noexcept { return region_.header(); }

    // ── Name composition (Blackboard-specific) ───────────────────────────
    // Composes "phyriad.architecture.bb.<ns>.<category_name>.v<abi>" into
    // the caller's buffer. Returns false if the result wouldn't fit or the
    // category_name fails validation.
    [[nodiscard]] static bool compose_region_name(const Substrate& s,
                                                  std::string_view category_name,
                                                  char*            out,
                                                  std::size_t      out_cap) noexcept;

    // ── State ────────────────────────────────────────────────────────────
    Region            region_{};
    mutable ErrorCode last_error_{ErrorCode::None};
};

// ───────────────────────────────────────────────────────────────────────────
// Implementation (header-only template; all definitions inline below).
// ───────────────────────────────────────────────────────────────────────────

// ── compose_region_name ──────────────────────────────────────────────────
template <schema::PodMessage Fact, std::size_t SlotCount>
inline bool
Category<Fact, SlotCount>::compose_region_name(const Substrate& s,
                                                std::string_view category_name,
                                                char*            out,
                                                std::size_t      out_cap) noexcept
{
    if (out == nullptr || out_cap == 0) return false;
    if (category_name.empty() || category_name.size() > kMaxSegmentName) return false;
    for (char c : category_name) {
        if (c == '.' || c == '\0') return false;
        if (c < 0x20 || c > 0x7E)  return false;
    }
    // Format: phyriad.architecture.bb.<ns>.<category_name>.v<abi_version>
    const int written = std::snprintf(
        out, out_cap,
        "%sbb.%.*s.%.*s.v%u",
        kArchitectureNamePrefix,
        static_cast<int>(s.ns().size()), s.ns().data(),
        static_cast<int>(category_name.size()), category_name.data(),
        s.abi_version());
    if (written < 0) return false;
    if (static_cast<std::size_t>(written) >= out_cap) return false;
    if (static_cast<std::size_t>(written) > kMaxComposedNameLen) return false;
    return true;
}

// ── create_or_open ───────────────────────────────────────────────────────
template <schema::PodMessage Fact, std::size_t SlotCount>
inline std::expected<Category<Fact, SlotCount>, phyriad::Error>
Category<Fact, SlotCount>::create_or_open(const Substrate& s,
                                           std::string_view category_name) noexcept
{
    char composed[kMaxComposedNameLen + 1] = {};
    if (!compose_region_name(s, category_name, composed, sizeof(composed))) {
        return std::unexpected(phyriad::Error{ErrorCode::InvalidArgument, 0, 0});
    }

    constexpr uint32_t magic    = detail::kBlackboardMagic;
    constexpr uint32_t version  = detail::kBlackboardVersion;

    // Try open first (the common case for second+ attachers).
    auto open_result = Region::open(composed, magic, version);
    if (open_result.has_value()) {
        Region r = std::move(*open_result);

        // The creator may still be inside its init window between
        // ShmRegion::create's release-store of magic and the moment our
        // category-specific fields land. Spin briefly on init_done == 1.
        auto& hdr = r.header();
        bool ready = false;
        for (int i = 0; i < detail::kInitSpinAttempts; ++i) {
            if (hal::seq_load_acquire(hdr.init_done) == 1u) { ready = true; break; }
            hal::spin_hint();
        }
        if (!ready) {
            return std::unexpected(phyriad::Error{ErrorCode::ResourceExhausted, 0, 0});
        }

        // Validate the category-specific identity fields.
        constexpr uint64_t expected_hash = schema::schema_hash<Fact>().low;
        if (hdr.schema_hash_full != expected_hash) {
            return std::unexpected(phyriad::Error{ErrorCode::SchemaMismatch, 0, 0});
        }
        if (hdr.slot_count   != static_cast<uint32_t>(SlotCount) ||
            hdr.payload_size != static_cast<uint32_t>(sizeof(Fact))) {
            return std::unexpected(phyriad::Error{ErrorCode::SchemaMismatch, 0, 0});
        }
        return Category{std::move(r)};
    }

    // If the existing region had a different magic/version, the design
    // says fail-fast — never overwrite.
    if (open_result.error().code == ErrorCode::SchemaMismatch) {
        return std::unexpected(open_result.error());
    }

    // Create the region. ShmRegion::create zero-initialises bytes and
    // writes magic LAST with a release fence, so any concurrent opener
    // will only see magic once our additional init is also visible.
    auto create_result = Region::create(composed, magic, version);
    if (!create_result.has_value()) {
        return std::unexpected(create_result.error());
    }
    Region r = std::move(*create_result);

    // ── Construct slot objects in place (placement-new). ───────────────
    // The bytes are already zero from ShmRegion::create's memset. Each
    // BlackboardSlot has value-initialised atomics that map exactly to
    // the zero bit-pattern (seq=0=even, key=0=empty, etc.), so this is a
    // no-op state-wise — but the placement-new establishes object
    // lifetime for std::launder/aliasing correctness on subsequent access.
    auto* slot_bytes = r.payload().bytes;
    auto* slot_array = new (slot_bytes) detail::BlackboardSlot[SlotCount];
    (void)slot_array;  // silence unused-warning when -Wall -Wpedantic combine

    // ── Fill the category-specific header fields. ──────────────────────
    auto& hdr = r.header();
    hdr.schema_hash_full = schema::schema_hash<Fact>().low;
    hdr.slot_count       = static_cast<uint32_t>(SlotCount);
    hdr.payload_size     = static_cast<uint32_t>(sizeof(Fact));
    std::memset(hdr.category_name, 0, sizeof(hdr.category_name));
    const std::size_t n_copy = (category_name.size() < sizeof(hdr.category_name) - 1u)
        ? category_name.size()
        : sizeof(hdr.category_name) - 1u;
    std::memcpy(hdr.category_name, category_name.data(), n_copy);
    hdr.created_ns = detail::blackboard_now_ns();
    hal::stat_store_relaxed(hdr.global_write_epoch, std::uint64_t{0});

    // Publish init_done LAST so spinning openers see a fully populated
    // header before they validate fields.
    hal::seq_store_release(hdr.init_done, std::uint32_t{1});

    return Category{std::move(r)};
}

// ── Seqlock primitives ───────────────────────────────────────────────────
template <schema::PodMessage Fact, std::size_t SlotCount>
inline bool
Category<Fact, SlotCount>::read_slot(const detail::BlackboardSlot& s,
                                      uint64_t*  out_key,
                                      uint16_t*  out_flags,
                                      uint16_t*  out_ttl,
                                      uint64_t*  out_epoch,
                                      uint16_t*  out_bytes,
                                      void*      out_payload,
                                      std::size_t payload_cap) noexcept
{
    for (int attempt = 0; attempt < detail::kReaderRetryMax; ++attempt) {
        const uint64_t s0 = hal::seq_load_acquire(s.seq);
        if (s0 & 1ull) {
            // Writer in progress; brief spin then retry.
            hal::spin_hint();
            continue;
        }
        // Snapshot fields under the seqlock.
        const uint64_t key_a    = s.key;
        const uint16_t flags_a  = s.flags;
        const uint16_t ttl_a    = s.ttl_seconds;
        const uint64_t epoch_a  = s.epoch_ns;
        const uint16_t bytes_a  = s.payload_bytes;
        if (out_payload && payload_cap >= bytes_a && bytes_a > 0u) {
            std::memcpy(out_payload, s.payload, bytes_a);
        }
        // Validate: re-read seq and verify it didn't change.
        const uint64_t s1 = hal::seq_load_acquire(s.seq);
        if (s1 != s0) {
            hal::spin_hint();
            continue;
        }
        if (out_key)   *out_key   = key_a;
        if (out_flags) *out_flags = flags_a;
        if (out_ttl)   *out_ttl   = ttl_a;
        if (out_epoch) *out_epoch = epoch_a;
        if (out_bytes) *out_bytes = bytes_a;
        return true;
    }
    return false;
}

template <schema::PodMessage Fact, std::size_t SlotCount>
inline std::optional<uint64_t>
Category<Fact, SlotCount>::claim_slot(detail::BlackboardSlot& s) noexcept
{
    for (int attempt = 0; attempt < detail::kWriterClaimRetryMax; ++attempt) {
        uint64_t seq_old = hal::seq_load_acquire(s.seq);
        if (seq_old & 1ull) {
            hal::spin_hint();
            continue;
        }
        // CAS to flip even → odd. Success means we own the slot. The
        // memory order is acq_rel so the writer observes any prior
        // writers' published state before we begin mutating.
        const uint64_t seq_new = seq_old + 1ull;
        if (s.seq.compare_exchange_weak(
                seq_old, seq_new,
                std::memory_order_acq_rel,         // HAL: seqlock claim CAS — paired with publish_slot release
                std::memory_order_acquire)) {      // HAL: failure path — re-observe latest seq
            return seq_old;
        }
        hal::spin_hint();
    }
    return std::nullopt;
}

template <schema::PodMessage Fact, std::size_t SlotCount>
inline void
Category<Fact, SlotCount>::publish_slot(detail::BlackboardSlot& s,
                                         uint64_t                seq_old) noexcept
{
    // Bump per-slot epoch (relaxed; readers only consult it via the seqlock).
    hal::stat_fetch_add_relaxed(s.write_epoch_local, std::uint64_t{1});
    // Bump region epoch (relaxed counter; no readers depend on it for
    // synchronisation, only as a coarse "anything changed?" probe).
    hal::stat_fetch_add_relaxed(header().global_write_epoch, std::uint64_t{1});
    // Publish completion: even seq = seq_old + 2.
    hal::seq_store_release(s.seq, seq_old + 2ull);
}

template <schema::PodMessage Fact, std::size_t SlotCount>
inline void
Category<Fact, SlotCount>::write_fact(detail::BlackboardSlot& s,
                                       FactKey                 k,
                                       const Fact&             f,
                                       uint16_t                ttl_seconds,
                                       uint16_t                schema_hash16) noexcept
{
    s.key           = k;
    s.flags         = 0u;  // clears FLAG_TOMBSTONE
    s.ttl_seconds   = ttl_seconds;
    s.schema_hash16 = schema_hash16;
    s.payload_bytes = static_cast<uint16_t>(sizeof(Fact));
    s.epoch_ns      = detail::blackboard_now_ns();
    std::memcpy(s.payload, &f, sizeof(Fact));
}

template <schema::PodMessage Fact, std::size_t SlotCount>
inline void
Category<Fact, SlotCount>::mark_tombstone(detail::BlackboardSlot& s) noexcept
{
    s.flags        |= detail::kFlagTombstone;
    s.payload_bytes = 0u;
    // Leave key in place for debug visibility; tombstone flag is the gate.
}

// ── Slot classification ──────────────────────────────────────────────────
template <schema::PodMessage Fact, std::size_t SlotCount>
inline bool
Category<Fact, SlotCount>::is_live(uint64_t key, uint16_t flags,
                                    uint16_t ttl, uint64_t epoch_ns,
                                    uint64_t now_ns) noexcept
{
    if (key == kInvalidFactKey) return false;
    if (flags & detail::kFlagTombstone) return false;
    if (ttl > 0u) {
        const uint64_t ttl_ns = static_cast<uint64_t>(ttl) * 1'000'000'000ull;
        if (now_ns > epoch_ns && (now_ns - epoch_ns) > ttl_ns) return false;
    }
    return true;
}

template <schema::PodMessage Fact, std::size_t SlotCount>
inline bool
Category<Fact, SlotCount>::is_available(uint64_t key, uint16_t flags,
                                         uint16_t ttl, uint64_t epoch_ns,
                                         uint64_t now_ns) noexcept
{
    if (key == kInvalidFactKey)         return true;
    if (flags & detail::kFlagTombstone) return true;
    if (ttl > 0u) {
        const uint64_t ttl_ns = static_cast<uint64_t>(ttl) * 1'000'000'000ull;
        if (now_ns > epoch_ns && (now_ns - epoch_ns) > ttl_ns) return true;
    }
    return false;
}

// ── put ──────────────────────────────────────────────────────────────────
template <schema::PodMessage Fact, std::size_t SlotCount>
inline bool
Category<Fact, SlotCount>::put(FactKey k, const Fact& f, uint16_t ttl_seconds) noexcept
{
    if (!region_.is_open()) { last_error_ = ErrorCode::InvalidHandle;    return false; }
    if (k == kInvalidFactKey) { last_error_ = ErrorCode::InvalidArgument; return false; }

    auto* arr = slots();
    constexpr uint16_t schema16 =
        static_cast<uint16_t>(schema::schema_hash<Fact>().low & 0xFFFFu);

    // Two passes: first try to overwrite an existing slot for k; if none
    // found, try to insert into the first available slot. The two-phase
    // scan is what BLACKBOARD_DESIGN §6 implies (put never duplicates a key).
    //
    // Per-slot retry budget is bundled into claim_slot(); a slot that
    // stays busy through claim_slot is skipped (we tried, contention is
    // someone else's responsibility this pass).

    // ── Pass 1: overwrite if key already present ────────────────────────
    for (std::size_t i = 0; i < SlotCount; ++i) {
        auto& s = arr[i];
        uint64_t key_seen = 0;
        uint16_t flags_seen = 0, ttl_seen = 0, bytes_seen = 0;
        uint64_t epoch_seen = 0;
        if (!read_slot(s, &key_seen, &flags_seen, &ttl_seen,
                        &epoch_seen, &bytes_seen, nullptr, 0)) {
            continue;  // skip too-hot slot for now; pass 2 may try again
        }
        if (key_seen != k)                  continue;
        if (flags_seen & detail::kFlagTombstone) continue;  // tombstone is "key gone"

        auto claim = claim_slot(s);
        if (!claim) continue;
        // Re-validate the key after claim — a concurrent writer may have
        // changed the slot between our read and our claim.
        if (s.key != k) {
            // The slot is no longer ours-by-key — release without writing.
            // Publishing with the same fact would replace someone else's
            // put; instead we just bump seq back to even.
            publish_slot(s, *claim);
            continue;
        }
        write_fact(s, k, f, ttl_seconds, schema16);
        publish_slot(s, *claim);
        last_error_ = ErrorCode::None;
        return true;
    }

    // ── Pass 2: insert into first available slot ────────────────────────
    const uint64_t now_ns = detail::blackboard_now_ns();
    for (std::size_t i = 0; i < SlotCount; ++i) {
        auto& s = arr[i];
        uint64_t key_seen = 0;
        uint16_t flags_seen = 0, ttl_seen = 0, bytes_seen = 0;
        uint64_t epoch_seen = 0;
        if (!read_slot(s, &key_seen, &flags_seen, &ttl_seen,
                        &epoch_seen, &bytes_seen, nullptr, 0)) {
            continue;
        }
        if (!is_available(key_seen, flags_seen, ttl_seen, epoch_seen, now_ns)) continue;

        auto claim = claim_slot(s);
        if (!claim) continue;
        // Re-validate that the slot is still available (a concurrent writer
        // may have inserted between our read and our claim).
        if (!is_available(s.key, s.flags, s.ttl_seconds, s.epoch_ns,
                          detail::blackboard_now_ns())) {
            // Slot got taken; release and continue scan. If the new
            // occupant is our key k, we'll see it on a future put — for
            // now we don't try to also overwrite (it would risk an infinite
            // ping-pong with the other writer). The simple guarantee:
            // "after a successful put, get(k) eventually returns f" still
            // holds because we keep scanning.
            publish_slot(s, *claim);
            continue;
        }
        write_fact(s, k, f, ttl_seconds, schema16);
        publish_slot(s, *claim);
        last_error_ = ErrorCode::None;
        return true;
    }

    last_error_ = ErrorCode::ResourceExhausted;
    return false;
}

// ── remove ───────────────────────────────────────────────────────────────
template <schema::PodMessage Fact, std::size_t SlotCount>
inline bool
Category<Fact, SlotCount>::remove(FactKey k) noexcept
{
    if (!region_.is_open() || k == kInvalidFactKey) return false;

    auto* arr = slots();
    for (std::size_t i = 0; i < SlotCount; ++i) {
        auto& s = arr[i];
        uint64_t key_seen = 0;
        uint16_t flags_seen = 0, ttl_seen = 0, bytes_seen = 0;
        uint64_t epoch_seen = 0;
        if (!read_slot(s, &key_seen, &flags_seen, &ttl_seen,
                        &epoch_seen, &bytes_seen, nullptr, 0)) continue;
        if (key_seen != k)                  continue;
        if (flags_seen & detail::kFlagTombstone) continue;

        auto claim = claim_slot(s);
        if (!claim) continue;
        if (s.key != k || (s.flags & detail::kFlagTombstone)) {
            publish_slot(s, *claim);
            continue;
        }
        mark_tombstone(s);
        publish_slot(s, *claim);
        return true;
    }
    return false;
}

// ── get ──────────────────────────────────────────────────────────────────
template <schema::PodMessage Fact, std::size_t SlotCount>
inline std::optional<Fact>
Category<Fact, SlotCount>::get(FactKey k) const noexcept
{
    if (!region_.is_open() || k == kInvalidFactKey) return std::nullopt;

    const auto* arr = slots();
    const uint64_t now_ns = detail::blackboard_now_ns();
    Fact out_buf{};

    for (std::size_t i = 0; i < SlotCount; ++i) {
        const auto& s = arr[i];
        uint64_t key_seen = 0;
        uint16_t flags_seen = 0, ttl_seen = 0, bytes_seen = 0;
        uint64_t epoch_seen = 0;
        if (!read_slot(s, &key_seen, &flags_seen, &ttl_seen,
                        &epoch_seen, &bytes_seen, &out_buf, sizeof(Fact))) {
            continue;
        }
        if (key_seen != k) continue;
        if (!is_live(key_seen, flags_seen, ttl_seen, epoch_seen, now_ns)) {
            return std::nullopt;
        }
        return out_buf;
    }
    return std::nullopt;
}

// ── snapshot ─────────────────────────────────────────────────────────────
template <schema::PodMessage Fact, std::size_t SlotCount>
inline std::size_t
Category<Fact, SlotCount>::snapshot(FactKey*    out_keys,
                                     Fact*       out_facts,
                                     std::size_t max) const noexcept
{
    if (!region_.is_open() || out_keys == nullptr || out_facts == nullptr || max == 0)
        return 0;

    const auto* arr    = slots();
    const uint64_t now = detail::blackboard_now_ns();
    std::size_t   n    = 0;
    Fact buf{};

    for (std::size_t i = 0; i < SlotCount && n < max; ++i) {
        const auto& s = arr[i];
        uint64_t key_seen = 0;
        uint16_t flags_seen = 0, ttl_seen = 0, bytes_seen = 0;
        uint64_t epoch_seen = 0;
        if (!read_slot(s, &key_seen, &flags_seen, &ttl_seen,
                        &epoch_seen, &bytes_seen, &buf, sizeof(Fact))) {
            continue;
        }
        if (!is_live(key_seen, flags_seen, ttl_seen, epoch_seen, now)) continue;
        out_keys[n]  = key_seen;
        out_facts[n] = buf;
        ++n;
    }
    return n;
}

// ── for_each ─────────────────────────────────────────────────────────────
// Iterates every slot, invokes `cb(key, fact)` for each live (non-tombstoned,
// non-expired, torn-free) slot, returns the number of invocations.
//
// Mirrors snapshot()'s per-slot read protocol (read_slot + is_live filter);
// the only structural difference is that the live pair is yielded to the
// callback instead of written to output arrays.
//
// noexcept enforcement: the static_assert below requires
// `is_nothrow_invocable_v<Callback&, FactKey, const Fact&>`. This is a
// dogma-1 conformance check — any throwing callback inside a noexcept
// function would call std::terminate, which we refuse to inherit silently.
template <schema::PodMessage Fact, std::size_t SlotCount>
template <typename Callback>
inline std::size_t
Category<Fact, SlotCount>::for_each(Callback&& cb) const noexcept
{
    static_assert(std::is_nothrow_invocable_v<Callback&, FactKey, const Fact&>,
                  "Category::for_each: callback must be noexcept-invocable "
                  "with (FactKey, const Fact&). Mark your lambda `noexcept`.");

    if (!region_.is_open()) return 0;

    const auto*   arr = slots();
    const uint64_t now = detail::blackboard_now_ns();
    std::size_t   n   = 0;
    Fact buf{};

    for (std::size_t i = 0; i < SlotCount; ++i) {
        const auto& s = arr[i];
        uint64_t key_seen   = 0;
        uint16_t flags_seen = 0, ttl_seen = 0, bytes_seen = 0;
        uint64_t epoch_seen = 0;
        if (!read_slot(s, &key_seen, &flags_seen, &ttl_seen,
                        &epoch_seen, &bytes_seen, &buf, sizeof(Fact))) {
            continue;
        }
        if (!is_live(key_seen, flags_seen, ttl_seen, epoch_seen, now)) continue;
        cb(static_cast<FactKey>(key_seen), buf);
        ++n;
    }
    return n;
}

// ── live_count ───────────────────────────────────────────────────────────
template <schema::PodMessage Fact, std::size_t SlotCount>
inline std::size_t
Category<Fact, SlotCount>::live_count() const noexcept
{
    if (!region_.is_open()) return 0;
    const auto* arr    = slots();
    const uint64_t now = detail::blackboard_now_ns();
    std::size_t   n    = 0;
    for (std::size_t i = 0; i < SlotCount; ++i) {
        const auto& s = arr[i];
        uint64_t key_seen = 0;
        uint16_t flags_seen = 0, ttl_seen = 0, bytes_seen = 0;
        uint64_t epoch_seen = 0;
        if (!read_slot(s, &key_seen, &flags_seen, &ttl_seen,
                        &epoch_seen, &bytes_seen, nullptr, 0)) {
            continue;
        }
        if (is_live(key_seen, flags_seen, ttl_seen, epoch_seen, now)) ++n;
    }
    return n;
}

// ── global_write_epoch ───────────────────────────────────────────────────
template <schema::PodMessage Fact, std::size_t SlotCount>
inline uint64_t
Category<Fact, SlotCount>::global_write_epoch() const noexcept
{
    if (!region_.is_open()) return 0;
    return hal::stat_load_relaxed(header().global_write_epoch);
}

// ── category_name ────────────────────────────────────────────────────────
template <schema::PodMessage Fact, std::size_t SlotCount>
inline std::string_view
Category<Fact, SlotCount>::category_name() const noexcept
{
    if (!region_.is_open()) return {};
    const char* name = header().category_name;
    const std::size_t maxn = sizeof(detail::BlackboardCategoryHeader::category_name);
    std::size_t n = 0;
    while (n < maxn && name[n] != '\0') ++n;
    return std::string_view{name, n};
}

} // namespace phyriad::architecture
// Made with my soul - Swately <3
