// framework/architecture/include/phyriad/architecture/detail/BlackboardDetail.hpp
// L2b (P2) — internal POD layout for the Blackboard category.
//
// Refines BLACKBOARD_DESIGN.md §5 byte layout to be expressible as a
// (Header, Payload) pair compatible with `ipc::ShmRegion<H, P>`:
//
//   ┌─ BlackboardCategoryHeader  (128 B) ─ satisfies ipc::ShmHeaderConcept
//   │     magic + version + seq + agent_pid (required by the concept) +
//   │     schema_hash_full + slot_count + payload_size + category_name +
//   │     created_ns + global_write_epoch + init_done + pad
//   ├─ BlackboardPayload<SlotCount> (SlotCount × 256 B) ─ raw byte storage
//   │     reinterpreted as `BlackboardSlot[SlotCount]`. We use raw bytes
//   │     because `BlackboardSlot` contains std::atomic<...> members and
//   │     is therefore NOT `is_trivially_copyable_v`, which the
//   │     `ipc::ShmRegion` Payload static_assert requires. The byte buffer
//   │     is `alignas(128)` so the reinterpret is well-aligned.
//
// Note on the region-level `seq` field: `ipc::ShmHeaderConcept` requires
// `std::atomic<uint32_t> seq` for the SWMR seqlock pattern that
// `ipc::ShmRegion::begin_write()` / `try_read_consistent()` use.
// Blackboard does NOT use that pattern (it has per-slot seqlocks for
// multi-writer concurrency), so the region-level `seq` stays at zero for
// the lifetime of the region. It is present only to satisfy the concept.
//
// The `init_done` flag distinguishes "ShmRegion::create wrote magic" from
// "Blackboard's per-category init finished". A late opener may observe
// magic==set before our category-name / schema_hash_full fields land;
// open() spins briefly on init_done==1 before validating the rest.
//
// Design rationale: see docs/planning/BLACKBOARD_DESIGN.md §5 + §3.6 + §7.
//
#pragma once

#include <phyriad/hal/Cacheline.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace phyriad::architecture::detail {

// ── Per-region constants (BLACKBOARD_DESIGN.md §5.3 + §5.4) ──────────────
inline constexpr uint32_t kBlackboardMagic   = 0x424C4243u;  // "BLBC"
inline constexpr uint32_t kBlackboardVersion = 1u;

// ── Per-slot constants (BLACKBOARD_DESIGN.md §5.1 + §5.2) ────────────────
inline constexpr std::size_t kSlotAlign       = 128u;  // == hal::kDestructivePad on x86_64
inline constexpr std::size_t kSlotPayloadMax  = 128u;
inline constexpr std::size_t kSlotSize        = 256u;  // header (128) + payload (128)

inline constexpr uint16_t kFlagTombstone = 1u << 0;
inline constexpr uint16_t kFlagPinned    = 1u << 1;

// ── Seqlock retry bounds (BLACKBOARD_DESIGN.md §7.1 / §7.2) ──────────────
inline constexpr int kReaderRetryMax       = 3;
inline constexpr int kWriterClaimRetryMax  = 8;

// ── Initialization handshake bound (creator vs. early opener race) ───────
inline constexpr int kInitSpinAttempts = 16384;  // ~ a few hundred µs on x86

// ───────────────────────────────────────────────────────────────────────────
// Per-slot record. 256 B exact (128 B header + 128 B payload).
//
// Header layout matches BLACKBOARD_DESIGN.md §5.1 byte-for-byte; the
// payload aligns to its own cache line so seqlock-protected fields aren't
// evicted by payload reads.
// ───────────────────────────────────────────────────────────────────────────
struct alignas(kSlotAlign) BlackboardSlot {
    // ── Header (first 128 B / 1 cache line) ─────────────────────────────
    std::atomic<uint64_t> seq;                //   8 — even = consistent, odd = mid-write
    uint64_t              epoch_ns;           //   8 — write timestamp (wall-clock ns)
    uint64_t              key;                //   8 — FactKey; 0 == empty slot
    uint16_t              schema_hash16;      //   2 — lower 16 bits of category's schema_hash
    uint16_t              ttl_seconds;        //   2 — 0 == no TTL
    uint16_t              flags;              //   2 — FLAG_TOMBSTONE | FLAG_PINNED
    uint16_t              payload_bytes;      //   2 — actual fact bytes (≤ kSlotPayloadMax)
    std::atomic<uint64_t> write_epoch_local;  //   8 — per-slot write counter (Watch API hook)
    uint8_t               reserved_hdr[88];   //  88 — pad header to 128 B

    // ── Payload (second 128 B / 1 cache line) ───────────────────────────
    alignas(kSlotAlign)
    uint8_t               payload[kSlotPayloadMax];
};
static_assert(sizeof(BlackboardSlot)  == kSlotSize,  "BlackboardSlot must be exactly 256 B");
static_assert(alignof(BlackboardSlot) == kSlotAlign, "BlackboardSlot must be 128-aligned");
static_assert(std::is_standard_layout_v<BlackboardSlot>,
              "BlackboardSlot must be standard-layout for SHM placement");

// ───────────────────────────────────────────────────────────────────────────
// Per-category header. 128 B exact. Satisfies ipc::ShmHeaderConcept.
//
// The `seq` and `agent_pid` fields are mandated by the concept; Blackboard
// itself never uses `seq` (per-slot seqlocks cover all concurrency). The
// concept-required atomics are kept here to allow `ipc::ShmRegion<H, P>`
// to back the storage.
// ───────────────────────────────────────────────────────────────────────────
struct alignas(kSlotAlign) BlackboardCategoryHeader {
    // ── Concept-required fields (ipc::ShmHeaderConcept) ─────────────────
    uint32_t              magic;              //   4 — kBlackboardMagic; written LAST by ShmRegion::create
    uint32_t              version;            //   4 — kBlackboardVersion
    std::atomic<uint32_t> seq;                //   4 — unused by Blackboard; left at 0
    std::atomic<uint32_t> agent_pid;          //   4 — creator pid (set by ShmRegion::create)

    // ── Blackboard-specific identity + capacity ─────────────────────────
    uint64_t              schema_hash_full;   //   8 — schema::schema_hash<Fact>().low
    uint32_t              slot_count;         //   4 — SlotCount template parameter
    uint32_t              payload_size;       //   4 — sizeof(Fact)
    char                  category_name[64];  //  64 — for debug + naming

    // ── Mutable counters + handshake ────────────────────────────────────
    uint64_t              created_ns;         //   8 — region create timestamp (wall clock)
    std::atomic<uint64_t> global_write_epoch; //   8 — bumped on every successful put
    std::atomic<uint32_t> init_done;          //   4 — 1 == creator finished init; openers spin on this
    uint8_t               reserved[12];       //  12 — pad to 128 B
};
static_assert(sizeof(BlackboardCategoryHeader)  == 128u,
              "BlackboardCategoryHeader must be exactly 128 B");
static_assert(alignof(BlackboardCategoryHeader) == kSlotAlign,
              "BlackboardCategoryHeader must be 128-aligned");
static_assert(std::is_standard_layout_v<BlackboardCategoryHeader>,
              "BlackboardCategoryHeader must be standard-layout for SHM");

// ───────────────────────────────────────────────────────────────────────────
// Raw-byte payload sized for SlotCount BlackboardSlot records.
//
// We use a byte array (not BlackboardSlot[SlotCount]) so the Payload is
// `is_trivially_copyable_v`, satisfying `ipc::ShmRegion::create_or_open`'s
// static_assert. Callers reinterpret_cast through a typed pointer; the
// `alignas(kSlotAlign)` guarantees the cast is well-aligned.
// ───────────────────────────────────────────────────────────────────────────
template <std::size_t SlotCount>
struct alignas(kSlotAlign) BlackboardPayload {
    static_assert(SlotCount > 0u && SlotCount <= 4096u,
                  "BlackboardPayload: SlotCount must be in (0, 4096]");
    alignas(kSlotAlign) std::byte bytes[SlotCount * kSlotSize];
};

// ── Sanity-check the storage size for the default 64-slot category. ──────
static_assert(sizeof(BlackboardCategoryHeader) +
                  sizeof(BlackboardPayload<64>) == 128u + 64u * 256u,
              "Blackboard region for 64 slots must be 16 512 bytes");

// ── Helper: wall-clock now in nanoseconds (cross-process comparable). ────
// Used for slot.epoch_ns and TTL checks. Wall clock (not steady_clock) so
// the value is meaningful across attached processes.
[[nodiscard]] inline uint64_t blackboard_now_ns() noexcept {
    // <chrono> pulled in only inside the inline body to keep the header light.
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<nanoseconds>(
            system_clock::now().time_since_epoch()).count());
}

} // namespace phyriad::architecture::detail
// Made with my soul - Swately <3
