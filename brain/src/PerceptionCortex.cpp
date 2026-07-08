// apps/voyager_agent/src/PerceptionCortex.cpp
// Perception cortex implementation — Vista layer 2 (FR-PHYRIAGER-4).
// See PerceptionCortex.hpp for the contract.
//
// Reuses architecture::PheromoneChannel<float,64> for the decaying grid + gradient
// (D-12 no-reinvent). All deposits come from shm::RawPerception cells (D-13 honesty).
// Affordance mapping mirrors block::* from ShmChannels.hpp (D-16 single source).
#include "voyager/PerceptionCortex.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace phyriad::voyager {

namespace {

constexpr double kPi = 3.14159265358979323846;

// Peril deposit amounts (deposited per ingest tick; decay erodes them over time).
constexpr float kPerilHi  = 4.0f;   // lava, visible hostile / creeper
constexpr float kPerilMed = 2.0f;   // water, drop hazard (> 3 block fall)

// Navigation weights.
// kWPeril: peril gradient → cost contribution. At radius=2 the gradient at a freshly
// deposited cell (4.0) sums to ~4× the centre value (weighted neighbourhood), so this
// weight yields a peril cost ~3.2 — large enough to route around but not to fully freeze.
constexpr float kWPeril         = 0.2f;
// kWUnknown: small penalty for unseen cells (encourages exploration of known terrain).
constexpr float kWUnknown       = 0.1f;
// Below this seen-field value a cell is considered unknown.
constexpr float kEpsilonSeen    = 0.01f;
// When ALL 8 directions have cost > this the agent is boxed in → dig-out may arm.
constexpr float kBlockedThreshold = 0.5f;
// How far ahead (in grid blocks) to sample the peril gradient per direction.
constexpr int kLookaheadBlocks  = 3;
// Gradient read radius (25 cells for (2r+1)² = 5×5 neighbourhood).
constexpr std::uint32_t kGradRadius = 2u;

// 8 compass directions in world X/Z (not MC compass — labels are for digest only).
struct Dir { float dx, dz; const char* name; };
constexpr Dir kDirs[8] = {
    {  0.0f,      1.0f,     "N"  },   // world +Z
    {  0.7071f,   0.7071f,  "NE" },
    {  1.0f,      0.0f,     "E"  },   // world +X
    {  0.7071f,  -0.7071f,  "SE" },
    {  0.0f,     -1.0f,     "S"  },   // world -Z
    { -0.7071f,  -0.7071f,  "SW" },
    { -1.0f,      0.0f,     "W"  },   // world -X
    { -0.7071f,   0.7071f,  "NW" },
};

// World block coordinate → grid index (wraps mod 64, handles negative coords correctly).
inline std::uint32_t to_grid(std::int32_t world_coord) noexcept {
    return static_cast<std::uint32_t>(world_coord) & 63u;
}

} // anonymous namespace

// ── ingest ───────────────────────────────────────────────────────────────────────────
void PerceptionCortex::ingest(const shm::RawPerception& p) noexcept {
    // Capture the agent's block origin for this sweep (used by best_heading).
    ox_ = static_cast<std::int32_t>(std::floor(static_cast<double>(p.px)));
    oz_ = static_cast<std::int32_t>(std::floor(static_cast<double>(p.pz)));

    using RP = shm::RawPerception;
    const int COLS = RP::kVisCols, ROWS = RP::kVisRows;
    const double pitchD = static_cast<double>(p.pitch);
    const double yawD   = static_cast<double>(p.yaw);
    const double pyD    = static_cast<double>(p.py);

    // Classify each fan ray that actually hit something into grid deposits.
    // Honesty gate: we only deposit from cells in RawPerception — no world access.
    for (int r = 0; r < ROWS; ++r) {
        // Pitch angle for this fan row (MC: positive pitch = looking down).
        const double pa = (pitchD + RP::kVisHalfV * (2.0 * r / (ROWS - 1) - 1.0)) * kPi / 180.0;
        const double cp = std::cos(pa);
        const double sp = std::sin(pa);   // positive → downward direction in MC

        for (int c = 0; c < COLS; ++c) {
            const auto& ray = p.vision[r * COLS + c];
            if (ray.dist >= static_cast<float>(RP::kRayMax)) continue;   // open air — nothing to deposit

            const double ya = (yawD + RP::kVisHalfH * (2.0 * c / (COLS - 1) - 1.0)) * kPi / 180.0;
            // MC look direction for (ya, pa): (-cos(pa)*sin(ya), -sin(pa), cos(pa)*cos(ya))
            const double dist = static_cast<double>(ray.dist);
            const double hx   = static_cast<double>(p.px) + (-cp * std::sin(ya)) * dist;
            const double hz   = static_cast<double>(p.pz) + ( cp * std::cos(ya)) * dist;
            const double hy   = pyD + (-sp) * dist;   // hit Y (−sin because MC +pitch = down)

            const auto gx = to_grid(static_cast<std::int32_t>(std::floor(hx)));
            const auto gz = to_grid(static_cast<std::int32_t>(std::floor(hz)));

            // Every perceived hit marks the cell as seen (recency marker).
            seen_.deposit(gx, gz, 1.0f);

            // Affordance classification → peril deposit.
            // Mirrors block::* from ShmChannels.hpp (D-16 single source — no magic numbers).
            const auto cat = static_cast<std::uint16_t>(ray.cat);
            if (cat == shm::block::LAVA) {
                peril_.deposit(gx, gz, kPerilHi);
            } else if (cat == shm::block::WATER) {
                peril_.deposit(gx, gz, kPerilMed);
            } else {
                // Drop hazard: the hit is more than 3 blocks below the player.
                // A ray pointing slightly downward hitting far below = cliff edge.
                const double drop = pyD - hy;
                if (drop > 3.0) peril_.deposit(gx, gz, kPerilMed);
            }
        }
    }

    // Visible hostile entities → peril deposit at their world cell.
    const int ec = p.entity_count > RP::kMaxEnt ? RP::kMaxEnt : static_cast<int>(p.entity_count);
    for (int i = 0; i < ec; ++i) {
        const auto& e = p.entities[i];
        const auto cat8 = static_cast<std::uint8_t>(e.cat);
        if (cat8 != static_cast<std::uint8_t>(shm::ent::HOSTILE) &&
            cat8 != static_cast<std::uint8_t>(shm::ent::CREEPER)) continue;
        const auto ex = to_grid(static_cast<std::int32_t>(std::floor(
                        static_cast<double>(p.px + e.dx))));
        const auto ez = to_grid(static_cast<std::int32_t>(std::floor(
                        static_cast<double>(p.pz + e.dz))));
        peril_.deposit(ex, ez, kPerilHi);
    }
}

// ── decay ────────────────────────────────────────────────────────────────────────────
void PerceptionCortex::decay() noexcept {
    peril_.decay_tick();   // honest forgetting: cells not re-perceived fade toward zero
    seen_.decay_tick();
}

// ── best_heading ─────────────────────────────────────────────────────────────────────
CortexHeading PerceptionCortex::best_heading(float goal_dx, float goal_dz) const noexcept {
    const float gd = std::sqrt(goal_dx * goal_dx + goal_dz * goal_dz);
    if (gd < 0.001f) return {};   // no goal vector → hold

    const float gnx = goal_dx / gd, gnz = goal_dz / gd;   // normalised goal direction

    float best_cost = 1.0e9f;
    int   best_dir  = 0;

    for (int i = 0; i < 8; ++i) {
        // Progress: dot product of candidate direction with normalised goal (range −1 to +1).
        // Higher progress = moving toward goal; the minus sign makes "closer to goal" cheaper.
        const float progress = kDirs[i].dx * gnx + kDirs[i].dz * gnz;

        // Grid cell kLookaheadBlocks ahead in this direction.
        const auto cx = to_grid(ox_ + static_cast<std::int32_t>(kDirs[i].dx * kLookaheadBlocks));
        const auto cz = to_grid(oz_ + static_cast<std::int32_t>(kDirs[i].dz * kLookaheadBlocks));

        // Peril gradient (weighted sum over a 5×5 neighbourhood — includes neighbours).
        const float peril   = peril_.read_gradient(cx, cz, kGradRadius);
        // Unseen-cell penalty: prefer explored terrain when peril is equal.
        const float seen_v  = seen_.read_cell(cx, cz);
        const float unknown = (seen_v < kEpsilonSeen) ? kWUnknown : 0.0f;

        const float cost = -progress + kWPeril * peril + unknown;
        if (cost < best_cost) { best_cost = cost; best_dir = i; }
    }

    return CortexHeading{
        kDirs[best_dir].dx,
        kDirs[best_dir].dz,
        best_cost,
        best_cost > kBlockedThreshold   // boxed_in: no direction has acceptable cost
    };
}

// ── digest ───────────────────────────────────────────────────────────────────────────
void PerceptionCortex::digest(char* out, std::size_t n) const noexcept {
    if (!out || n == 0) return;
    // Sample the 4 cardinals (indices 0/2/4/6 in kDirs) for a brief peril indicator.
    char pb[8] = {}; int pk = 0;
    for (int i : {0, 2, 4, 6}) {
        const auto cx = to_grid(ox_ + static_cast<std::int32_t>(kDirs[i].dx * kLookaheadBlocks));
        const auto cz = to_grid(oz_ + static_cast<std::int32_t>(kDirs[i].dz * kLookaheadBlocks));
        if (peril_.read_gradient(cx, cz, 1u) > 0.5f && pk < 4)
            pb[pk++] = kDirs[i].name[0];
    }
    pb[pk] = '\0';
    std::snprintf(out, n, "peril:%s", pk > 0 ? pb : "none");
}

// ── test / debug accessors ────────────────────────────────────────────────────────────
void PerceptionCortex::deposit_peril(std::uint32_t gx, std::uint32_t gz, float amount) noexcept {
    peril_.deposit(gx & 63u, gz & 63u, amount);
}

float PerceptionCortex::peril_at(std::uint32_t gx, std::uint32_t gz) const noexcept {
    return peril_.read_cell(gx & 63u, gz & 63u);
}

float PerceptionCortex::seen_at(std::uint32_t gx, std::uint32_t gz) const noexcept {
    return seen_.read_cell(gx & 63u, gz & 63u);
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
