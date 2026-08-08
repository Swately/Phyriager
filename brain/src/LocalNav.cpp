// apps/voyager_agent/src/LocalNav.cpp
// Foundation B1a — box-aware nav (MC-WalkNodeEvaluator-style) over the HONEST localmap. See LocalNav.hpp.
//
// FR-NAVTOPOLOGY: upgrades the old flat edge model to a Minecraft-`WalkNodeEvaluator`-STYLE node
// evaluator — a PathType classification per cell + box-aware (1×2 body) neighbours: cardinal +
// DIAGONAL (corner-cut rule) + step-up(+1, head clearance) + safe-drop(1-3) + JUMP-GAP (parkour one
// OPEN cell to a landing 2 away). CLEAN-ROOM: the known LOGIC is reimplemented; NO Mojang source is
// copied. The decisive difference from MC's mob nav: we read ONLY the localmap (perceived, LoS-culled,
// lit-disclosed v2 cells) — an UNKNOWN cell (byte 0) is NEVER traversable; we never read the full grid.
// That keeps the LoS cull as the honesty boundary (WORLDMODEL §0/§6) while gaining MC-grade movement.
//
// A* (search::astar, octile heuristic) routes to the goal-ward frontier; when enclosed and the goal is
// outside the map, the frontier climbs toward the highest light[] (the exit toward daylight — v2). When
// A* finds no path, the geometry is diagnosed (Pit/Wall/Gap/HazardAhead/Unreachable) for Recovery (B1b).
//
// Dogmas: D-2 zero-alloc per tick (graph + A*/BFS on caller-/BSS-arenas; the graph + cell→node + path
// buffers are static BSS, reset by placement-new); D-4 fixed cap (kNavMaxNodes/Edges); D-7 noexcept;
// D-13 honesty (no world handle — cells-only; UNKNOWN not traversable; never path into Lava/Hazard ∞).
#include "voyager/LocalNav.hpp"

#include <phyriad/search/Graph.hpp>    // search::Graph
#include <phyriad/search/Search.hpp>   // search::astar, search::bfs, WeightFn, HeurFn

#include <cmath>
#include <cstring>  // memset
#include <new>      // placement new

namespace phyriad::voyager {

namespace {

using namespace shm;
namespace bk = shm::block;
namespace lm = shm::localmap;

// ── Nav-graph types ──────────────────────────────────────────────────────────────────────────
struct NavNode { std::uint32_t cell; };          // which localmap cell index
struct NavEdge { float cost; };                   // traversal cost (MC-style malus)

using NavGraph = phyriad::search::Graph<NavNode, NavEdge, kNavMaxNodes, kNavMaxEdges>;

// ── Edge-cost model (MC-style: free walk < diagonal < step-up < drop < jump < dig) ───────────
constexpr float kCostWalk    = 1.0f;
constexpr float kCostDiag    = 1.41421356f;   // √2 — matches the octile heuristic for admissibility
constexpr float kCostStepUp  = 2.0f;
constexpr float kCostDrop1   = 1.5f;
constexpr float kCostDrop2   = 3.0f;
constexpr float kCostDrop3   = 4.5f;
constexpr float kCostJump    = 4.0f;
constexpr float kCostJumpUp  = 4.5f;
// Obstacle course 4 (2026-08-08): two more vanilla-feasible jump shapes the course demanded.
// A sprint-jump covers ~4 blocks: the 2-gap cardinal (landing 3 out) and the 2,2 diagonal
// (2.83 flight) are both routine for a human player. Costs sit above the 1-gap jump and below
// every dig, so free walk detours always win when they exist.
constexpr float kCostJump2   = 5.5f;          // cardinal, TWO open gap cells, landing 3 away (sprint)
constexpr float kCostJumpDg  = 5.0f;          // diagonal (±2,±2) over the mid diagonal cell (sprint)
constexpr float kCostJump3   = 7.0f;          // cardinal, THREE open gap cells, landing 4 away — the
                                              // vanilla MAX sprint jump (obstacle course 5); costliest
                                              // jump, still under every dig
constexpr float kCostPlace   = 20.0f;         // BRIDGE (obstacle course 6): sneak-place one block and
                                              // step onto it — Baritone's blockPlacementPenalty as
                                              // scarcity pricing (PATHFINDING_MASTER_PLAN §4.5.3):
                                              // every free path beats building; a 15-cell bridge is
                                              // still findable when it is the ONLY way
constexpr float kHazardMalus = 4.0f;          // safety margin: entering a cell adjacent to LAVA costs more

// ── Dig-cost model (relative; the mod owns exact timing via getDestroyProgress) ─────────────
// Walk(1) < dig_SAND(3) < dig_LOG(5) < dig_STONE(6) < dig_OTHER(7) < dig_ORE(8).
// A* always prefers a free walkable detour over digging — these costs are deliberately > walk.
constexpr float kDigSand  = 3.0f;
constexpr float kDigLog   = 5.0f;
constexpr float kDigStone = 6.0f;
constexpr float kDigOther = 7.0f;
constexpr float kDigOre   = 8.0f;

// File-static pickaxe tier (zero-alloc; set by local_nav_set_pick_tier before each call).
// DEFAULT 0 = no pickaxe → NO dig edges → all existing code paths / tests are unaffected.
// Pickaxe tier >= 1 enables dig edges; tier 2/3 reduce dig costs (diamond digs faster).
static std::uint8_t s_pick_tier = 0u;
// BRIDGE (obstacle course 6): placeable-block count — 0 (default) = no place edges, so every
// pre-existing call-site/test is unaffected until a caller declares blocks in hand.
static std::uint32_t s_place_blocks = 0u;
static constexpr std::uint32_t kPlaceNodeCap = 2400u;  // flood budget: 600 truncated the chain live
                                                       // (obstacle 6: BFS spends rings laterally from
                                                       // EVERY lip seed; an 18-cell bridge needs ~18
                                                       // rings). 2400 covers the full 33x33 void plane.

inline float dig_cost_base(std::uint8_t cat) noexcept {
    switch (cat) {
        case bk::SAND:  return kDigSand;
        case bk::LOG:   return kDigLog;
        case bk::STONE: return kDigStone;
        case bk::ORE:   return kDigOre;
        default:        return kDigOther;   // bk::SOLID, bk::OTHER, …
    }
}
// Tier factor: diamond/netherite(3)=0.5×, iron(2)=0.75×, wood/stone(1)=1.0×.
inline float dig_tier_factor(std::uint8_t tier) noexcept {
    if (tier >= 3u) return 0.5f;
    if (tier >= 2u) return 0.75f;
    return 1.0f;
}
// Returns the A* edge cost for mining `cat` with the current tier.
// Returns 0 if the tier is 0 (no pickaxe → caller SKIPS the edge).
inline float dig_edge_cost(std::uint8_t cat) noexcept {
    if (s_pick_tier == 0u) return 0.0f;   // sentinel: skip (caller checks == 0)
    return dig_cost_base(cat) * dig_tier_factor(s_pick_tier);
}

// ── Static BSS storage (zero-initialized at program start; never heap-alloc per tick) ────────
static NavGraph                      s_graph;
static NavArena                      s_arena;                     // BFS flood for the light-exit frontier
static phyriad::search::NodeId       s_cell_node[lm::kCells];     // cell idx → graph NodeId
static phyriad::search::NodeId       s_path[kNavMaxNodes];        // A*/BFS result buffer

// ── TOUCH-NAV: learned-blocked world cells (honest physics feedback; D-4 fixed ring, D-2 BSS) ──
// A commanded WALK that produces ~0 real displacement is honest proof the destination cell is
// solid-in-effect though perception marked it walkable. World-keyed (the localmap window moves each
// tick); TTL-decayed (the world changes). Consumed by build_graph / link / greedy via s_blk below.
namespace tn = phyriad::voyager::touchnav;
struct TouchBlock {
    std::int32_t  wx = 0, wy = 0, wz = 0;   // world block coords of the blocked cell
    std::uint64_t expire = 0u;              // game tick at/after which this entry is stale (0 = empty)
    std::uint8_t  from_dir = 0u;            // cardinal of the failed entry (telemetry only)
};
static TouchBlock   s_touch[tn::kTouchBlockCap];   // the ring (expire==0 → empty slot)
static std::uint64_t s_now_tick = 0u;              // advanced by local_nav_touch_tick

// Per-build_graph local projection of the live (non-expired) blocks that fall inside the window.
// Recomputed once at the top of build_graph; membership is an O(≤s_n_blk) scan (usually 0–5).
static std::uint32_t s_blk[tn::kTouchBlockCap];    // local cell indices of blocked cells in window
static std::uint32_t s_n_blk = 0u;

// ── Cell helpers ─────────────────────────────────────────────────────────────────────────────
inline int  cell_of(int lx, int ly, int lz) noexcept {
    return (ly * lm::kSide + lz) * lm::kSide + lx;
}
struct LC { int x, y, z; };
inline LC coord_of(int cell) noexcept {
    const int lx = cell % lm::kSide;
    const int t  = cell / lm::kSide;
    return { lx, t / lm::kSide, t % lm::kSide };
}
inline bool in_bounds(int lx, int ly, int lz) noexcept {
    return lx >= 0 && lx < lm::kSide && ly >= 0 && ly < lm::kSide && lz >= 0 && lz < lm::kSide;
}
inline std::uint8_t cell_raw(const LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    return in_bounds(lx,ly,lz) ? m.cell[cell_of(lx,ly,lz)] : 0u;
}
inline std::uint8_t cell_cat(const LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    return cell_raw(m,lx,ly,lz) & lm::kCatMask;
}
inline bool walkable(const LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    return in_bounds(lx,ly,lz) && (m.cell[cell_of(lx,ly,lz)] & lm::kWalkable) != 0u;
}
inline bool is_hazard(std::uint8_t cat) noexcept { return cat == bk::LAVA; }
inline bool is_solid_blocking(std::uint8_t cat) noexcept {
    return cat == bk::SOLID || cat == bk::STONE || cat == bk::LOG || cat == bk::ORE || cat == bk::SAND;
}
inline bool is_breakable(std::uint8_t cat) noexcept {
    return cat == bk::SOLID || cat == bk::STONE || cat == bk::LOG || cat == bk::ORE || cat == bk::SAND;
}

// ── TOUCH-NAV membership (the projected local set; recomputed per build_graph) ──────────────────
// True when local cell index `ci` is currently a learned-blocked cell inside this window.
inline bool blocked_local(int ci) noexcept {
    for (std::uint32_t i = 0; i < s_n_blk; ++i)
        if (s_blk[i] == static_cast<std::uint32_t>(ci)) return true;
    return false;
}
// Project the live (non-expired) world ring into local cell indices for `map`'s window. O(cap).
inline void refresh_blocked_local(const LocalMapPayload& map) noexcept {
    s_n_blk = 0u;
    for (std::uint32_t i = 0; i < tn::kTouchBlockCap; ++i) {
        const TouchBlock& b = s_touch[i];
        if (b.expire == 0u || b.expire <= s_now_tick) continue;     // empty or expired
        const int lx = b.wx - map.origin_x, ly = b.wy - map.origin_y, lz = b.wz - map.origin_z;
        if (!in_bounds(lx, ly, lz)) continue;                       // outside this window
        s_blk[s_n_blk++] = static_cast<std::uint32_t>(cell_of(lx, ly, lz));
    }
}

// ── ASCEND-MINING §1: honest column-clearance for a dig-step-up ─────────────────────────────────
// A cell the 1×2 body may OCCUPY after mining — a perceived AIR/walkable stand cell OR a breakable
// solid (we mine it, then stand in it). NEVER an UNKNOWN cell (byte 0 — not perceived) or LAVA
// (D-13 honesty: the agent only clears what it has actually SEEN, and never digs into lava).
inline bool clearable(const LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    const std::uint8_t raw = cell_raw(m, lx, ly, lz);
    if (raw == 0u) return false;                       // UNKNOWN → not traversable (honesty)
    const std::uint8_t cat = raw & lm::kCatMask;
    if (cat == bk::LAVA) return false;                 // never clear lava
    return (raw & lm::kWalkable) != 0u || cat == bk::AIR || is_breakable(cat);
}

// ── PathType classifier (MC-style; from cat + walkable + the honesty rule) ─────────────────────
enum class PathType : std::uint8_t { Unknown, Open, Walkable, Blocked, Water, Lava };
inline PathType classify(const LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    if (!in_bounds(lx,ly,lz)) return PathType::Unknown;
    const std::uint8_t raw = m.cell[cell_of(lx,ly,lz)];
    if (raw == 0u)                      return PathType::Unknown;   // not perceived → NOT traversable
    const std::uint8_t cat = raw & lm::kCatMask;
    if (cat == bk::LAVA)                return PathType::Lava;       // ∞ — never
    if (raw & lm::kWalkable)            return PathType::Walkable;   // stand here
    if (cat == bk::WATER)               return PathType::Water;
    if (is_solid_blocking(cat))         return PathType::Blocked;
    return PathType::Open;
}

// A cell a 1-wide body can move PAST at the standing level (corner-cut / jump-arc clearance):
// not a known solid and not lava. UNKNOWN (cat 0) is "not a known wall" → passable for the arc
// (the move still LANDS only on a perceived walkable node; honesty is preserved at the rest points).
inline bool passable(const LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    const std::uint8_t cat = cell_cat(m,lx,ly,lz);
    return !is_solid_blocking(cat) && cat != bk::LAVA;
}
// Safety-margin malus (MC keeps a margin): entering a cell adjacent to LAVA costs extra.
inline float entry_malus(const LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    static constexpr int nx[6]={1,-1,0,0,0,0}, ny[6]={0,0,1,-1,0,0}, nz[6]={0,0,0,0,1,-1};
    for (int i = 0; i < 6; ++i)
        if (cell_cat(m, lx+nx[i], ly+ny[i], lz+nz[i]) == bk::LAVA) return kHazardMalus;
    return 0.0f;
}
// Add a directed edge from `from` to the walkable cell (tx,ty,tz) at `base` cost (+ lava-margin malus).
// TOUCH-NAV: NEVER add a walk/step/drop/diag/jump edge INTO a learned-blocked cell — the physics
// refused it (this one chokepoint suppresses every walk-type edge; the dig machinery routes instead).
inline void link(std::uint32_t from, const LocalMapPayload& m, int tx, int ty, int tz, float base) noexcept {
    if (!walkable(m, tx, ty, tz)) return;                          // target must be a perceived stand cell
    if (!in_bounds(tx, ty, tz) || blocked_local(cell_of(tx,ty,tz))) return;  // learned-blocked → no walk edge
    const phyriad::search::NodeId nb = s_cell_node[cell_of(tx,ty,tz)];
    if (nb != phyriad::search::kInvalidNode)
        s_graph.add_edge(from, nb, NavEdge{ base + entry_malus(m, tx, ty, tz) });
}

// ── A* callbacks ─────────────────────────────────────────────────────────────────────────────
struct ACtx {
    const NavGraph* g;
    int glx, gly, glz;   // goal local coords for the heuristic
};
float wfn(phyriad::search::EdgeId eid, void* c) noexcept {
    return static_cast<const ACtx*>(c)->g->edge_payload(eid).cost;
}
// Octile in the XZ plane (cardinal 1, diagonal √2) combined with the vertical distance via max() —
// an admissible lower bound (each is a separate lower bound on the true cost). Tighter than Chebyshev.
float hfn(phyriad::search::NodeId nid, void* c) noexcept {
    const ACtx* ctx = static_cast<const ACtx*>(c);
    const LC co = coord_of(static_cast<int>(ctx->g->node(nid).cell));
    int dx = ctx->glx - co.x; if (dx < 0) dx = -dx;
    int dy = ctx->gly - co.y; if (dy < 0) dy = -dy;
    int dz = ctx->glz - co.z; if (dz < 0) dz = -dz;
    const int mn = dx < dz ? dx : dz, mx = dx < dz ? dz : dx;
    const float oct = static_cast<float>(mx) + 0.41421356f * static_cast<float>(mn);  // (√2−1)·min
    return oct > static_cast<float>(dy) ? oct : static_cast<float>(dy);
}

// ── Build the box-aware nav graph from localmap walkable cells ─────────────────────────────────
// FR-MININGNAV A: when s_pick_tier >= 1, also adds "dig nodes" (perceived solid+breakable cells
// adjacent to walkable nodes) and dig edges from walkable → dig-node + exit edges dig-node → walkable.
// With s_pick_tier == 0 (the default) the behaviour is IDENTICAL to the pre-dig code (no dig nodes).
void build_graph(const LocalMapPayload& map) noexcept {
    new (&s_graph) NavGraph();                                         // placement-new: no heap alloc
    std::memset(s_cell_node, 0xFF, sizeof(s_cell_node));               // 0xFF = kInvalidNode (all-ones)
    refresh_blocked_local(map);                                        // TOUCH-NAV: project live blocks into window

    // Pass 1: a node per walkable (perceived stand-here) cell, up to the cap.
    // TOUCH-NAV: a learned-blocked cell gets NO walk node — if it is breakable it falls through to
    // the dig-node machinery (Pass 1b) automatically; if it is phantom-air it is simply absent (the
    // nav routes around it), which is exactly what kills the walk-in-place.
    const int n_cells = static_cast<int>(lm::kCells);
    for (int i = 0; i < n_cells; ++i) {
        if ((map.cell[i] & lm::kWalkable) == 0u) continue;
        if (blocked_local(i)) continue;                               // learned-blocked → not a stand cell
        const phyriad::search::NodeId nid = s_graph.add_node(NavNode{static_cast<std::uint32_t>(i)});
        if (nid == phyriad::search::kInvalidNode) break;               // node cap reached
        s_cell_node[i] = nid;
    }
    const std::uint32_t walk_nn = s_graph.node_count();   // walkable-node count saved before dig pass

    // Pass 1b (FR-MININGNAV A): when a pickaxe is available, add "dig nodes" for perceived
    // solid+breakable cells that are cardinally adjacent to walkable nodes. These model the
    // cell the agent will OCCUPY after mining it. UNKNOWN (raw==0) and LAVA are always excluded
    // (D-13 honesty: not perceived / hazard → never traversable). Only adds up to the node cap.
    if (s_pick_tier >= 1u) {
        static constexpr int DDX[4] = { 1,-1, 0, 0 };
        static constexpr int DDZ[4] = { 0, 0, 1,-1 };
        for (std::uint32_t ni = 0; ni < walk_nn; ++ni) {
            const LC c = coord_of(static_cast<int>(s_graph.node(ni).cell));
            for (int d = 0; d < 4; ++d) {
                const int nx = c.x + DDX[d];
                const int nz = c.z + DDZ[d];
                if (!in_bounds(nx, c.y, nz)) continue;
                const int ci = cell_of(nx, c.y, nz);
                if (s_cell_node[ci] != phyriad::search::kInvalidNode) continue; // already a node
                const std::uint8_t raw = map.cell[ci];
                if (raw == 0u) continue;                               // UNKNOWN → never traversable
                const std::uint8_t cat = raw & lm::kCatMask;
                if (cat == bk::LAVA) continue;                         // LAVA → ∞
                if (!is_breakable(cat)) continue;                      // not a mine-able solid
                // head clearance at the target (1×2 body must fit after mining)
                if (!passable(map, nx, c.y + 1, nz)) continue;
                const phyriad::search::NodeId nid =
                    s_graph.add_node(NavNode{static_cast<std::uint32_t>(ci)});
                if (nid == phyriad::search::kInvalidNode) break;       // node cap reached
                s_cell_node[ci] = nid;
            }
        }

        // ── ASCEND-MINING §1: up-forward dig nodes ───────────────────────────────────────────
        // Mirror of the same-level dig node, one block UP: the cell the agent OCCUPIES after mining
        // the forward+up column and stepping onto a solid block (a staircase UP). Registered only
        // when the destination is a breakable solid with a perceived SOLID floor under it and a
        // clearable head cell. UNKNOWN (raw 0) and LAVA are never nodes (D-13 honesty).
        for (std::uint32_t ni = 0; ni < walk_nn; ++ni) {
            const LC c = coord_of(static_cast<int>(s_graph.node(ni).cell));
            for (int d = 0; d < 4; ++d) {
                const int nx = c.x + DDX[d];
                const int nz = c.z + DDZ[d];
                const int uy = c.y + 1;
                if (!in_bounds(nx, uy, nz)) continue;
                const int uci = cell_of(nx, uy, nz);
                if (s_cell_node[uci] != phyriad::search::kInvalidNode) continue; // already a node
                const std::uint8_t uraw = map.cell[uci];
                if (uraw == 0u) continue;                              // UNKNOWN → never traversable
                const std::uint8_t ucat = uraw & lm::kCatMask;
                if (ucat == bk::LAVA) continue;                        // LAVA → ∞
                if (!is_breakable(ucat)) continue;                     // dest must be a mine-able solid
                if (!is_breakable(cell_cat(map, nx, c.y, nz))) continue; // need a SOLID floor to stand on
                if (!clearable(map, nx, uy + 1, nz)) continue;         // head room after mining (no lava/unknown)
                const phyriad::search::NodeId unid =
                    s_graph.add_node(NavNode{static_cast<std::uint32_t>(uci)});
                if (unid == phyriad::search::kInvalidNode) break;      // node cap reached
                s_cell_node[uci] = unid;
            }
        }
    }

    // ── Pass 1c: BRIDGE place nodes (obstacle course 6) — only when blocks are in hand ───────
    // A place node is a same-level VOID cell (byte 0 / passable air, clear head) the agent can
    // bridge INTO by sneak-placing against its own support. Seeded from every walkable node's
    // cardinal void neighbours, then flooded place→place (a bridge is a CHAIN of placements)
    // under a hard budget. Cost (kCostPlace per cell) keeps the A* off bridges whenever any
    // free path exists.
    if (s_place_blocks > 0u) {
        static std::uint32_t s_pq[kPlaceNodeCap];   // BFS frontier of place-node cell indices (BSS)
        std::uint32_t qh = 0u, qt = 0u, made = 0u;
        static constexpr int PDX[4] = { 1,-1, 0, 0 };
        static constexpr int PDZ[4] = { 0, 0, 1,-1 };
        auto try_place_cell = [&](int px, int py, int pz) noexcept {
            if (made >= kPlaceNodeCap || qt >= kPlaceNodeCap) return;
            if (!in_bounds(px, py, pz)) return;
            const int pci = cell_of(px, py, pz);
            if (s_cell_node[pci] != phyriad::search::kInvalidNode) return;   // already a node
            const std::uint8_t praw = map.cell[pci];
            if (praw != 0u) {
                const std::uint8_t pcat = praw & lm::kCatMask;
                if (is_solid_blocking(pcat) || pcat == bk::LAVA || pcat == bk::WATER) return;
            }
            if (is_solid_blocking(cell_cat(map, px, py + 1, pz))) return;    // head room
            const phyriad::search::NodeId pnid =
                s_graph.add_node(NavNode{static_cast<std::uint32_t>(pci)});
            if (pnid == phyriad::search::kInvalidNode) { made = kPlaceNodeCap; return; }
            s_cell_node[pci] = pnid;
            s_pq[qt++] = static_cast<std::uint32_t>(pci);
            ++made;
        };
        const std::uint32_t seed_nn = s_graph.node_count();
        for (std::uint32_t ni = 0; ni < seed_nn && made < kPlaceNodeCap; ++ni) {
            const std::uint8_t nraw = map.cell[s_graph.node(ni).cell];
            if (!(nraw & lm::kWalkable)) continue;                           // seed from WALK nodes only
            const LC c = coord_of(static_cast<int>(s_graph.node(ni).cell));
            for (int d = 0; d < 4; ++d) {
                // bridgeable void: NOT walkable there (no floor) — a walkable neighbour is a walk edge
                if (walkable(map, c.x + PDX[d], c.y, c.z + PDZ[d])) continue;
                try_place_cell(c.x + PDX[d], c.y, c.z + PDZ[d]);
            }
        }
        while (qh < qt && made < kPlaceNodeCap) {                            // flood place→place chains
            const LC c = coord_of(static_cast<int>(s_pq[qh++]));
            for (int d = 0; d < 4; ++d) {
                if (walkable(map, c.x + PDX[d], c.y, c.z + PDZ[d])) continue;
                try_place_cell(c.x + PDX[d], c.y, c.z + PDZ[d]);
            }
        }
    }

    static constexpr int kDX[4] = { 1,-1, 0, 0 };
    static constexpr int kDZ[4] = { 0, 0, 1,-1 };
    static constexpr int kGX[4] = { 1, 1,-1,-1 };   // diagonal dirs
    static constexpr int kGZ[4] = { 1,-1, 1,-1 };

    // Pass 2: box-aware neighbours for each node.
    // Walkable nodes: existing walk/diag/step-up/drop/jump-gap edges + new cardinal dig edges.
    // Dig nodes (non-walkable): exit-walk edges to adjacent walkable cells only.
    const std::uint32_t all_nn = s_graph.node_count();
    for (std::uint32_t ni = 0; ni < all_nn; ++ni) {
        const std::uint32_t cell_i = s_graph.node(ni).cell;
        const std::uint8_t  raw_i  = map.cell[cell_i];
        const LC c = coord_of(static_cast<int>(cell_i));

        // TOUCH-NAV: eff-walkable = perceived-walkable AND not learned-blocked. A blocked map-walkable
        // cell (if it ever also became a dig node) takes the dig-node exit-edge branch, never the walk one.
        if ((raw_i & lm::kWalkable) && !blocked_local(static_cast<int>(cell_i))) {
            // ── Walkable node: all existing movement edges ─────────────────────────────
            const bool self_head_clear = !is_solid_blocking(cell_cat(map, c.x, c.y + 1, c.z));

            for (int d = 0; d < 4; ++d) {
                const int nx = c.x + kDX[d];
                const int nz = c.z + kDZ[d];

                // Cardinal walk (cost 1)
                link(ni, map, nx, c.y, nz, kCostWalk);

                // Step-up (+1) — head clearance for the 1×2 body at the source
                if (self_head_clear)
                    link(ni, map, nx, c.y + 1, nz, kCostStepUp);

                // Safe drop (1-3) — no lava in the fall column; nearest landing only
                for (int drop = 1; drop <= 3; ++drop) {
                    const int ty = c.y - drop;
                    if (!walkable(map, nx, ty, nz)) continue;
                    bool safe = true;
                    for (int iy = 0; iy < drop && safe; ++iy)
                        if (is_hazard(cell_cat(map, nx, c.y - iy, nz))) safe = false;
                    if (safe) {
                        link(ni, map, nx, ty, nz,
                             drop == 1 ? kCostDrop1 : drop == 2 ? kCostDrop2 : kCostDrop3);
                        break;
                    }
                }

                // Jump-gap — parkour over ONE open gap cell to a landing 2 away
                const bool mid_gap   = !walkable(map, nx, c.y, nz) && passable(map, nx, c.y, nz);
                const bool mid_clear = !is_solid_blocking(cell_cat(map, nx, c.y + 1, nz));
                if (mid_gap && mid_clear && self_head_clear) {
                    const int bx = c.x + 2 * kDX[d];
                    const int bz = c.z + 2 * kDZ[d];
                    if (walkable(map, bx, c.y, bz))
                        link(ni, map, bx, c.y, bz, kCostJump);
                    else if (walkable(map, bx, c.y + 1, bz)
                             && !is_solid_blocking(cell_cat(map, bx, c.y + 1, bz)))
                        link(ni, map, bx, c.y + 1, bz, kCostJumpUp);
                    // Jump-gap-2 (obstacle course 4) — TWO open gap cells, landing 3 away, same
                    // level only (a sprint-jump's ~4-block reach; the emit seam forces sprint).
                    // Both mid columns must be flight-clear; only tried when the 2-away landing
                    // did NOT exist (else the shorter jump already links).
                    else {
                        const int mx2 = c.x + 2 * kDX[d], mz2 = c.z + 2 * kDZ[d];
                        const int lx3 = c.x + 3 * kDX[d], lz3 = c.z + 3 * kDZ[d];
                        const bool mid2_gap   = !walkable(map, mx2, c.y, mz2) && passable(map, mx2, c.y, mz2);
                        const bool mid2_clear = !is_solid_blocking(cell_cat(map, mx2, c.y + 1, mz2));
                        if (mid2_gap && mid2_clear && walkable(map, lx3, c.y, lz3))
                            link(ni, map, lx3, c.y, lz3, kCostJump2);
                        // Jump-gap-3 (obstacle course 5) — THREE open gap cells, landing 4 away:
                        // the vanilla MAXIMUM sprint jump. All three mid columns flight-clear;
                        // only tried when neither shorter landing existed.
                        else if (mid2_gap && mid2_clear) {
                            const int mx3 = c.x + 3 * kDX[d], mz3 = c.z + 3 * kDZ[d];
                            const int lx4 = c.x + 4 * kDX[d], lz4 = c.z + 4 * kDZ[d];
                            const bool mid3_gap   = !walkable(map, mx3, c.y, mz3) && passable(map, mx3, c.y, mz3);
                            const bool mid3_clear = !is_solid_blocking(cell_cat(map, mx3, c.y + 1, mz3));
                            if (mid3_gap && mid3_clear && walkable(map, lx4, c.y, lz4))
                                link(ni, map, lx4, c.y, lz4, kCostJump3);
                        }
                    }
                }

                // ── FR-MININGNAV A: Cardinal dig edge ────────────────────────────────
                // Adds an edge to an adjacent solid+breakable dig-node. Cost > any walk cost so
                // A* always prefers a free walkable detour. Mutually exclusive with the walk edge
                // above (a cell is either kWalkable or it isn't). Skipped entirely at tier 0.
                if (s_pick_tier >= 1u && in_bounds(nx, c.y, nz)) {
                    const int dig_ci = cell_of(nx, c.y, nz);
                    const phyriad::search::NodeId dig_nid = s_cell_node[dig_ci];
                    if (dig_nid != phyriad::search::kInvalidNode) {
                        const std::uint8_t drag = map.cell[dig_ci];
                        // Only add a dig edge if the target is a dig node (solid, not walkable — OR a
                        // learned-blocked cell that is solid-in-effect though perception marked it walkable).
                        if ((!(drag & lm::kWalkable) || blocked_local(dig_ci)) && drag != 0u) {
                            const std::uint8_t dcat = drag & lm::kCatMask;
                            if (is_breakable(dcat) && self_head_clear) {
                                const float cost = dig_edge_cost(dcat);
                                if (cost > 0.0f)   // cost==0 means tier==0, already guarded above
                                    s_graph.add_edge(ni, dig_nid, NavEdge{cost});
                            }
                        }
                    }
                }

                // ── ASCEND-MINING §1: dig-step-up edge ───────────────────────────────────────
                // Rise by mining the forward+up 2-tall column then stepping onto a solid block: an
                // edge to the stand cell one UP + one forward (the dig node from Pass 1b). Honest:
                // the body cells (feet+head) must be air OR breakable (never lava/unknown), with a
                // perceived solid floor under the destination and head room above the agent to jump.
                // Cost = a step-up + the column's dig cost — always > a walkable step-up (kCostStepUp),
                // so a real ramp / step is still preferred over mining (cost ordering).
                if (s_pick_tier >= 1u && in_bounds(nx, c.y + 1, nz)) {
                    const int up_ci = cell_of(nx, c.y + 1, nz);
                    const phyriad::search::NodeId up_nid = s_cell_node[up_ci];
                    if (up_nid != phyriad::search::kInvalidNode) {
                        const std::uint8_t up_raw = map.cell[up_ci];
                        // Only a DIG node target (solid, not walkable); a walkable step-up is the
                        // existing step-up edge above.
                        if (!(up_raw & lm::kWalkable) && up_raw != 0u) {
                            const bool feet_ok  = clearable(map, nx, c.y + 1, nz);
                            const bool head_ok  = clearable(map, nx, c.y + 2, nz);
                            const bool floor_ok = is_breakable(cell_cat(map, nx, c.y, nz)); // stand-on solid
                            const bool rise_ok  = passable(map, c.x, c.y + 2, c.z);         // head room to jump
                            if (feet_ok && head_ok && floor_ok && rise_ok) {
                                float cost = kCostStepUp;
                                bool tier_ok = true;
                                if (is_breakable(cell_cat(map, nx, c.y + 1, nz))) {
                                    const float dc = dig_edge_cost(cell_cat(map, nx, c.y + 1, nz));
                                    if (dc == 0.0f) tier_ok = false; else cost += dc;   // tier 0 → skip
                                }
                                if (tier_ok && is_breakable(cell_cat(map, nx, c.y + 2, nz))) {
                                    const float dc = dig_edge_cost(cell_cat(map, nx, c.y + 2, nz));
                                    if (dc == 0.0f) tier_ok = false; else cost += dc;
                                }
                                if (tier_ok)
                                    s_graph.add_edge(ni, up_nid, NavEdge{cost});
                            }
                        }
                    }
                }
                // BRIDGE entry edge (obstacle course 6): walkable → adjacent place node (same
                // level). The placement itself happens against this cell's own support — always
                // available from the lip. Gated by blocks-in-hand via the node's mere existence
                // (pass 1c runs only when s_place_blocks > 0).
                if (s_place_blocks > 0u && in_bounds(nx, c.y, nz)) {
                    const int pci2 = cell_of(nx, c.y, nz);
                    const phyriad::search::NodeId pnid = s_cell_node[pci2];
                    if (pnid != phyriad::search::kInvalidNode) {
                        const std::uint8_t praw2 = map.cell[pci2];
                        if (!(praw2 & lm::kWalkable)
                            && (praw2 == 0u || !is_solid_blocking(praw2 & lm::kCatMask)))
                            s_graph.add_edge(ni, pnid, NavEdge{kCostPlace});
                    }
                }
            }  // cardinal loop

            // Diagonal walk (cost √2) with the corner-cut rule — unchanged
            for (int g = 0; g < 4; ++g) {
                const int Dx = c.x + kGX[g];
                const int Dz = c.z + kGZ[g];
                if (!walkable(map, Dx, c.y, Dz)) continue;
                if (!passable(map, c.x + kGX[g], c.y, c.z) || !passable(map, c.x, c.y, c.z + kGZ[g])) continue;
                link(ni, map, Dx, c.y, Dz, kCostDiag);
            }

            // Diagonal JUMP (obstacle course 4): (±2,±2) same-level over the mid diagonal cell —
            // a 2.83-block sprint flight between corner-adjacent pads (routine vanilla parkour).
            // Requires: the mid diagonal cell is a true void-gap (passable, not standable) with a
            // clear head column, self head room, and a walkable landing. Only tried when the plain
            // diagonal WALK to (±1,±1) did not link (the pads case: mid is void).
            if (self_head_clear) {
                for (int g = 0; g < 4; ++g) {
                    const int mDx = c.x + kGX[g],     mDz = c.z + kGZ[g];       // mid diagonal
                    const int lDx = c.x + 2 * kGX[g], lDz = c.z + 2 * kGZ[g];   // landing
                    if (walkable(map, mDx, c.y, mDz)) continue;                 // walkable mid → diag walk covers it
                    if (!passable(map, mDx, c.y, mDz)) continue;                // solid mid → no flight path
                    if (is_solid_blocking(cell_cat(map, mDx, c.y + 1, mDz))) continue;
                    if (!walkable(map, lDx, c.y, lDz)) continue;
                    link(ni, map, lDx, c.y, lDz, kCostJumpDg);
                }
            }

        } else {
            const std::uint8_t cat_i = raw_i & lm::kCatMask;
            const bool place_node = (raw_i == 0u) || !is_solid_blocking(cat_i);
            if (place_node) {
                // ── BRIDGE place node (obstacle course 6): chain + rejoin edges ─────────
                // place → place (the bridge continues, kCostPlace per cell) and
                // place → walkable (step off the bridge onto land, plain walk).
                for (int d = 0; d < 4; ++d) {
                    const int nx = c.x + kDX[d], nz = c.z + kDZ[d];
                    if (!in_bounds(nx, c.y, nz)) continue;
                    if (walkable(map, nx, c.y, nz)) {
                        link(ni, map, nx, c.y, nz, kCostWalk);
                    } else {
                        const int qci = cell_of(nx, c.y, nz);
                        const phyriad::search::NodeId qnid = s_cell_node[qci];
                        if (qnid != phyriad::search::kInvalidNode) {
                            const std::uint8_t qraw = map.cell[qci];
                            if (qraw == 0u || !is_solid_blocking(qraw & lm::kCatMask))
                                s_graph.add_edge(ni, qnid, NavEdge{kCostPlace});
                        }
                    }
                }
            } else {
                // ── FR-MININGNAV A: Dig node — exit-walk edges to adjacent walkable cells ─
                // Models the cells reachable after the solid block is mined. The agent mines the
                // block in one tick (dig_step=true), steps into it the next tick (A* re-plans over
                // the updated localmap where that cell is now air). These exit edges let A* find
                // complete paths through walls in a single planning call.
                for (int d = 0; d < 4; ++d) {
                    link(ni, map, c.x + kDX[d], c.y, c.z + kDZ[d], kCostWalk);
                }
            }
        }
    }  // for ni
    s_graph.finalize();
}

// ── Goal-ward frontier: the walkable node nearest the (clamped) goal ──────────────────────────
phyriad::search::NodeId find_frontier(const LocalMapPayload& map,
                                      int alx, int aly, int alz,
                                      int glx, int gly, int glz) noexcept {
    (void)map; (void)alx; (void)aly; (void)alz;
    const int cglx = glx < 0 ? 0 : glx >= lm::kSide ? lm::kSide-1 : glx;
    const int cgly = gly < 0 ? 0 : gly >= lm::kSide ? lm::kSide-1 : gly;
    const int cglz = glz < 0 ? 0 : glz >= lm::kSide ? lm::kSide-1 : glz;

    float best_d2 = 1e30f;
    phyriad::search::NodeId best = phyriad::search::kInvalidNode;
    const std::uint32_t nn = s_graph.node_count();
    for (std::uint32_t ni = 0; ni < nn; ++ni) {
        const LC c = coord_of(static_cast<int>(s_graph.node(ni).cell));
        const float dx = static_cast<float>(cglx - c.x);
        const float dy = static_cast<float>(cgly - c.y);
        const float dz = static_cast<float>(cglz - c.z);
        const float d2 = dx*dx + dy*dy + dz*dz;
        if (d2 < best_d2) { best_d2 = d2; best = static_cast<phyriad::search::NodeId>(ni); }
    }
    return best;
}

// ── Light-exit frontier: when enclosed (goal-ward path failed) climb toward the highest light[] ──
// BFS-flood the reachable set from the agent (zero-alloc on s_arena), then pick the reachable node
// with the brightest light[] (the exit toward daylight — FR-HONESTVISION v2). Returns kInvalidNode
// if nothing brighter than the agent's own cell is reachable (no light gradient → let diagnosis run).
phyriad::search::NodeId find_light_frontier(const LocalMapPayload& map,
                                            phyriad::search::NodeId start) noexcept {
    std::uint32_t nvis = 0u;
    phyriad::search::bfs(s_graph, start, phyriad::search::kInvalidNode, s_arena, s_path, &nvis);
    const std::uint8_t start_light = map.light[s_graph.node(start).cell];
    std::uint8_t best_light = start_light;
    phyriad::search::NodeId best = phyriad::search::kInvalidNode;
    for (std::uint32_t i = 0; i < nvis; ++i) {
        const phyriad::search::NodeId v = s_path[i];
        const std::uint8_t L = map.light[s_graph.node(v).cell];
        if (L > best_light) { best_light = L; best = v; }
    }
    return best;
}

// ── Fill always-present directional fields ────────────────────────────────────────────────────
void fill_dir(NavResult& r, float ax, float ay, float az,
              float gx, float gy, float gz) noexcept {
    const float dx = gx - ax, dz = gz - az;
    const float len = std::sqrtf(dx*dx + dz*dz);
    r.goal_dir_x   = (len > 0.01f) ? dx/len : 0.f;
    r.goal_dir_z   = (len > 0.01f) ? dz/len : 0.f;
    r.dist_to_goal = std::sqrtf(dx*dx + (gy-ay)*(gy-ay) + dz*dz);
    const float dy = gy - ay;
    r.goal_dy = (dy > 2.0f) ? 1 : (dy < -2.0f) ? -1 : 0;
}

// ── Fill the move waypoint (world space) from an A* path of length `len` ───────────────────────
// COLLINEAR LOOKAHEAD (locomotion fix): emitting the immediate next cell (~1 block) put the move
// target right at the client's ~1-block "arrived" stop threshold, so the agent walked a fraction,
// stopped, got another 1-block target, and never built walking speed (the ~0.1 b/s stall). Instead,
// merge the straight run of path cells and emit the FARTHEST cell still on the SAME horizontal
// heading and the SAME level — a several-block waypoint the client can walk toward continuously.
// We re-plan every brain tick (~20 Hz), so a bend just shortens this tick's run and the next tick
// continues past it. HONEST + SAFE: only cells already on the A* path (perceived-walkable) are
// merged, and merging stops at any TURN or HEIGHT CHANGE — the straight line handed to the client
// never cuts a corner into an unwalked cell or a hazard (no lava/precipice corner-cut), and step-ups/
// drops stay cell-by-cell so the client's collision-jump fires at the real step.
void fill_step_from_path(const LocalMapPayload& map, std::uint32_t len, NavResult& r) noexcept {
    r.has_path = true;
    r.obstruction = Obstruction::None;
    r.jump_run = false;
    std::uint32_t k = (len > 1u) ? 1u : 0u;
    // Single-hop emit: a ≥2-cell first hop IS a jump edge (jump-gap/diagonal/jump-2/3).
    if (len > 1u) {
        const LC h0 = coord_of(static_cast<int>(s_graph.node(s_path[0]).cell));
        const LC h1 = coord_of(static_cast<int>(s_graph.node(s_path[1]).cell));
        const int hdx = h1.x - h0.x, hdz = h1.z - h0.z;
        const int hax = hdx < 0 ? -hdx : hdx, haz = hdz < 0 ? -hdz : hdz;
        if ((hax > haz ? hax : haz) >= 2) {
            r.jump_run = true;
            static std::uint32_t s_jr1_n = 0u;   // OC6 TEMP: first-hop jump flag
            if ((s_jr1_n++ % 40u) == 0u)
                std::fprintf(stderr, "[nav] jump_run FIRST hop (%d,%d,%d)->(%d,%d,%d)\n",
                             map.origin_x + h0.x, map.origin_y + h0.y, map.origin_z + h0.z,
                             map.origin_x + h1.x, map.origin_y + h1.y, map.origin_z + h1.z);
        }
    }
    if (len > 2u) {
        const LC c0 = coord_of(static_cast<int>(s_graph.node(s_path[0]).cell));   // agent cell
        const LC c1 = coord_of(static_cast<int>(s_graph.node(s_path[1]).cell));   // first hop
        const int dirx = (c1.x > c0.x) - (c1.x < c0.x);
        const int dirz = (c1.z > c0.z) - (c1.z < c0.z);
        constexpr std::uint32_t kMaxMerge = 16u;   // keep re-plan responsive; flat corridors merge fully
        while (k + 1u < len && k < kMaxMerge) {
            // FR-MININGNAV A: never merge past (or into) a dig node — mine one block at a time.
            const bool a_walkable = (map.cell[s_graph.node(s_path[k]).cell] & lm::kWalkable) != 0;
            if (!a_walkable) break;   // path[k] is a dig node: stop, emit it as the dig step
            const LC a = coord_of(static_cast<int>(s_graph.node(s_path[k]).cell));
            const LC b = coord_of(static_cast<int>(s_graph.node(s_path[k + 1u]).cell));
            const bool b_walkable = (map.cell[s_graph.node(s_path[k + 1u]).cell] & lm::kWalkable) != 0;
            const int sx = (b.x > a.x) - (b.x < a.x);
            const int sz = (b.z > a.z) - (b.z < a.z);
            // Only advance k when next cell is also walkable AND same heading/level.
            if (sx == dirx && sz == dirz && b.y == a.y && b_walkable) {
                // JUMP-RUN detection: a ≥2-cell hop swallowed by the merge is a real jump edge.
                const int mdx = b.x - a.x, mdz = b.z - a.z;
                const int max_ = (mdx < 0 ? -mdx : mdx) > (mdz < 0 ? -mdz : mdz)
                               ? (mdx < 0 ? -mdx : mdx) : (mdz < 0 ? -mdz : mdz);
                if (max_ >= 2) {
                    r.jump_run = true;
                    static std::uint32_t s_jr_n = 0u;   // OC6 TEMP: name the hop that flags jump_run
                    if ((s_jr_n++ % 40u) == 0u)
                        std::fprintf(stderr, "[nav] jump_run hop (%d,%d,%d)->(%d,%d,%d)\n",
                                     map.origin_x + a.x, map.origin_y + a.y, map.origin_z + a.z,
                                     map.origin_x + b.x, map.origin_y + b.y, map.origin_z + b.z);
                }
                ++k;
            }
            else break;
        }
    }
    const LC next_lc = coord_of(static_cast<int>(s_graph.node(s_path[k]).cell));
    r.step_x = static_cast<float>(map.origin_x + next_lc.x) + 0.5f;
    r.step_y = static_cast<float>(map.origin_y + next_lc.y);
    r.step_z = static_cast<float>(map.origin_z + next_lc.z) + 0.5f;
    // FR-MININGNAV A: dig_step — true when the selected step cell is currently SOLID (mine in
    // place). BRIDGE (obstacle course 6): a non-walkable VOID step cell is a place_step instead —
    // sneak-place a block against the current support and step onto it.
    {
        const std::uint8_t sraw = map.cell[s_graph.node(s_path[k]).cell];
        const bool swalk = (sraw & lm::kWalkable) != 0u;
        r.dig_step   = !swalk && sraw != 0u && is_solid_blocking(sraw & lm::kCatMask);
        r.place_step = !swalk && !r.dig_step;
    }
}

// ── Diagnose when A* found no path (for Recovery / B1b) ────────────────────────────────────────
Obstruction diagnose(const LocalMapPayload& map,
                     int alx, int aly, int alz,
                     int glx, int gly, int glz,
                     NavResult& r) noexcept {
    (void)gly;   // goal height isn't needed here — goal_dy is derived in fill_dir()
    // Pit: no walkable escape (cardinal or step-up) in any direction.
    {
        static constexpr int dx4[4] = {1,-1,0,0};
        static constexpr int dz4[4] = {0,0,1,-1};
        bool any_escape = false;
        for (int d = 0; d < 4 && !any_escape; ++d) {
            if (walkable(map, alx+dx4[d], aly, alz+dz4[d]) ||
                walkable(map, alx+dx4[d], aly+1, alz+dz4[d]))
                any_escape = true;
        }
        if (!any_escape) {
            r.obstruction = Obstruction::Pit;
            r.block_x = map.origin_x + alx;
            r.block_y = map.origin_y + aly + 1;
            r.block_z = map.origin_z + alz;
            r.block_cat = cell_cat(map, alx, aly + 1, alz);
            r.breakable = is_breakable(r.block_cat);
            return Obstruction::Pit;
        }
    }

    // Walk toward the goal and classify what blocks us.
    const float dx = static_cast<float>(glx - alx);
    const float dz = static_cast<float>(glz - alz);
    const float dlen = std::sqrtf(dx*dx + dz*dz);
    const float udx = (dlen > 0.5f) ? dx/dlen : 1.0f;
    const float udz = (dlen > 0.5f) ? dz/dlen : 0.0f;

    int prev_lx = alx, prev_lz = alz;
    for (int step = 1; step <= 10; ++step) {
        const int nlx = alx + static_cast<int>(udx * static_cast<float>(step) + 0.5f);
        const int nlz = alz + static_cast<int>(udz * static_cast<float>(step) + 0.5f);
        if (!in_bounds(nlx, aly, nlz)) break;

        const PathType pt = classify(map, nlx, aly, nlz);

        if (pt == PathType::Lava) {
            r.obstruction = Obstruction::HazardAhead;
            r.block_x = map.origin_x + nlx; r.block_y = map.origin_y + aly; r.block_z = map.origin_z + nlz;
            r.block_cat = bk::LAVA; r.breakable = false;
            return Obstruction::HazardAhead;
        }
        if (pt == PathType::Walkable) { prev_lx = nlx; prev_lz = nlz; continue; }

        if (pt == PathType::Blocked) {
            r.obstruction = Obstruction::Wall;
            r.block_x = map.origin_x + nlx; r.block_y = map.origin_y + aly; r.block_z = map.origin_z + nlz;
            r.block_cat = cell_cat(map, nlx, aly, nlz); r.breakable = is_breakable(r.block_cat);
            return Obstruction::Wall;
        }
        // Open / Unknown / Water: a void below? (a real gap if no floor for 4+ blocks down)
        int drop_depth = 0;
        for (int dy = 0; dy <= 4; ++dy) { if (walkable(map, nlx, aly - dy, nlz)) break; ++drop_depth; }
        if (drop_depth >= 4) {
            r.obstruction = Obstruction::Gap;
            r.block_x = map.origin_x + prev_lx; r.block_y = map.origin_y + aly; r.block_z = map.origin_z + prev_lz;
            r.block_cat = cell_cat(map, prev_lx, aly, prev_lz); r.breakable = false;
            return Obstruction::Gap;
        }
        // Shallow void / UNKNOWN ahead: a wall of unknown make-up.
        r.obstruction = Obstruction::Wall;
        r.block_x = map.origin_x + nlx; r.block_y = map.origin_y + aly; r.block_z = map.origin_z + nlz;
        r.block_cat = cell_cat(map, nlx, aly, nlz); r.breakable = false;
        return Obstruction::Wall;
    }

    r.obstruction = Obstruction::Unreachable;
    r.block_x = r.block_y = r.block_z = 0; r.block_cat = 0; r.breakable = false;
    return Obstruction::Unreachable;
}

// ── UB-A: Escape-frontier score ──────────────────────────────────────────────────────────────────
// Scores a perceived walkable cell for its desirability as an escape destination.
//   light_weight × light[cell]           — toward sky/daylight (the honest luminosity gradient)
//   open_weight  × perceived_open_nbrs   — less enclosed (more directions to continue moving)
// "Perceived open" means: raw != 0 (not UNKNOWN), cat != LAVA, not a solid-blocking material.
// Called only on cells known to be perceived (raw != 0); UNKNOWN (byte-0) neighbours are excluded.
inline float escape_score_of(const LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    constexpr float kEscLW = 2.0f;   // light[] weight: prefer toward daylight
    constexpr float kEscOW = 1.0f;   // open-neighbour weight: prefer less-enclosed cells
    static constexpr int edx[6]={1,-1,0,0,0,0}, edy[6]={0,0,1,-1,0,0}, edz[6]={0,0,0,0,1,-1};
    const float lv = static_cast<float>(m.light[cell_of(lx, ly, lz)]);
    int open = 0;
    for (int i = 0; i < 6; ++i) {
        const std::uint8_t raw = cell_raw(m, lx+edx[i], ly+edy[i], lz+edz[i]);
        if (raw == 0u) continue;                   // UNKNOWN: not perceived — never count as open
        const std::uint8_t cat = raw & lm::kCatMask;
        if (cat != bk::LAVA && !is_solid_blocking(cat)) ++open;   // air/walkable/water/plant = open
    }
    return kEscLW * lv + kEscOW * static_cast<float>(open);
}

}  // namespace

// ── local_nav ──────────────────────────────────────────────────────────────────────────────────
NavResult local_nav(const sh::LocalMapPayload& map, float ax, float ay, float az,
                    float goal_x, float goal_y, float goal_z,
                    NavArena& arena) noexcept {
    NavResult r{};
    fill_dir(r, ax, ay, az, goal_x, goal_y, goal_z);

    // floor (not truncate): block coords floor toward -inf, and the mod's localmap origin is from
    // blockPosition() (floored). static_cast<int> truncates toward zero → off-by-one at NEGATIVE coords
    // (agent at x=-97.3 → cell 25 = the +x wall, not 24 = its air cell → "I'm inside stone" → no path).
    const int alx = static_cast<int>(std::floor(ax)) - map.origin_x;
    const int aly = static_cast<int>(std::floor(ay)) - map.origin_y;
    const int alz = static_cast<int>(std::floor(az)) - map.origin_z;
    const int glx = static_cast<int>(std::floor(goal_x)) - map.origin_x;
    const int gly = static_cast<int>(std::floor(goal_y)) - map.origin_y;
    const int glz = static_cast<int>(std::floor(goal_z)) - map.origin_z;

    build_graph(map);

    if (!in_bounds(alx, aly, alz)) {
        r.obstruction = Obstruction::Unreachable;
        return r;
    }
    // START SNAP (obstacle course 6, live): the agent PHYSICALLY stands at the start cell — that
    // is ground truth — yet the map can refuse the walkable bit there (a pressure plate / carpet /
    // string from the operator's redstone has a collision shape, so cellPassable fails). The old
    // hard fail froze the agent forever on its own cell. Baritone-style: snap the start to the
    // nearest walkable node within the 3×3×(±1) box around the body; only if NOTHING standable
    // surrounds the agent is Unreachable honest.
    phyriad::search::NodeId start_node = phyriad::search::kInvalidNode;
    if (walkable(map, alx, aly, alz))
        start_node = s_cell_node[cell_of(alx, aly, alz)];
    if (start_node == phyriad::search::kInvalidNode) {
        for (int dy = 0; dy <= 1 && start_node == phyriad::search::kInvalidNode; ++dy)
            for (int sy = 0; sy <= (dy == 0 ? 0 : 1) && start_node == phyriad::search::kInvalidNode; ++sy) {
                const int yy = aly + (sy == 0 ? dy : -dy);
                for (int dz2 = -1; dz2 <= 1 && start_node == phyriad::search::kInvalidNode; ++dz2)
                    for (int dx2 = -1; dx2 <= 1 && start_node == phyriad::search::kInvalidNode; ++dx2) {
                        if (dx2 == 0 && dz2 == 0 && yy == aly) continue;
                        if (!in_bounds(alx + dx2, yy, alz + dz2)) continue;
                        if (!walkable(map, alx + dx2, yy, alz + dz2)) continue;
                        start_node = s_cell_node[cell_of(alx + dx2, yy, alz + dz2)];
                    }
            }
    }
    if (start_node == phyriad::search::kInvalidNode) {
        r.obstruction = Obstruction::Unreachable;
        return r;
    }

    const phyriad::search::NodeId frontier = find_frontier(map, alx, aly, alz, glx, gly, glz);
    if (frontier != phyriad::search::kInvalidNode && frontier != start_node) {
        ACtx ctx{ &s_graph, glx, gly, glz };
        std::uint32_t path_len = 0u;
        if (phyriad::search::astar(s_graph, start_node, frontier, wfn, hfn, &ctx,
                                   arena, s_path, &path_len) && path_len >= 1u) {
            fill_step_from_path(map, path_len, r);   // a path toward the goal exists → take it
            return r;
        }
    }

    // ── PF1 PARTIAL COMMITMENT (obstacle course 5, 2026-08-08) ────────────────────────────────
    // The exact-frontier A* failed: the node nearest the goal lives in an UNREACHABLE component
    // (severed terrain — e.g. course legs beyond every jump shape). The old behavior froze at
    // the start ("no path" with the goal 15 blocks of walkable progress away). Advance anyway:
    // flood the REACHABLE component from the agent, path to ITS node nearest the goal, and let
    // the agent walk every leg physics allows. When it arrives there, the next replan finds
    // best == its own cell and falls through to the honest boundary diagnosis. This is the
    // primitive form of PF1's commitment ladder (PATHFINDING_MASTER_PLAN §3).
    {
        std::uint32_t nvis = 0u;
        phyriad::search::bfs(s_graph, start_node, phyriad::search::kInvalidNode, arena, s_path, &nvis);
        if (nvis > 1u) {
            const int cglx2 = glx < 0 ? 0 : glx >= lm::kSide ? lm::kSide - 1 : glx;
            const int cglz2 = glz < 0 ? 0 : glz >= lm::kSide ? lm::kSide - 1 : glz;
            float best_d2 = 1e30f;
            phyriad::search::NodeId best = phyriad::search::kInvalidNode;
            for (std::uint32_t i = 0; i < nvis; ++i) {
                const phyriad::search::NodeId v = s_path[i];
                if (v == start_node) continue;
                const LC vc = coord_of(static_cast<int>(s_graph.node(v).cell));
                const float dx2 = static_cast<float>(cglx2 - vc.x);
                const float dz2 = static_cast<float>(cglz2 - vc.z);
                const float d2v = dx2 * dx2 + dz2 * dz2;
                if (d2v < best_d2) { best_d2 = d2v; best = v; }
            }
            // Commit only on REAL progress (≥2.5 blocks closer to the goal). Marginal flank
            // cells must NOT rob the boundary diagnosis (T4/T5: Recovery needs Wall/Gap verdicts
            // AT the obstacle); multi-leg advances (whole course sections) clear this easily.
            const float sdx = static_cast<float>(cglx2 - alx), sdz = static_cast<float>(cglz2 - alz);
            const float sd  = std::sqrt(sdx * sdx + sdz * sdz);
            if (best != phyriad::search::kInvalidNode
                && std::sqrt(best_d2) <= sd - 2.5f) {
                const LC bc = coord_of(static_cast<int>(s_graph.node(best).cell));
                ACtx pctx{ &s_graph, bc.x, bc.y, bc.z };
                std::uint32_t plen = 0u;
                if (phyriad::search::astar(s_graph, start_node, best, wfn, hfn, &pctx,
                                           arena, s_path, &plen) && plen >= 1u) {
                    fill_step_from_path(map, plen, r);
                    return r;
                }
            }
        }
    }

    // No goal-ward path. If the goal is OUTSIDE the localmap (frontier-explore) and we're enclosed,
    // climb toward the brightest reachable cell (the exit toward daylight) instead of pressing a wall.
    const bool goal_outside = glx < 0 || glx >= lm::kSide || gly < 0 || gly >= lm::kSide
                           || glz < 0 || glz >= lm::kSide;
    if (goal_outside) {
        const phyriad::search::NodeId light_node = find_light_frontier(map, start_node);
        if (light_node != phyriad::search::kInvalidNode && light_node != start_node) {
            const LC lc = coord_of(static_cast<int>(s_graph.node(light_node).cell));
            ACtx lctx{ &s_graph, lc.x, lc.y, lc.z };
            std::uint32_t len2 = 0u;
            if (phyriad::search::astar(s_graph, start_node, light_node, wfn, hfn, &lctx,
                                       arena, s_path, &len2) && len2 >= 1u) {
                fill_step_from_path(map, len2, r);   // head toward the light (honest exit-explore)
                return r;
            }
        }
    }

    diagnose(map, alx, aly, alz, glx, gly, glz, r);
    return r;
}

// ── local_nav_set_pick_tier ───────────────────────────────────────────────────────────────────
// Exposed outside the anonymous namespace so it matches the header declaration.
void local_nav_set_pick_tier(std::uint8_t tier) noexcept { s_pick_tier = tier; }

// ── local_nav_set_place_blocks (BRIDGE, obstacle course 6) ───────────────────────────────────
void local_nav_set_place_blocks(std::uint32_t n) noexcept { s_place_blocks = n; }

// ── TOUCH-NAV public API (learned-blocked world cells; see LocalNav.hpp) ─────────────────────────
void local_nav_touch_tick(std::uint64_t now_tick) noexcept {
    s_now_tick = now_tick;
    for (std::uint32_t i = 0; i < tn::kTouchBlockCap; ++i)              // decay: drop expired entries
        if (s_touch[i].expire != 0u && s_touch[i].expire <= now_tick) s_touch[i] = TouchBlock{};
}

void local_nav_mark_blocked(std::int32_t wx, std::int32_t wy, std::int32_t wz,
                            std::int32_t fx, std::int32_t fy, std::int32_t fz,
                            std::uint64_t now_tick) noexcept {
    (void)fy;
    s_now_tick = now_tick;
    const std::uint64_t exp = now_tick + tn::kTouchBlockTtl;
    const int dx = wx - fx, dz = wz - fz;                               // failed-entry cardinal (telemetry)
    const std::uint8_t dir = (dx > 0) ? 0u : (dx < 0) ? 1u : (dz > 0) ? 2u : 3u;
    // Refresh the TTL if this cell is already tracked.
    for (std::uint32_t i = 0; i < tn::kTouchBlockCap; ++i)
        if (s_touch[i].expire != 0u && s_touch[i].wx == wx && s_touch[i].wy == wy && s_touch[i].wz == wz) {
            s_touch[i].expire = exp; s_touch[i].from_dir = dir; return;
        }
    // Insert into the first empty slot.
    for (std::uint32_t i = 0; i < tn::kTouchBlockCap; ++i)
        if (s_touch[i].expire == 0u) { s_touch[i] = TouchBlock{wx, wy, wz, exp, dir}; return; }
    // Ring full → evict the soonest-expiring entry (never a silent no-op).
    std::uint32_t victim = 0u; std::uint64_t soonest = s_touch[0].expire;
    for (std::uint32_t i = 1; i < tn::kTouchBlockCap; ++i)
        if (s_touch[i].expire < soonest) { soonest = s_touch[i].expire; victim = i; }
    s_touch[victim] = TouchBlock{wx, wy, wz, exp, dir};
}

void local_nav_clear_blocked_cell(std::int32_t wx, std::int32_t wy, std::int32_t wz) noexcept {
    for (std::uint32_t i = 0; i < tn::kTouchBlockCap; ++i)
        if (s_touch[i].expire != 0u && s_touch[i].wx == wx && s_touch[i].wy == wy && s_touch[i].wz == wz)
            s_touch[i] = TouchBlock{};
}

void local_nav_clear_blocked() noexcept {
    for (std::uint32_t i = 0; i < tn::kTouchBlockCap; ++i) s_touch[i] = TouchBlock{};
}

std::uint32_t local_nav_blocked_count() noexcept {
    std::uint32_t n = 0u;
    for (std::uint32_t i = 0; i < tn::kTouchBlockCap; ++i)
        if (s_touch[i].expire != 0u && s_touch[i].expire > s_now_tick) ++n;
    return n;
}

bool local_nav_is_blocked(std::int32_t wx, std::int32_t wy, std::int32_t wz) noexcept {
    for (std::uint32_t i = 0; i < tn::kTouchBlockCap; ++i)
        if (s_touch[i].expire > s_now_tick && s_touch[i].wx == wx && s_touch[i].wy == wy && s_touch[i].wz == wz)
            return true;
    return false;
}

// ── local_nav_escape ──────────────────────────────────────────────────────────────────────────
// UB-A: committed escape toward the nearest perceived-open frontier. See LocalNav.hpp.
//
// Algorithm (5 steps):
//  1. Build the same dig-aware nav graph as local_nav (s_pick_tier gates dig edges).
//  2. BFS-flood from the agent's start node to enumerate all graph-reachable nodes.
//  3. Score every reachable WALKABLE node by escape_score_of; pick the highest-scoring
//     frontier that beats the agent's own score. (BFS visit order is nearest-first, so
//     equal-score ties are broken automatically by proximity.)
//  4. Run A* to the best frontier (if found) → fill_step_from_path: the result is a walk
//     step if the path is all-walkable, or a dig_step the first time A* passes through a
//     dig node. This naturally emits "dig the wall between you and the open side".
//  5. Boxed fallback: if no walkable cell scored better than the agent's own position
//     (fully enclosed, no reachable exit), commit to dig the adjacent perceived breakable
//     wall that scores highest (wall light + 2× beyond-wall light as the "toward-daylight"
//     proxy). D-13: UNKNOWN (byte-0) and LAVA are NEVER targeted in step 4 or 5.
//     has_path=false only when there is neither a reachable escape NOR any breakable wall
//     (supervisor should reveal-sweep to fill the localmap).
//
// Dogmas: D-2 zero-alloc (all state in BSS / caller arena — operator-new == 0, measured
// in the test); D-4 fixed-cap (kNavMaxNodes/Edges, 6 directions); D-7 noexcept; D-13 honesty.
NavResult local_nav_escape(const sh::LocalMapPayload& m,
                            float px, float py, float pz, NavArena& arena) noexcept {
    NavResult r{};
    // goal_dy=+1: the escape is generally "upward" — useful for the supervisor's arbitration.
    r.goal_dy = 1;

    // floor (not truncate) — see local_nav: static_cast<int> truncates toward zero, mislocating the
    // agent on the adjacent wall at NEGATIVE coords → instant no-path before any escape logic runs.
    const int alx = static_cast<int>(std::floor(px)) - m.origin_x;
    const int aly = static_cast<int>(std::floor(py)) - m.origin_y;
    const int alz = static_cast<int>(std::floor(pz)) - m.origin_z;

    // ── Step 1: reuse the identical dig-aware graph build ─────────────────────────────────────
    build_graph(m);

    if (!in_bounds(alx, aly, alz) || !walkable(m, alx, aly, alz)) {
        r.has_path = false; r.obstruction = Obstruction::Unreachable; return r;
    }
    const phyriad::search::NodeId start_node = s_cell_node[cell_of(alx, aly, alz)];
    if (start_node == phyriad::search::kInvalidNode) {
        r.has_path = false; r.obstruction = Obstruction::Unreachable; return r;
    }

    // ── Step 2: BFS-flood to enumerate all graph-reachable nodes ─────────────────────────────
    // s_arena and s_path are the file-static BSS buffers (zero-alloc D-2); same pattern as
    // find_light_frontier.  s_path[0..nvis) is BFS visit order (nearest cells first).
    std::uint32_t nvis = 0u;
    phyriad::search::bfs(s_graph, start_node, phyriad::search::kInvalidNode,
                         s_arena, s_path, &nvis);

    // ── Step 3: score every reachable WALKABLE node; pick the best escape frontier ─────────────
    const float agent_score = escape_score_of(m, alx, aly, alz);
    float        best_score   = agent_score;   // must beat agent's own score to be a real escape
    phyriad::search::NodeId best_frontier = phyriad::search::kInvalidNode;

    for (std::uint32_t i = 0u; i < nvis; ++i) {
        const phyriad::search::NodeId v = s_path[i];
        if (v == start_node) continue;
        // Only walkable nodes are valid stand-targets; dig nodes are intermediate steps only.
        if (!(m.cell[s_graph.node(v).cell] & lm::kWalkable)) continue;
        const LC vc = coord_of(static_cast<int>(s_graph.node(v).cell));
        const float sc = escape_score_of(m, vc.x, vc.y, vc.z);
        if (sc > best_score) { best_score = sc; best_frontier = v; }
    }

    // ── Step 4: A* to the best frontier ──────────────────────────────────────────────────────
    if (best_frontier != phyriad::search::kInvalidNode) {
        const LC lc = coord_of(static_cast<int>(s_graph.node(best_frontier).cell));
        ACtx ctx{ &s_graph, lc.x, lc.y, lc.z };
        std::uint32_t path_len = 0u;
        if (phyriad::search::astar(s_graph, start_node, best_frontier, wfn, hfn, &ctx,
                                   arena, s_path, &path_len) && path_len >= 1u) {
            fill_step_from_path(m, path_len, r);   // walk or dig, depending on the path cells
            return r;
        }
    }

    // ── Step 5: Boxed fallback — commit to dig a PERCEIVED breakable wall ────────────────────
    // No reachable walkable cell scored better than the agent's own position.  The world is
    // fully manipulable: even when the A* found no walkable escape, a perceived breakable wall
    // TOWARD the brightest perceived direction is a valid exit we should commit to.
    // Score each wall direction: light[wall] + 2×light[beyond] as an honest "toward-daylight"
    // proxy. NEVER target UNKNOWN (byte-0) or LAVA (D-13 honesty).
    // TIER FIX (2026-08-08, the module census's defect #1): this fallback ignored s_pick_tier —
    // at tier 0 it commanded a bare-handed agent to mine stone (a lie about capability). The
    // dig-edge builder skips dig nodes at tier 0 (:85); the fallback now honors the same rule.
    if (s_pick_tier == 0u) {
        r.has_path    = false;
        r.obstruction = Obstruction::Unreachable;   // same verdict as truly-boxed: no honest exit
        return r;
    }
    static constexpr int BDX[6]={1,-1,0,0,0,0};
    static constexpr int BDY[6]={0,0,1,-1,0,0};
    static constexpr int BDZ[6]={0,0,0,0,1,-1};
    int   best_wall_dir = -1;
    float best_wall_sc  = -1.0f;

    for (int d = 0; d < 6; ++d) {
        const int nx = alx + BDX[d], ny = aly + BDY[d], nz = alz + BDZ[d];
        if (!in_bounds(nx, ny, nz)) continue;
        const std::uint8_t raw = cell_raw(m, nx, ny, nz);
        if (raw == 0u) continue;               // UNKNOWN → not perceived → never dig (D-13)
        const std::uint8_t cat = raw & lm::kCatMask;
        if (cat == bk::LAVA) continue;         // LAVA → ∞ — never dig into it (D-13)
        if (!is_breakable(cat)) continue;      // only breakable solids can be mined out
        // Score = wall's own light + bonus for the perceived cell just beyond the wall.
        float sc = static_cast<float>(m.light[cell_of(nx, ny, nz)]);
        const int bx = nx + BDX[d], by = ny + BDY[d], bz = nz + BDZ[d];
        if (in_bounds(bx, by, bz)) {
            const std::uint8_t braw = cell_raw(m, bx, by, bz);
            if (braw != 0u && (braw & lm::kCatMask) != bk::LAVA)
                sc += 2.0f * static_cast<float>(m.light[cell_of(bx, by, bz)]);
        }
        if (sc > best_wall_sc) { best_wall_sc = sc; best_wall_dir = d; }
    }

    if (best_wall_dir >= 0) {
        // Commit to dig this perceived wall: has_path=true, dig_step=true, step_* = wall centre.
        const int nx = alx + BDX[best_wall_dir];
        const int ny = aly + BDY[best_wall_dir];
        const int nz = alz + BDZ[best_wall_dir];
        r.has_path    = true;
        r.dig_step    = true;
        r.obstruction = Obstruction::None;
        r.step_x = static_cast<float>(m.origin_x + nx) + 0.5f;
        r.step_y = static_cast<float>(m.origin_y + ny);
        r.step_z = static_cast<float>(m.origin_z + nz) + 0.5f;
        return r;
    }

    // Truly boxed: every adjacent cell is UNKNOWN or LAVA.  Supervisor should reveal-sweep.
    r.has_path    = false;
    r.obstruction = Obstruction::Unreachable;
    return r;
}

// ── local_nav_micro ───────────────────────────────────────────────────────────────────────────
// NAV-A: goal-directed, reach-bounded local step. See LocalNav.hpp + PHYRIAGER_MICROPATH_NAV §1.
//
// Algorithm (5 steps):
//  1. Floor agent/goal cells (static_cast<int>(floor), NOT truncate — c648b8f fix). Validate.
//  2. Reuse build_graph (same BSS s_graph; D-2 zero-alloc). Run A* to the nearest perceivable
//     frontier (find_frontier). If the A* path is ≥ 2 cells, take path[1] — the immediate
//     neighbour — as the micro-step with reach-bounding: walkable → WALK, adjacent (|d|≤1)
//     breakable → DIG at tier≥1, non-adjacent → WALK to close the gap (never a far dig).
//  3. No A* path (enclosed / goal unreachable in the current localmap) → greedy goal-ward
//     local step (step 4).
//  4. GREEDY: scan every kReachCells=1 neighbour (|dx|,|dy|,|dz| ≤ 1). For each:
//     – skip UNKNOWN (byte-0) and LAVA (D-13 honesty).
//     – walkable cell that reduces dist-to-goal → walk candidate.
//     – breakable cell at tier≥1 that reduces dist-to-goal → dig candidate.
//     Down-diagonal (dx,−1,dz) digs ARE allowed — this is the staircase-descend primitive (the
//     agent mines the forward-down cell then steps into it next tick via gravity/fall).
//     Walkable walks are preferred over digs. Pick the candidate with smallest dist².
//  5. has_path=false only when no goal-ward walkable or breakable neighbour exists.
//
// Dogmas: D-2 (all state in BSS s_graph/s_arena/s_path + caller arena; zero-alloc measured in
// test); D-4 (kNavMaxNodes/Edges, 22 greedy offsets); D-7 noexcept; D-13 honesty.
NavResult local_nav_micro(const sh::LocalMapPayload& m,
                          float px, float py, float pz,
                          float gx, float gy, float gz,
                          NavArena& arena) noexcept {
    NavResult r{};
    fill_dir(r, px, py, pz, gx, gy, gz);

    // ── Step 1: floor-based cell coords (c648b8f fix: floor not truncate) ────────────────────
    const int alx = static_cast<int>(std::floor(px)) - m.origin_x;
    const int aly = static_cast<int>(std::floor(py)) - m.origin_y;
    const int alz = static_cast<int>(std::floor(pz)) - m.origin_z;
    const int glx = static_cast<int>(std::floor(gx)) - m.origin_x;
    const int gly = static_cast<int>(std::floor(gy)) - m.origin_y;
    const int glz = static_cast<int>(std::floor(gz)) - m.origin_z;

    if (!in_bounds(alx, aly, alz) || !walkable(m, alx, aly, alz)) {
        r.obstruction = Obstruction::Unreachable;
        return r;
    }

    // ── Step 2: reuse the shared dig-aware graph build (zero-alloc: same BSS s_graph) ────────
    build_graph(m);

    const phyriad::search::NodeId start_node = s_cell_node[cell_of(alx, aly, alz)];
    if (start_node == phyriad::search::kInvalidNode) {
        r.obstruction = Obstruction::Unreachable;
        return r;
    }

    // Run A* to the nearest perceivable frontier toward the goal.
    const phyriad::search::NodeId frontier = find_frontier(m, alx, aly, alz, glx, gly, glz);
    std::uint32_t path_len = 0u;
    bool has_astar = false;
    if (frontier != phyriad::search::kInvalidNode && frontier != start_node) {
        ACtx ctx{ &s_graph, glx, gly, glz };
        has_astar = phyriad::search::astar(s_graph, start_node, frontier, wfn, hfn, &ctx,
                                           arena, s_path, &path_len)
                    && path_len >= 2u;   // need start + at least one step
    }

    // ── Step 3: reach-bounded first step from the A* path ────────────────────────────────────
    if (has_astar) {
        // s_path[0] = start, s_path[1] = immediate neighbour (the micro-step, no collinear merge).
        const LC next_lc = coord_of(static_cast<int>(s_graph.node(s_path[1]).cell));
        const std::uint8_t next_raw = m.cell[s_graph.node(s_path[1]).cell];
        const bool next_walkable = (next_raw & lm::kWalkable) != 0u;

        r.has_path    = true;
        r.obstruction = Obstruction::None;
        r.step_x = static_cast<float>(m.origin_x + next_lc.x) + 0.5f;
        r.step_y = static_cast<float>(m.origin_y + next_lc.y);
        r.step_z = static_cast<float>(m.origin_z + next_lc.z) + 0.5f;

        if (next_walkable) {
            // Walkable cell → WALK into it (advance; includes jump-gap 2 blocks away).
            r.dig_step = false;
        } else {
            // Dig node (breakable solid). By construction (Pass 1b) always adjacent (|d|≤1).
            // Adjacency safety guard: kReachCells=1 — never emit a far dig.
            const int adx = next_lc.x - alx, ady = next_lc.y - aly, adz = next_lc.z - alz;
            const bool adj = adx >= -1 && adx <= 1 && ady >= -1 && ady <= 1 && adz >= -1 && adz <= 1;
            r.dig_step = adj && (s_pick_tier >= 1u);
            // If somehow non-adjacent or no pickaxe: walk toward it to close the gap.
        }
        return r;
    }

    // ── Step 4: No A* path — greedy goal-ward local step ─────────────────────────────────────
    // Scan all kReachCells=1 neighbours (|d|≤1 per axis). Pick the one that MOST reduces
    // dist-to-goal and is executable. Down-diagonal (dx,−1,dz) digs = staircase-descend.
    // D-13: UNKNOWN (byte 0) and LAVA are NEVER targeted.
    static constexpr struct MNbr { int dx, dy, dz; } kMicNbrs[] = {
        // Cardinal (same level) — cleanest walk candidates
        { 1, 0, 0}, {-1, 0, 0}, { 0, 0, 1}, { 0, 0,-1},
        // Direct down: fall into the cell below (gravity in MC)
        { 0,-1, 0},
        // Step-up: forward + 1 up (for ascent toward an upper goal)
        { 1, 1, 0}, {-1, 1, 0}, { 0, 1, 1}, { 0, 1,-1},
        // Step-down / down-diagonal: the staircase-DESCENT primitive (mine floor-forward → step in)
        { 1,-1, 0}, {-1,-1, 0}, { 0,-1, 1}, { 0,-1,-1},
        // Down-corner diagonal (full 3-D down-diagonal reach)
        { 1,-1, 1}, { 1,-1,-1}, {-1,-1, 1}, {-1,-1,-1},
        // Same-level diagonals (diagonal approach to goal)
        { 1, 0, 1}, { 1, 0,-1}, {-1, 0, 1}, {-1, 0,-1},
        // Directly up (for goals above; mines ceiling or steps up)
        { 0, 1, 0},
    };
    constexpr int kNMic = static_cast<int>(sizeof(kMicNbrs) / sizeof(kMicNbrs[0]));  // 22

    // Agent's world block-centre for dist² computation.
    const float ax_w = static_cast<float>(m.origin_x + alx) + 0.5f;
    const float ay_w = static_cast<float>(m.origin_y + aly);
    const float az_w = static_cast<float>(m.origin_z + alz) + 0.5f;
    const float cdx = ax_w - gx, cdy = ay_w - gy, cdz = az_w - gz;
    const float cur_d2 = cdx*cdx + cdy*cdy + cdz*cdz;

    int   best_walk = -1;  float best_walk_d2 = cur_d2;   // only beat current distance
    int   best_dig  = -1;  float best_dig_d2  = cur_d2;

    for (int i = 0; i < kNMic; ++i) {
        const int nx = alx + kMicNbrs[i].dx;
        const int ny = aly + kMicNbrs[i].dy;
        const int nz = alz + kMicNbrs[i].dz;
        if (!in_bounds(nx, ny, nz)) continue;
        const std::uint8_t raw = m.cell[cell_of(nx, ny, nz)];
        if (raw == 0u) continue;               // UNKNOWN → never target (D-13)
        const std::uint8_t cat = raw & lm::kCatMask;
        if (cat == bk::LAVA) continue;         // LAVA → never target (D-13)

        // Distance² from this neighbour's block-centre to the goal.
        const float nwx = static_cast<float>(m.origin_x + nx) + 0.5f;
        const float nwy = static_cast<float>(m.origin_y + ny);
        const float nwz = static_cast<float>(m.origin_z + nz) + 0.5f;
        const float ddx = nwx - gx, ddy = nwy - gy, ddz = nwz - gz;
        const float d2 = ddx*ddx + ddy*ddy + ddz*ddz;

        // TOUCH-NAV: a learned-blocked neighbour is NOT a walk candidate (physics refused it). If it is
        // breakable it falls to the dig branch below (mine it); if phantom-air it is simply skipped.
        const bool blk = blocked_local(cell_of(nx, ny, nz));
        if ((raw & lm::kWalkable) && !blk) {
            if (d2 < best_walk_d2) { best_walk_d2 = d2; best_walk = i; }
        } else if (is_breakable(cat) && s_pick_tier >= 1u) {
            // Breakable solid: adjacent by definition (all kMicNbrs offsets are |d|≤1).
            if (dig_edge_cost(cat) > 0.0f && d2 < best_dig_d2) { best_dig_d2 = d2; best_dig = i; }
        }
    }

    // Pick the neighbour that gets CLOSEST to the goal. A walk wins ties (free + certain), but a dig
    // that gets STRICTLY closer beats a marginal walk — so a mostly-DOWN goal digs the staircase down
    // (Δdist≈1/step) instead of circling horizontally toward the goal's x/z (Δ≈0.1) and never descending.
    constexpr float kDigBias = 0.01f;   // walk wins near-ties; a dig must be strictly closer to win
    int  chosen = -1; bool chosen_dig = false;
    if (best_dig >= 0 && (best_walk < 0 || best_dig_d2 < best_walk_d2 - kDigBias)) {
        chosen = best_dig; chosen_dig = true;
    } else if (best_walk >= 0) {
        chosen = best_walk; chosen_dig = false;
    }
    if (chosen >= 0) {
        const int nx = alx + kMicNbrs[chosen].dx;
        const int ny = aly + kMicNbrs[chosen].dy;
        const int nz = alz + kMicNbrs[chosen].dz;
        r.has_path = true; r.obstruction = Obstruction::None; r.dig_step = chosen_dig;
        r.step_x = static_cast<float>(m.origin_x + nx) + 0.5f;
        r.step_y = static_cast<float>(m.origin_y + ny);
        r.step_z = static_cast<float>(m.origin_z + nz) + 0.5f;
        return r;
    }

    // ── Step 5: no executable step toward the goal ───────────────────────────────────────────
    // Every goal-ward neighbour is UNKNOWN or LAVA — supervisor should reveal-sweep.
    r.has_path    = false;
    r.obstruction = Obstruction::Unreachable;
    return r;
}

// ── follow_step ───────────────────────────────────────────────────────────────────────────────
void follow_step(const NavResult& nr, sh::RawCommand& out) noexcept {
    if (!nr.has_path) return;
    if (nr.dig_step) {
        // FR-MININGNAV A: mine the next cell in place — do NOT walk into unbroken rock.
        // attack=1 holds the mine key; has_move=0 keeps the agent still; hold_slot=0x40 signals the
        // mod to ensure the best pickaxe is in hand. The brain (Piece B) sets yaw/pitch from
        // (nr.step_x, nr.step_y, nr.step_z) − agent_eye so the swing faces the block.
        out.has_move  = 0u;
        out.walk      = 0u;
        out.attack    = 1u;
        out.hold_slot = 0x40u;   // mod equips best pickaxe before the swing
    } else {
        // Walk/step as before (unchanged behaviour for non-dig steps).
        out.has_move = 1u;
        out.move_x   = nr.step_x;
        out.move_z   = nr.step_z;
        out.walk     = 1u;
        if (nr.step_y > 0.4f) out.jump = 1u;   // step-up / jump hop
    }
}

}  // namespace phyriad::voyager
// Made with my soul - Swately <3
