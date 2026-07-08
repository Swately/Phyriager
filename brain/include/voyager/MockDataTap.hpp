// apps/voyager_agent/include/voyager/MockDataTap.hpp
// Mock-mode backend for the DataTap seam (VOYAGER_AGENT_DESIGN §3/§6).
//
// Symmetric counterpart to BridgeDataTap.hpp: where the bridge backend reads
// perception from architecture::Publisher rings, this backend synthesises the same
// perception PODs from a deterministic MockWorld. Wiring VoyagerPlannerLogic to a
// DataTap (instead of reading MockWorld fields directly) is what makes the agent's
// perception backend-swappable — the whole point of the seam (dogma 11).
//
// Mapping notes (MockWorld → PODs):
//   - PlayerState.hunger   ← MockWorld.player_food (uint8 → float)
//   - PlayerState.biome_id ← numeric id mapped from MockWorld.biome string
//   - PlayerState.inventory_summary ← compact "id:count" excerpt of the inventory
//   - InventoryChunk[3]    ← MockWorld.inventory[0..35] (12 slots per chunk)
//   - EntityChunk[*]       ← MockWorld.entities[0..entity_count)
//   - drain_chat           → 0 (MockWorld has no inbound chat queue; last_chat is
//                            outbound only). The bridge ring carries inbound chat.
//   - emit_action          → no-op true. In mock mode the tools mutate MockWorld
//                            directly (the tool-execution path); unifying execution
//                            through emit_action is Phase 1c. Documented, not silent.
#pragma once
#include "voyager/DataTap.hpp"
#include "voyager/MockWorld.hpp"

namespace phyriad::voyager {

// Builds a DataTap whose 5 function pointers read/write the given MockWorld.
// w must outlive the returned DataTap (ctx lifetime is the owner's, dogma 9).
[[nodiscard]] DataTap make_mock_datatap(MockWorld& w) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
