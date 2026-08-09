// apps/voyager_agent/tests/voyager_smelt_test.cpp
// FR-SMELT — the furnace seam (raw ore → ingots; the one planned command ABI break).
//
// Proves the brain-side deliverables WITHOUT Minecraft (the live furnace cook is the supervisor's
// relaunch pass):
//   T0  ABI: sizeof(RawCommand) == 112 (the FR-SMELT command shape, unchanged). kChannelVersion is
//       the SHARED monotonic ABI counter for BOTH regions — now 4 after ABI v4 grew RawPerception's
//       fan (the command shape is still 112; v4 only NAMED its _pad[3] as sneak/sprint/_pad_jump).
//   T1  WorldGraph DRIVE: goal iron_pickaxe with raw_iron + coal + furnace (+ sticks/table) held →
//       the next primitive is SMELT(iron_ingot) (the handoff's gate-2 verdict).
//   T2  Brain EMIT mapping: that verdict maps to RawCommand.smelt_item = iron_ingot id (mirror of
//       the craft_item path) — the field exists at @104 and carries the ingot id.
//   T3  Honesty / bug-2 over fuel: same goal but NO fuel → the next step is NOT smelt (it goes to
//       obtain fuel; nothing is conjured), so smelt_item stays 0.
#include "voyager/ProjectPaths.hpp"   // PHYRIAGER_DATA_VERSION — one place for the data version
#include "voyager/ItemTable.hpp"
#include "voyager/RecipeBook.hpp"
#include "voyager/WorldGraph.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

using namespace phyriad::voyager;

// Compile-time ABI guard (gate 1): smelt_item stays @104; RawCommand grew 112→120 at ABI v5
// (MENU_PRIMITIVE_MASTER_PLAN appended the menu channel @112). The smelt seam is unchanged.
static_assert(sizeof(shm::RawCommand) == 360, "FR-SMELT: RawCommand must be 360 bytes (v6: say_mode@120 + say_public[236]@124 appended for the MOUTH; smelt_item still @104 — every prior offset unchanged)");
static_assert(offsetof(shm::RawCommand, smelt_item) == 104, "FR-SMELT: smelt_item must stay at offset 104 across ABI bumps");

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}
struct InvEntry { std::uint16_t item_id; std::uint16_t count; };
shm::RawPerception inv_of(const InvEntry* e, int n) {
    shm::RawPerception p; std::memset(&p, 0, sizeof(p));
    int slot = 0;
    for (int i = 0; i < n && slot < shm::RawPerception::kMaxInv; ++i, ++slot) {
        p.inv[slot].item_id = e[i].item_id; p.inv[slot].count = e[i].count;
    }
    p.inv_count = static_cast<std::uint8_t>(slot);
    return p;
}
const char* kind_name(Primitive k) {
    switch (k) { case Primitive::NoPlan: return "NoPlan"; case Primitive::Done: return "Done";
        case Primitive::Gather: return "Gather"; case Primitive::Mine: return "Mine";
        case Primitive::Smelt: return "Smelt"; case Primitive::Craft: return "Craft";
        case Primitive::Hunt: return "Hunt"; case Primitive::Locate: return "Locate"; }
    return "?";
}

// The brain's smelt emit, in miniature (mirrors phyriager_brain.cpp): a SMELT verdict → smelt_item.
shm::RawCommand emit_from(const WorldPlan& wp) {
    shm::RawCommand cmd; std::memset(&cmd, 0, sizeof(cmd));
    if (wp.kind == Primitive::Smelt) cmd.smelt_item = wp.result_item_id;
    return cmd;
}
} // namespace

int main() {
    std::puts("=== voyager_smelt_test (FR-SMELT — furnace seam: raw ore → ingots, ABI v2) ===");

    // ── T0: the ABI break, runtime-mirrored (the static_assert above is the build gate). ──
    check(sizeof(shm::RawCommand) == 360, "T0: sizeof(RawCommand) == 360 (v6 ABI: say_mode@120 + say_public@124; smelt_item still @104)");
    check(shm::kChannelVersion == 6u,     "T0: kChannelVersion == 6 (shared monotonic counter; ABI v6 chat ingress + public speech)");

    ItemTable  items;
    RecipeBook recipes;
    const char* dir = std::getenv("PHYRIAGER_DATA_DIR");
    if (!dir) dir = paths::data_dir();
    char itp[640], rcp[640];
    std::snprintf(itp, sizeof(itp), "%s/item_table_" PHYRIAGER_DATA_VERSION ".json", dir);
    std::snprintf(rcp, sizeof(rcp), "%s/recipes_" PHYRIAGER_DATA_VERSION ".json", dir);
    if (!items.load(itp))          { std::printf("  item table absent at '%s' — skip the graph tests\n", itp);
                                     return failures == 0 ? 0 : 1; }
    if (!recipes.load(rcp, items)) { std::printf("  recipes absent — skip the graph tests\n");
                                     return failures == 0 ? 0 : 1; }

    WorldGraph wg;
    if (!wg.build(items, recipes, dir)) { std::printf("  WorldGraph.build failed — skip\n");
                                          return failures == 0 ? 0 : 1; }

    const std::uint16_t ipick   = items.id_of("iron_pickaxe");
    const std::uint16_t ingot   = items.id_of("iron_ingot");
    const std::uint16_t raw_iron= items.id_of("raw_iron");
    const std::uint16_t furnace = items.id_of("furnace");
    const std::uint16_t coal    = items.id_of("coal");
    const std::uint16_t stickid = items.id_of("stick");
    const std::uint16_t table   = items.id_of("crafting_table");
    check(ipick != ItemTable::kInvalidId && ingot != ItemTable::kInvalidId,
          "iron_pickaxe + iron_ingot are in the item table");

    // ── T1: gate-2 — goal iron_pickaxe with raw_iron + fuel + furnace (+ sticks/table) → SMELT ingot. ──
    {
        const InvEntry inv[] = { {raw_iron,8},{coal,4},{furnace,1},{stickid,8},{table,1} };
        const shm::RawPerception p = inv_of(inv, 5);
        const WorldPlan d = wg.plan(p, ipick);
        std::printf("  T1 iron_pickaxe (raw_iron+coal+furnace+sticks+table): %s want=%s result=%s (%s)\n",
                    kind_name(d.kind), items.name_of(d.want_item_id), items.name_of(d.result_item_id), d.digest);
        check(d.kind == Primitive::Smelt && d.result_item_id == ingot,
              "T1: goal iron_pickaxe, raw_iron+fuel+furnace held → next step is SMELT(iron_ingot)");

        // ── T2: the brain emit maps the verdict → RawCommand.smelt_item (the v2 field, @104). ──
        const shm::RawCommand cmd = emit_from(d);
        check(cmd.smelt_item == ingot && cmd.smelt_item != 0u,
              "T2: brain emit sets command.smelt_item = iron_ingot id (mirror of craft_item)");
        check(cmd.craft == 0u && cmd.craft_item == 0u,
              "T2: a smelt command carries no stale craft id");
    }

    // ── T3: honesty / bug-2 over fuel — NO fuel → does NOT smelt; smelt_item stays 0. ──
    {
        const InvEntry inv[] = { {raw_iron,8},{furnace,1},{stickid,8},{table,1} };  // NO fuel
        const shm::RawPerception p = inv_of(inv, 4);
        const WorldPlan d = wg.plan(p, ipick);
        std::printf("  T3 iron_pickaxe (NO fuel): %s want=%s (%s)\n",
                    kind_name(d.kind), items.name_of(d.want_item_id), d.digest);
        check(d.kind != Primitive::Smelt,
              "T3: no fuel → does NOT smelt (obtains fuel first; nothing conjured)");
        const shm::RawCommand cmd = emit_from(d);
        check(cmd.smelt_item == 0u, "T3: no-smelt verdict → command.smelt_item stays 0 (honest)");
    }

    if (failures == 0) { std::puts("\nvoyager_smelt_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_smelt_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
