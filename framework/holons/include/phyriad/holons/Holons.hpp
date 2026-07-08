// framework/holons/include/phyriad/holons/Holons.hpp
// phyriad::holons — umbrella include for the holons pillar.
//
// holons is the fourth and last core pillar of Phyriad (FOUNDATION §0.3): it
// turns each pool worker into a HOLON — single and multiple at once — that
// co-executes a DIVISIBLE unit of work through a SHARED MIND in shared memory,
// with the split granularity sized dynamically from the stigmergic load field.
// Work-ASSIST, not work-steal: finished workers contribute "four hands" to a
// live unit instead of idling.
//
// Public artifacts (FOUNDATION §8.5):
//   Cooperation<T,N>     — the shared-mind artifact (Cooperation.hpp)
//   SplittableRange      — the claimable index space (SplittableRange.hpp)
//   GranularityPolicy /
//     LoadSnapshot /
//     seed_fragments /
//     claim_chunk        — the dynamic granularity controller (Granularity.hpp)
//   claim_loop<T,N>      — the work-assist trampoline (ClaimLoop.hpp)
//   DivisibleUnit<T,N>   — caller-owned unit + reduced result (DivisibleUnit.hpp)
//   make_divisible       — the ergonomic builder (Holons_make.hpp)
//
// The pool-side entry point PoolRuntime::try_submit_divisible lives in the pool
// pillar (it evolves pool — STRATEGIES §7); include <phyriad/pool/PoolRuntime.hpp>
// to submit a unit. This umbrella is the artifact layer, usable standalone.
#pragma once
#include "Cooperation.hpp"
#include "SplittableRange.hpp"
#include "Granularity.hpp"
#include "ClaimLoop.hpp"
#include "DivisibleUnit.hpp"
#include "Holons_make.hpp"
#include "detail/Resolve.hpp"
// Made with my soul - Swately <3
