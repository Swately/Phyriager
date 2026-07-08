// framework/architecture/include/phyriad/architecture/Segment.hpp
// L1 — typed SHM region under a Substrate's naming convention.
//
// `Segment<H, P>` wraps `ipc::ShmRegion<H, P>` and composes the SHM-region
// name from the Substrate's (namespace, abi_version) + the caller-provided
// segment name. All actual seqlock + read/write guard semantics come from
// the wrapped `ipc::ShmRegion`; this header adds NO new mechanism, just the
// uniform naming.
//
// The wrapped ShmRegion's lifecycle methods (create / open) are exposed
// here via `create_or_open` which tries open first (faster, common case)
// and falls back to create. Both are returned as `std::expected` per
// dogma 7.
//
// Design rationale: see docs/planning/ARCHITECTURE_IMPLEMENTATION_STRATEGIES.md §1.2.
//
#pragma once

#include <phyriad/architecture/Substrate.hpp>
#include <phyriad/ipc/ShmRegion.hpp>
#include <phyriad/schema/Error.hpp>

#include <cstdint>
#include <expected>
#include <string_view>
#include <utility>

namespace phyriad::architecture {

template <ipc::ShmHeaderConcept Header, typename Payload>
class Segment {
public:
    // Create-or-open semantics: tries open first, falls back to create on
    // failure. Caller provides the magic that identifies the schema —
    // typically `static_cast<uint32_t>(schema::schema_hash<Payload>().low &
    // 0xFFFFFFFFu)` so the magic moves with the payload type.
    //
    // Failure modes:
    //   - `InvalidArgument` if the segment name is invalid (per
    //     Substrate::compose_segment_name).
    //   - `SchemaMismatch` if a region with this name already exists at a
    //     different magic or version.
    //   - `ShmOpenFailed` for OS-level errors.
    [[nodiscard]] static std::expected<Segment, phyriad::Error>
    create_or_open(const Substrate& substrate,
                   std::string_view segment_name,
                   uint32_t         magic) noexcept;

    Segment(Segment&& other) noexcept = default;
    Segment& operator=(Segment&& other) noexcept = default;
    Segment(const Segment&)            = delete;
    Segment& operator=(const Segment&) = delete;
    ~Segment()                          = default;

    // ── Region access ────────────────────────────────────────────────────
    // All actual SHM semantics live in the wrapped ShmRegion. We expose it
    // by reference so the caller can use ShmRegion's begin_write() /
    // try_read_consistent() / header() / payload() directly.
    [[nodiscard]] ipc::ShmRegion<Header, Payload>& region() noexcept {
        return region_;
    }
    [[nodiscard]] const ipc::ShmRegion<Header, Payload>& region() const noexcept {
        return region_;
    }

    [[nodiscard]] bool is_open() const noexcept { return region_.is_open(); }
    [[nodiscard]] bool is_owner() const noexcept { return region_.is_owner(); }

private:
    explicit Segment(ipc::ShmRegion<Header, Payload>&& r) noexcept
        : region_(std::move(r)) {}

    ipc::ShmRegion<Header, Payload> region_;
};

// ── Out-of-class definitions ─────────────────────────────────────────────

template <ipc::ShmHeaderConcept Header, typename Payload>
[[nodiscard]] std::expected<Segment<Header, Payload>, phyriad::Error>
Segment<Header, Payload>::create_or_open(const Substrate& substrate,
                                          std::string_view segment_name,
                                          uint32_t         magic) noexcept
{
    char composed[kMaxComposedNameLen + 1] = {};
    if (!substrate.compose_segment_name(segment_name, composed, sizeof(composed))) {
        return std::unexpected(phyriad::Error{
            ErrorCode::InvalidArgument, 0, 0});
    }

    // Try open first.
    auto open_result = ipc::ShmRegion<Header, Payload>::open(
        composed, magic, substrate.abi_version());
    if (open_result.has_value()) {
        return Segment<Header, Payload>{std::move(*open_result)};
    }

    // If open failed for any reason except SchemaMismatch, try create.
    // SchemaMismatch means the region exists but with a different
    // magic/version — that is a real failure, surface it.
    if (open_result.error().code == ErrorCode::SchemaMismatch) {
        return std::unexpected(open_result.error());
    }

    auto create_result = ipc::ShmRegion<Header, Payload>::create(
        composed, magic, substrate.abi_version());
    if (!create_result.has_value()) {
        return std::unexpected(create_result.error());
    }
    return Segment<Header, Payload>{std::move(*create_result)};
}

} // namespace phyriad::architecture
// Made with my soul - Swately <3
