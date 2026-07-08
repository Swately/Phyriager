// apps/voyager_agent/src/tools/voyager_tool_fns.hpp
// Internal declarations of all voyager DispatchFn implementations.
//
// Consumed only by ToolCatalog.cpp to obtain function pointers for registration.
// All functions are defined in their own src/tools/*.cpp translation units.
// Signature matches phyriad::catalog::DispatchFn exactly:
//   bool fn(void* ctx, const char* args_json, char* out, size_t out_cap) noexcept
// ctx is cast to MockWorld* (mock mode) or DataTap* (bridge mode) inside each fn.
#pragma once

#include <cstddef>

namespace phyriad::voyager::tools {

// ── Action tools (GAME_ACTION) ────────────────────────────────────────────────
bool tool_place_block     (void*, const char*, char*, std::size_t) noexcept;
bool tool_break_block     (void*, const char*, char*, std::size_t) noexcept;
bool tool_move_to         (void*, const char*, char*, std::size_t) noexcept;
bool tool_look_at         (void*, const char*, char*, std::size_t) noexcept;
bool tool_attack_entity   (void*, const char*, char*, std::size_t) noexcept;
bool tool_craft_item      (void*, const char*, char*, std::size_t) noexcept;
bool tool_send_chat       (void*, const char*, char*, std::size_t) noexcept;
bool tool_sleep_in_bed    (void*, const char*, char*, std::size_t) noexcept;

// ── Perception tools (GAME_PERCEPTION) ────────────────────────────────────────
bool tool_query_inventory      (void*, const char*, char*, std::size_t) noexcept;
bool tool_query_position       (void*, const char*, char*, std::size_t) noexcept;
bool tool_query_nearby_blocks  (void*, const char*, char*, std::size_t) noexcept;
bool tool_query_nearby_entities(void*, const char*, char*, std::size_t) noexcept;
bool tool_query_health         (void*, const char*, char*, std::size_t) noexcept;
bool tool_query_biome          (void*, const char*, char*, std::size_t) noexcept;

// ── Mission tools (META) ──────────────────────────────────────────────────────
bool tool_start_mission    (void*, const char*, char*, std::size_t) noexcept;
bool tool_complete_mission (void*, const char*, char*, std::size_t) noexcept;
bool tool_checkpoint_skill (void*, const char*, char*, std::size_t) noexcept;

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
