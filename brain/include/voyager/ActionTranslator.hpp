// apps/voyager_agent/include/voyager/ActionTranslator.hpp
// tool_call → GameAction translation (VOYAGER_AGENT_DESIGN §4/§5, Phase 1c).
//
// The LLM expresses decisions as tool calls (name + JSON args). To ACT through the
// DataTap seam — so the agent works in bridge mode, where there is no MockWorld to
// mutate — the planner translates each ACTION tool call into a GameAction POD and
// emits it via DataTap::emit_action. The Minecraft side (or, in mock mode, the
// MockWorld-backed tools) executes it.
//
// This is the inverse of the arg layout documented on GameAction (ActionPods.hpp):
//   place_block   → kActionPlaceBlock  arg_i=block_type  arg_f={x,y,z}
//   break_block   → kActionBreakBlock                    arg_f={x,y,z}
//   move_to       → kActionMoveTo                        arg_f={x,y,z}
//   look_at       → kActionLookAt                        arg_f={pitch,yaw,0}
//   attack_entity → kActionAttack      arg_i=entity_id
//   craft_item    → kActionCraft       arg_i=recipe_id   arg_f[0]=count
//   send_chat     → kActionChat        (message carried out-of-band)
//   sleep_in_bed  → kActionSleep
//
// Perception tools (query_*) and META tools (start_mission / complete_mission /
// checkpoint_skill) are NOT game actions: perception is already tapped, and mission
// /skill state is agent-internal (in-proc Category), so they return false here.
#pragma once
#include "voyager/pods/ActionPods.hpp"

#include <cstdint>

namespace phyriad::voyager {

// Translate a tool call (name + JSON args) into a GameAction.
// Returns true and fills *out for the 8 ACTION tools; returns false for perception
// /META/unknown tools (nothing to inject). request_id links the action to the LLM
// turn that produced it. noexcept, no allocation.
[[nodiscard]] bool action_from_tool_call(const char*    tool_name,
                                         const char*    args_json,
                                         GameAction*    out,
                                         std::uint64_t  request_id) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
