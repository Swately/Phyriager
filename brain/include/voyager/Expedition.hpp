// apps/voyager_agent/include/voyager/Expedition.hpp
// MP-6 · EXPEDITION (directed long-range exploration toward biomes + structures) — a PURE decision
// function, the LATE / PROGRESSION layer ABOVE ExploreDrive. (PHYRIAGER_LOOPS_MASTER_PLAN §2 pattern;
// PHYRIAGER_MP6_EXPLORATION_HANDOFF deliverable.)
//
// Same shape as Shelter / SurvivalVitals / Combat: read the HONEST perception (own HUD + SEEN
// entities + the current biome string) + a tiny state (current directed target + a visited-set),
// return the single expedition act this tick. The supervisor wires the LOCOMOTION (the (tx,tz)
// waypoint feeds the SAME B1 nav / ExploreDrive seam ExploreDrive already feeds), the chest
// interaction (LootStructure → the Interact primitive on an OPENED container only), and the arbiter
// ordering. This module touches NO sibling / brain / contract / MaintenanceGoals file.
//
// LOWEST priority on the roadmap: expedition serves PROGRESSION, not day-to-day sustenance. Its
// urgency (expedition_urg::EXPEDITION = 11) sits BELOW every sustenance loop and survival threat,
// just ABOVE plain idle Explore (arb::VAL_EXPLORE = 10) — directed wandering beats aimless wandering,
// but food / gear / base / any hazard always win. The function ALSO self-gates: it returns None
// unless the agent is already self-sustaining (food + gear + base + health), so it only ever fills
// genuinely SAFE time even before the arbiter sees it.
//
// Honesty (master-plan §0, operator-vetoed): travels + perceives ONLY what is seen — the CURRENT
// biome (F3 screen), SEEN entities, and DURABLY-remembered places (LandmarkMemory: things actually
// perceived & stored, never an X-ray). No map reveal, no omniscient biome/structure targeting:
// "SeekBiome" heads out on a rotating long-range compass to DISCOVER a wanted biome (the agent cannot
// know where one is). Loot is emitted only on ARRIVAL at a structure; the actual taking is the
// brain's chest interaction, which honestly works only on an OPENED container.
//
// SCOPE — Nether / End are EXPLICITLY OUT OF SCOPE here (portals, dimensions, combat tiers are a
// large separate MP). This module is the Overworld BRIDGE toward those arcs, not the arcs themselves.
//
// Dogmas: D-2 zero-alloc per tick (pure, no heap — measured in the test); D-4 fixed-cap loops (the
// entity fan + the kVisitedCap visited-ring); D-7 noexcept; D-8 POD decision struct.
#pragma once
#include "voyager/ShmChannels.hpp"     // shm::RawPerception (biome, entities[], vitals/caps)
#include "voyager/LandmarkMemory.hpp"  // REUSE: recall remembered structures + the home base
#include "voyager/ExploreDrive.hpp"    // REUSE: the rotating-compass fan-out for the SeekBiome leg

#include <cstdint>
#include <type_traits>

namespace phyriad::voyager {

// ── Proposed arbiter urgency (master-plan §4). The supervisor adopts it into arb:: as URG_EXPEDITION.
// Placement: BELOW every sustenance loop + survival threat and just ABOVE aimless idle-explore:
//   … > arb::URG_HUNGER(25) > arb::URG_SEEK_FOOD(12) > EXPEDITION(11) > arb::VAL_EXPLORE(10).
// A directed expedition outranks idle wandering but yields to the first whiff of hunger / a hazard /
// any maintenance goal — exactly "fill the safe time, never override sustenance".
namespace expedition_urg {
inline constexpr float EXPEDITION = 11.0f;
} // namespace expedition_urg

// ── Thresholds (handoff behaviour: "only when the agent is otherwise self-sustaining"). ───────────
namespace expedition_th {
inline constexpr std::uint8_t kFoodSatisfied   = 17u;    // hunger bar this high (well-fed) …
inline constexpr float        kHealthSatisfied = 18.0f;  // … and healthy (else survival owns the tick)
inline constexpr float        kSeekFar         = 96.0f;  // long-range leg to DISCOVER a new biome (≈ render dist)
inline constexpr float        kLocalSeek       = 32.0f;  // already in a wanted biome → local structure sweep
inline constexpr float        kStructRecall    = 96.0f;  // recall a remembered Structure within render range
inline constexpr float        kHomeRecall      = 256.0f; // the home base may be far
inline constexpr float        kArrive          = 3.0f;   // within this of a target = arrived
inline constexpr std::int32_t kVisitRadius     = 8;      // block-coarse dedup radius (one visit per structure)
} // namespace expedition_th

enum class ExpeditionAct : std::uint8_t { None, SeekBiome, ApproachStructure, LootStructure, MarkAndReturn };

[[nodiscard]] const char* expedition_act_name(ExpeditionAct a) noexcept;

// POD decision (D-8). Default = no expedition this tick. Field order matches the handoff seam.
struct ExpeditionDecision {
    ExpeditionAct act     = ExpeditionAct::None;
    float         urgency = 0.0f;          // expedition_urg::EXPEDITION (arb scale); 0 = None
    float         tx = 0.0f, tz = 0.0f;    // directed waypoint (world XZ) → feeds ExploreDrive / the nav
};
static_assert(std::is_trivially_copyable_v<ExpeditionDecision>,
              "ExpeditionDecision must be a trivially-copyable POD (D-8)");

// State (no globals — the caller owns it). Holds the in-flight directed target, the visited-set, and
// the reused ExploreDrive compass. The supervisor populates the config pointers; the TEST seeds them.
struct ExpeditionState {
    // REUSE: ExploreDrive's rotating 8-point compass + reach/stall re-pick drive the SeekBiome leg.
    ExploreState          seek;

    // REUSE: LandmarkMemory — recall remembered structures (ApproachStructure) + the home base
    // (MarkAndReturn). nullptr = no durable recall (the entity-signal + SeekBiome paths still work).
    const LandmarkMemory* places = nullptr;

    // Wanted-biome config: substrings matched against p.biome (honest — only the CURRENT biome is
    // known; this only chooses leg LENGTH, never a heading toward an unseen biome). nullptr = none.
    const char* const*    wanted_biomes = nullptr;
    std::uint16_t         n_wanted = 0u;

    // Structure-signal entity category (e.g. a villager → a village). 0 = DISABLED. The landed
    // contract cannot tell a villager from a cow (both ent::PASSIVE), so this stays config-gated to
    // avoid a cow==village false positive; the supervisor sets the real id once the §1d perception
    // bump lands an ent::VILLAGER. See the report's scope note.
    std::uint16_t         structure_ent_cat = 0u;

    // In-flight directed target (committed across ticks so the agent WALKS there, not re-rolls it).
    bool                  has_target = false;
    ExpeditionAct         phase      = ExpeditionAct::None;  // ApproachStructure | MarkAndReturn in flight
    float                 tx = 0.0f, tz = 0.0f;

    // Visited-set: a fixed-cap ring of block-coarse (x,z) so a looted/visited target is NOT re-picked.
    static constexpr int  kVisitedCap = 32;
    std::int32_t          vis_x[kVisitedCap] = {};
    std::int32_t          vis_z[kVisitedCap] = {};
    int                   n_visited = 0;
    int                   vis_head  = 0;     // ring write cursor (evict oldest when full)
};

// Pure, noexcept, zero-alloc. Returns the expedition act this tick (None unless self-sustaining).
[[nodiscard]] ExpeditionDecision expedition_decide(const shm::RawPerception& p,
                                                   ExpeditionState& st) noexcept;

} // namespace phyriad::voyager

// ── OPTIONAL maintenance-goal registry (master-plan §1a/§2 export seam). ──────────────────────────
// Expedition contributes NO standing item-stock goal: it is a low-urgency DRIVE wired straight into
// the arbiter at expedition_urg::EXPEDITION, not a "keep N of item X" loop. The registry is therefore
// intentionally EMPTY (nullptr / 0) — provided only for symmetry so the supervisor can concatenate it
// alongside the other loops' registries without a special case.
//
// We INCLUDE (never edit) the supervisor-owned MaintenanceGoals.hpp, per the handoff — but guard it
// with __has_include so this module COMPILES and `ctest -L voyager` stays GREEN before the wave-1
// spine lands. Once the supervisor lands MaintenanceGoals.hpp, the export activates automatically.
#if defined(__has_include)
#  if __has_include("voyager/MaintenanceGoals.hpp")
#    include "voyager/MaintenanceGoals.hpp"
#    define PHYRIAGER_EXPEDITION_HAVE_MAINTENANCE_GOALS 1
#  endif
#endif

#ifdef PHYRIAGER_EXPEDITION_HAVE_MAINTENANCE_GOALS
namespace phyriad::voyager {
inline constexpr const MaintenanceGoal* kExpeditionGoals     = nullptr;  // no standing item goal
inline constexpr int                    kExpeditionGoalCount = 0;
} // namespace phyriad::voyager
#endif
// Made with my soul - Swately <3
