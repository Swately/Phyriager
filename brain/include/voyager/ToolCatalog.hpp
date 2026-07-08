// apps/voyager_agent/include/voyager/ToolCatalog.hpp
// register_voyager_tools() — entry point that wires all ~17 voyager game tools
// into a ToolRegistry under the C++-first / captureless dispatch model (B').
//
// Call once at agent init with a ToolRegistry instance and the ctx pointer for
// the active backend (MockWorld* in test mode, DataTap* in bridge mode).  All
// tools are registered as phyriad::catalog::DispatchFn — no heap, no captures,
// no Python in the dispatch path (dogma 1 + dogma 9).
#pragma once

#include <phyriad/catalog/ToolRegistry.hpp>

namespace phyriad::voyager {

// Register all voyager game tools into `reg`. `world_ctx` is passed verbatim
// as the `ctx` argument to every DispatchFn at dispatch time. In mock mode it
// is a MockWorld*; in bridge mode a DataTap* — the tool implementations cast
// it to whichever is appropriate for the compilation unit they live in.
//
// Cold path only — must be called before any dispatch_by_name.
// Thread-safety: same as ToolRegistry::register_tool (not concurrent).
void register_voyager_tools(catalog::ToolRegistry& reg, void* world_ctx) noexcept;

// Register ONLY the 8 GAME_ACTION tools (place_block, break_block, move_to, look_at,
// attack_entity, craft_item, send_chat, sleep_in_bed) — not the perception/meta tools.
// Used in perception-first bridge mode (VOYAGER_AGENT_DESIGN §8): perception is given
// to the agent inline (PlayerState + inventory_summary in the prompt), so the LLM's
// tools are pure actuation — every tool_call translates to a GameAction via the seam,
// instead of the agent looping on query tools that have no data in bridge mode.
void register_voyager_action_tools(catalog::ToolRegistry& reg, void* world_ctx) noexcept;

} // namespace phyriad::voyager

// Made with my soul - Swately <3
