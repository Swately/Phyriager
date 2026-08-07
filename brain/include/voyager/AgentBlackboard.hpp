// apps/voyager_agent/include/voyager/AgentBlackboard.hpp
// The Phyriager agent's shared coordination channel (holonic fleet, Stage 1).
//
// Several brains (holons) drive ONE Minecraft body. Rather than one monolithic planner,
// each holon owns a role and they coordinate through this shared blackboard — the
// Phyriad philosophy: every holon is "aware" of what the others post. A fast Reflex
// holon (rule-based, every tick) writes threats + movement overrides; the slow LLM
// Planner/Navigator reads them (so it reasons with that awareness) and writes the goal.
// A Verifier holon reads bb.expectation (committed by the planner) and writes bb.verdict
// + bb.last_outcome so the goal ladder advances only on verified Success.
//
// Stage 1 keeps this as a plain in-brain struct (the holons live in phyriager_brain.exe).
// A later stage lifts it onto the substrate's Blackboard/Pheromone primitives + a
// Holarchy of HolonLogics — VoyagerPlannerLogic already declares the HolonLogic type
// lists for exactly that. This is the holonic PATTERN; the formal substrate wiring is next.
#pragma once
#include <cstdint>

namespace phyriad::voyager {

// ── FR-PHYRIAGER-1: Outcome-Verification Holon ──────────────────────────────────
// POD types for the planner↔verifier contract. D-8: standard-layout + trivially-copyable
// (kept SHM-ready even though currently in-process).

// What outcome a committed action expects to observe in HONEST perception. POD.
enum class ExpectKind : std::uint8_t {
    None = 0,
    InvCategoryDelta,  // inventory count of `cat` rises by >= amount (got a resource)
    CapGained,         // a vitals.caps bit (`cat` = the bit) appears (crafted/placed/obtained)
    BlockCleared,      // the block at the targeted ray turns AIR (mined/broke through)
    Reached,           // player within `amount` blocks of (tx,tz)
    VitalRestored,     // food rises by >= amount (ate)
};
enum class Verdict : std::uint8_t { Pending = 0, Success = 1, Fail = 2 };

struct Expectation {                 // declared by the planner with each action
    ExpectKind    kind   = ExpectKind::None;
    std::uint16_t cat    = 0;        // item category (InvCategoryDelta) or caps bit (CapGained)
    float         amount = 0.0f;     // threshold: delta count / radius / vital points
    float         tx = 0.0f, tz = 0.0f;  // target (BlockCleared / Reached)
};

// ── Hazards the Reflex holon can raise. Ordered loosely by reaction priority. ────
enum class Threat : std::uint8_t {
    None       = 0,
    WaterStuck = 1,   // swimming in place — escape to land
    Lava       = 2,   // lava adjacent — back off
    Creeper    = 3,   // creeper close — flee (it explodes)
    Hostile    = 4,   // hostile mob close
    LowHealth  = 5,   // health critical
    Stuck      = 6,   // no progress on land (wall/dune/ledge) — turn and re-route
    Drowning   = 7,   // air running out underwater — surface NOW (life-threatening)
};

[[nodiscard]] inline const char* threat_name(Threat t) noexcept {
    switch (t) {
        case Threat::WaterStuck: return "water_stuck";
        case Threat::Lava:       return "lava";
        case Threat::Creeper:    return "creeper";
        case Threat::Hostile:    return "hostile";
        case Threat::LowHealth:  return "low_health";
        case Threat::Stuck:      return "stuck";
        case Threat::Drowning:   return "drowning";
        default:                 return "none";
    }
}

// ── Weighted arbitration (the equilibrium a real player strikes) ─────────────────
// The Reflex holon does NOT win by fiat. It overrides the Planner only when its threat
// URGENCY exceeds the VALUE of what the Planner is currently doing. So the agent endures
// a brief, safe nuisance (a momentary stuck) to finish something worthwhile (chopping a
// tree) — "it's worth being stuck a moment to reach a goal" — but always drops everything
// to avoid death (drowning, lava, low health). Tune the trade-offs in ONE place here.
namespace arb {
// Action values — how worthwhile the Planner's current action is (higher = harder to stop).
inline constexpr float VAL_IDLE      = 0.0f;
inline constexpr float VAL_LOOK      = 5.0f;
inline constexpr float VAL_EXPLORE   = 10.0f;
inline constexpr float VAL_GOTO_WOOD = 30.0f;   // walking to a sighted resource
inline constexpr float VAL_PLACE     = 40.0f;
inline constexpr float VAL_FIGHT     = 45.0f;
inline constexpr float VAL_MINE      = 50.0f;   // breaking a block (progress)
inline constexpr float VAL_CHOP      = 55.0f;   // chopping the tree we came for
// Threat urgencies — how pressing the hazard is (higher = overrides more).
inline constexpr float URG_STUCK      = 20.0f;  // safe, on land — a nuisance
inline constexpr float URG_WATERSTUCK = 40.0f;  // in water, air still OK
inline constexpr float URG_STEP       = 8.0f;   // added per consecutive re-stuck (escalation)
inline constexpr float URG_DROWN_LOW  = 70.0f;  // air getting low — surface soon
inline constexpr float URG_DROWN_CRIT = 95.0f;  // air nearly gone — surface NOW (life > goal)
// SURVIVAL layer (HARD mode). Single source for the survival modules' urgencies — values mirror
// SurvivalVitals.hpp `vitals_urg::` + Combat.hpp `combat::URG_*` (those modules cannot edit arb::,
// so they propose; these are the adopted values). Ladder (high→low): CREEPER ≳ DROWN_CRIT > FIRE >
// LOW_HEALTH > HOSTILE > {VAL_CHOP=55..VAL_MINE=50} > HUNGER > SEEK_FOOD/VAL_EXPLORE=10.
inline constexpr float URG_CREEPER     = 90.0f; // creeper close — back off NOW (it one-shots)
inline constexpr float URG_FIRE        = 85.0f; // on fire / lava ahead — escape NOW
inline constexpr float URG_LOW_HEALTH  = 80.0f; // health critical — eat-for-regen / disengage
inline constexpr float URG_HUNGER_CRIT = 75.0f; // food≈0 (starving; drains health on HARD) — eat NOW
inline constexpr float URG_HOSTILE     = 60.0f; // a hostile in range — fight or flee
inline constexpr float URG_HUNGER      = 25.0f; // eat between tasks (below VAL_MINE — won't cut mining)
inline constexpr float URG_SEEK_FOOD   = 12.0f; // hungry but no food in hand — let the planner route
// LOOPS layer (MP-0): the two REACTIVE loop urgencies (the rest are selector-driven goal priorities,
// not arb urgencies — see PHYRIAGER_LOOPS_WIRING_PLAN.md). Shelter is a night defence below combat;
// Expedition is the lowest idle-filler (below all sustenance), just above bare explore.
inline constexpr float URG_SHELTER     = 40.0f; // night + exposed + no bed → dig-in / wall-up
inline constexpr float URG_EXPEDITION  = 11.0f; // self-sustaining → directed biome/structure seek
// DRIVE-LIGHT (PHYRIAGER_SURVIVAL_DRIVES §1): perception meta-need. BLIND is ABOVE VAL_MINE so
// the agent LIGHTS before it mines; DARK is anti-spawn comfort below work value. Ladder placement:
// HOSTILE(60) > BLIND(55) > {VAL_CHOP=55..VAL_MINE=50} > SHELTER(40) > DARK(30) > HUNGER(25).
inline constexpr float URG_BLIND       = 55.0f; // light ≤ 4 (deep/working) — vetos work; LIGHT FIRST
inline constexpr float URG_DARK        = 30.0f; // light 5..7 (dim, anti-spawn) — below work value
// DRIVE-CORE (PHYRIAGER_SURVIVAL_DRIVES §2): Air / Footing / Exit / Rest instincts.
// Ladder placement (integrated with the full homeostat):
//   CREEPER(90) > AIR≤95 > FIRE(85) > LOW_HEALTH(80) > FALL(70) > DROWN_LOW(70) > HOSTILE(60) >
//   BLIND(55) > {VAL_CHOP/MINE} > EXIT(45) > SHELTER(40) > DARK(30) > SLEEP(35) > HUNGER(25).
inline constexpr float URG_AIR        = 95.0f; // air nearly gone — GRADED 0→95 as bubbles drain; max = surface NOW
inline constexpr float URG_FALL       = 70.0f; // perceived deadly drop (>3 blocks void) ahead — don't step / back off
inline constexpr float URG_EXIT       = 45.0f; // deep + no perceived return route — maintain exit (anti-strand)
inline constexpr float URG_SLEEP      = 35.0f; // night + bed known → sleep (sets respawn; death insurance)
// INV-B (PHYRIAGER_INVENTORY_UTILITY §load-drive): inventory full (≤3 free slots) → drop the lowest-
// utility stack (InventoryUtility discard order) to free space so loot/ores can be picked up. Logistics,
// not a life-threat: between HUNGER(25) and SHELTER(40), below mining work value (won't interrupt a dig).
inline constexpr float URG_LOAD       = 33.0f;
// INSTRUMENTAL ESCALATION (PHYRIAGER_INSTRUMENTAL_ESCALATION): when the ProgressWatchdog detects the
// agent is STUCK on its goal (no Δpos/Δdepth/Δgoal-count under intent), an "unblock" instrumental drive
// escalates with the stall level (ProgressWatchdog wd::kUrgBase+level*kUrgPerLevel → L1=34..L4=70). It
// outranks the terminal goal + soft survival (SHELTER/EXIT/DARK/SLEEP/HUNGER) at high levels but stays
// below acute life-threats (FALL=70 ties the cap; CREEPER/AIR/FIRE/LOW_HEALTH/HOSTILE/BLIND above). The
// urgency is the StuckSignal.escalated_urg (computed), not a fixed constant — these bound the range.
inline constexpr float URG_UNBLOCK_MIN = 34.0f;   // stall level 1
inline constexpr float URG_UNBLOCK_MAX = 70.0f;   // stall level 4 (≈ FALL — just below acute threats)
} // namespace arb

// ── MOVEMENT_CATALOG P0: the MotionScript drive request slot (D-12 — one drive more, not a
// parallel framework). A requester (perception-gated auto-trigger or, later, the LLM tier) posts
// a script by id + formal params + an urgency lease; the brain arbiter runs it as a preemptible
// drive (the survival veto aborts it, never the reverse). POD (D-8): plain fields, no dependency
// on MotionScript.hpp (script_id values live in motionscript::script_id). ──
struct ScriptRequest {
    std::uint16_t script_id = 0u;   // 0 = none (motionscript::script_id::kMlgBucket / kMeleeChain / …)
    std::uint8_t  src       = 0u;   // COCKPIT P2: who posted — 0 drive (auto-requester), 1 human, 2 llm
    std::uint8_t  _pad      = 0u;
    float         p0 = 0.0f, p1 = 0.0f, p2 = 0.0f;   // formal params (melee: p0 = weapon cooldown ticks)
    float         urgency   = 0.0f;  // the requester's urgency → the running script's lease
    bool          active    = false; // a request is pending/live
};

// The shared channel. Written by holons, read by holons + the command arbiter.
struct AgentBlackboard {
    char   goal[64] = "find a wooded biome, gather wood, craft tools";  // Planner holon writes
    Threat threat         = Threat::None; // Reflex holon writes the current hazard
    bool   has_override   = false;        // Reflex wants to override locomotion this tick
    bool   override_dig   = false;        // escape by MINING the obstruction ahead (dig out), not walking
    float  threat_urgency = 0.0f;         // how pressing (arb::URG_*); arbiter compares vs action value
    float  override_x     = 0.0f;         // escape / reaction target (world x)
    float  override_z     = 0.0f;         // escape / reaction target (world z)
    // FR-PHYRIAGER-1: Verifier holon fields.
    Expectation expectation{};            // Planner writes (what the current action expects)
    Verdict     verdict = Verdict::Pending; // Verifier writes
    char        last_outcome[48] = "";    // LLM/operator-facing, e.g. "ok:+1" / "FAIL:no-change"
    // MOVEMENT_CATALOG P0: MotionScript drive request + the safe-descent hazard signal (S3.3 —
    // written by motionscript::descent_guard, consumed by Recovery/task#7 later; this plan only
    // SURFACES it, it does not change Recovery's maneuver preference — D-16, one owner).
    ScriptRequest script_request{};       // a requester posts a MotionScript here
    bool          descent_hazard = false; // accumulated perceived descent > kSafeDrop without a staircase
    float         descent_drop   = 0.0f;  // the accumulated drop, blocks (0 when reset/grounded)
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
