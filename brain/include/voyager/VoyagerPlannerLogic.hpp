// apps/voyager_agent/include/voyager/VoyagerPlannerLogic.hpp
// VoyagerPlannerLogic — S3: Voyager agent tick loop (§5, VOYAGER_AGENT_DESIGN.md).
//
// Implements the §5 planning cycle:
//   1. DataTap::read_player_state() + drain_chat + assemble_inventory/entities.
//   2. If Idle and state advanced → compose system+game-state+tools prompt.
//   3. Ollama qwen3:14b async (HG#F4 non-blocking pattern from master_holon).
//   4. Parse tool_calls → ToolRegistry::dispatch_by_name → GameAction via DataTap.
//   5. Milestone → Category<SkillFact>::put (P4 deferred; stub note in .cpp).
//
// Replicates phyriad::master::OllamaClient as VoyagerOllamaClient inside
// apps/voyager_agent/ — NO master_holon_lib link.  All large buffers (messages,
// tools JSON, response) are TU-static in VoyagerPlannerLogic.cpp; this header
// declares only the tiny per-instance state.
//
// S1 dependency: <voyager/DataTap.hpp>, <voyager/pods/GameStatePods.hpp>,
//   <voyager/pods/ActionPods.hpp> — included by path below; will compile once
//   S1 lands.  Supervisor (Opus) reconciles on integration.
// S2 dependency: <voyager/ToolCatalog.hpp> — register_voyager_tools(DataTap*).

#pragma once

// ── S1 headers (present when S1 arc lands) ────────────────────────────────────
#include <voyager/FrameHiTap.hpp>         // FR-PHYRIAGER-6: hi-res INSPECT tap
#include <voyager/DataTap.hpp>            // DataTap seam interface (perception in / action out)
#include <voyager/MockWorld.hpp>          // MockWorld backend (mock-mode tool ctx)
#include <voyager/MockDataTap.hpp>        // make_mock_datatap(MockWorld&) — mock perception backend
#include <voyager/pods/GameStatePods.hpp> // PlayerState / InventoryChunk / EntityChunk
#include <voyager/pods/ActionPods.hpp>    // GameAction / SkillFact

// ── S2 header ─────────────────────────────────────────────────────────────────
#include <voyager/ToolCatalog.hpp>        // register_voyager_tools(reg, void* ctx)

// ── Pillar headers (shipped) ──────────────────────────────────────────────────
#include <phyriad/catalog/Catalog.hpp>
#include <phyriad/architecture/TypeList.hpp>

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace phyriad::voyager {

namespace pa = phyriad::architecture;

class EventLog;   // P4 (ADVANCEMENT_GRAPH S5): the telemetry sink for the "llm" round-trip record.
class Lessons;    // P7 (ADVANCEMENT_GRAPH S8): the context-keyed lessons store (digest injection).

// ── VoyagerChatResult ─────────────────────────────────────────────────────────
// Mirrors master::ChatResultCode; no dep on master_holon_lib.
enum class VoyagerChatResult : uint8_t {
    Ok             = 0,
    HttpError      = 1,   // non-200 from Ollama
    NetworkError   = 2,   // connection refused / DNS / WinHTTP failure
    TimeoutError   = 3,   // exceeded timeout_s
    ParseError     = 4,   // response JSON malformed
    BufferTooSmall = 5,   // out_response truncated
    NotImplemented = 6,   // POSIX stub
};

// ── VoyagerOllamaClient ───────────────────────────────────────────────────────
// Replicates phyriad::master::OllamaClient (HG#F4 async pattern) for the
// voyager_agent without linking master_holon_lib.  Heavy state (worker thread,
// WakeEvent, request/response buffers ≈ 110 KB BSS) is TU-static in
// VoyagerPlannerLogic.cpp; this struct holds only endpoint + timeout (264 B).
struct VoyagerOllamaClient {
    static constexpr const char* kDefaultEndpoint      = "http://localhost:11434/api/chat";
    static constexpr uint32_t    kDefaultTimeoutSeconds = 300u;

    enum class AsyncState : uint32_t {
        Idle       = 0,
        InProgress = 1,
        Complete   = 2,
        Aborted    = 3,
    };

    void set_endpoint(const char* url) noexcept;
    void set_timeout_s(uint32_t secs) noexcept { timeout_s_ = secs; }

    // Async lifecycle — same contract as master::OllamaClient HG#F4:
    //   start_chat_async → poll is_chat_ready each tick →
    //   fetch_chat_result once ready → repeat or abort.
    [[nodiscard]] bool        start_chat_async(const char* model,
                                                const char* messages_json,
                                                const char* tools_json) noexcept;
    [[nodiscard]] bool        is_chat_ready()  const noexcept;
    [[nodiscard]] AsyncState  async_state()    const noexcept;
    VoyagerChatResult         fetch_chat_result(char* out_response,
                                                 std::size_t out_cap) noexcept;
    bool abort_chat() noexcept;

    VoyagerOllamaClient() noexcept = default;
    VoyagerOllamaClient(const VoyagerOllamaClient&)            = delete;
    VoyagerOllamaClient& operator=(const VoyagerOllamaClient&) = delete;
    VoyagerOllamaClient(VoyagerOllamaClient&&) noexcept            = default;
    VoyagerOllamaClient& operator=(VoyagerOllamaClient&&) noexcept = default;

    // Only members: endpoint string + timeout.  Worker thread lives TU-static.
    char     endpoint_[256] = "http://localhost:11434/api/chat";
    uint32_t timeout_s_     = kDefaultTimeoutSeconds;
    uint32_t _pad_          = 0u;
};
static_assert(sizeof(VoyagerOllamaClient) == 264u,
              "VoyagerOllamaClient layout drift — update TU-static worker sync if changed");

// Join the async worker on substrate teardown.  Call from the same exit hook
// used for OllamaLauncher::shutdown so the worker thread does not outlive main().
namespace VoyagerOllamaClientShutdown {
    void shutdown_async_worker() noexcept;
}

// ── VoyagerPlannerLogic ───────────────────────────────────────────────────────
// The Voyager agent's planning Logic.  Satisfies the HolonLogic concept (type
// lists present; sizeof ≤ 4 KiB) so S4 can wrap it in a Holarchy if desired.
// In the standalone runner, S4's main.cpp calls tick_standalone() directly.
//
// State budget (per-instance only; TU-static large buffers not counted):
//   tick_counter + last_player_tick + plan_request_id (3 × uint64_t)  24 B
//   agent_iter (uint32_t)                                               4 B
//   tools_registered_ + dispatch_state_ + _pad[2] (4 × uint8_t)       4 B
//   world_ pointer (tool-execution ctx)                                 8 B
//   tap_ DataTap (5 fn pointers + ctx = 6 × 8)                         48 B
//   VoyagerOllamaClient (264 B)                                       264 B
//   model_[64]                                                         64 B
//   event_log_ + llm_start_ms_ + llm_start_tick_ (P4)                  24 B
//   lessons_ pointer (P7)                                               8 B
//   Total                                                             448 B ✓ (≤ 4 KiB)
struct VoyagerPlannerLogic {
    // HolonLogic concept members.  Empty type lists since the DataTap abstraction
    // is the perception layer; no direct Blackboard/ring wiring in v0.
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<>;
    using PheromoneTypes  = pa::TypeList<>;

    // ── Boot ─────────────────────────────────────────────────────────────────
    // Construct with a MockWorld& (S4's `planner{world}`), or default-construct +
    // set_world(); then init() once before the first tick(). Perception flows
    // through the DataTap seam (set by set_world → make_mock_datatap, or by
    // set_datatap for bridge mode, §8) — the agent no longer reads MockWorld fields
    // directly. The tool-execution ctx is still the MockWorld* in mock mode
    // (unifying tool execution through DataTap::emit_action is Phase 1c).
    VoyagerPlannerLogic() noexcept = default;
    explicit VoyagerPlannerLogic(MockWorld& w) noexcept
        : world_(&w), tap_(make_mock_datatap(w)) {}
    void set_world(MockWorld* w) noexcept {
        world_ = w;
        if (w) tap_ = make_mock_datatap(*w);
    }
    // Bridge mode (§8): wire perception to an arbitrary DataTap backend (e.g.
    // make_bridge_datatap). The agent code is unchanged — only the backend swaps.
    void set_datatap(const DataTap& t) noexcept { tap_ = t; }
    void set_model(const char* model_tag) noexcept;   // default: kDefaultModel
    void init() noexcept;                              // start worker, register tools

    // ── Perception (through the seam — backend-swappable) ─────────────────────
    // Fills *out with the latest PlayerState via the wired DataTap. Returns false
    // if no DataTap is wired or no snapshot is available yet.
    [[nodiscard]] bool read_player(PlayerState* out) noexcept {
        return tap_.read_player_state ? tap_.read_player_state(tap_.ctx, out) : false;
    }

    // ── Primary entry point (standalone runner) ───────────────────────────────
    void tick() noexcept;

    // ── FR-PHYRIAGER-6 INSPECT interface ─────────────────────────────────────
    // inspect_active(): true while the VLM worker is performing an INSPECT cycle.
    // The brain loop should write command.inspect=1 and stop movement while true.
    [[nodiscard]] bool inspect_active() const noexcept;

    // ── FR-PHYRIAGER-7 OBSERVE→DECIDE→COMMIT — externally-driven planning ─────
    // By default (external_plan_control_ == 0) the planner auto-re-plans every
    // kPlanIntervalTicks (the standalone runner / tests rely on this). When the brain's
    // OBSERVE→DECIDE→COMMIT FSM wants to gate planning to "one plan per deliberate cycle"
    // it calls set_external_plan_control(true): tick() then NEVER auto-re-plans; it plans
    // exactly once per request_plan() (fired in DECIDE on a FRESH INSPECT digest) and
    // otherwise only processes the in-flight async. This is what stops the agent from
    // re-planning (and wandering) every second while the slow visual analysis is still
    // catching up to its position.
    void set_external_plan_control(bool on) noexcept {
        external_plan_control_ = on ? 1u : 0u;
    }
    // Request exactly ONE plan on the next tick (Idle), regardless of the interval.
    void request_plan() noexcept { plan_requested_ = 1u; }

    // ── P4 (ADVANCEMENT_GRAPH S5): telemetry hookup ───────────────────────────
    // Wire the brain's EventLog so each Ollama round-trip emits an "llm" record (tier, input
    // digest, decision, real latency ms). Not owned; nullptr → no telemetry (tests/standalone).
    void set_event_log(EventLog* el) noexcept { event_log_ = el; }
    // True while a plan is in flight (an async LLM call has been started, not yet processed).
    [[nodiscard]] bool is_planning() const noexcept { return dispatch_state_ == 1u; }

    // ── P7 (ADVANCEMENT_GRAPH S8): lessons digest injection ───────────────────
    // Wire the context-keyed lessons store; compose_prompt_and_start_async_() then appends a
    // bounded "lessons: ..." block (compose_lessons_block(), Lessons.hpp) to the prompt digest
    // for the current context (routine="planner" + the perceived biome — see the .cpp for why:
    // this tick loop does not yet track a WorldGraph goal/primitive, so biome is the only stable
    // context signal available at the injection point today). Not owned; nullptr = no lessons
    // block (tests/standalone, matching the event_log_ nullptr convention above).
    void set_lessons(const Lessons* lessons) noexcept { lessons_ = lessons; }

    // ── Constants ─────────────────────────────────────────────────────────────
    // Real model tags confirmed by audit #1 (HOLONIUM_AUDIT_LOG.md):
    //   Planner  → qwen3:14b (4090, §1 Models)
    //   (Specialist → qwen3:1.7b, future S4+ wiring)
    static constexpr const char* kDefaultModel      = "qwen3:14b";
    static constexpr uint32_t    kMaxAgentIter      = 10u;
    // Planning interval: 20 Minecraft ticks ≈ 1 real-world second (20 Hz game loop).
    static constexpr uint64_t    kPlanIntervalTicks = 20u;

    // ── Per-instance state ────────────────────────────────────────────────────
    uint64_t              tick_counter        = 0;
    uint64_t              last_player_tick    = 0;   // Minecraft tick of last plan
    uint64_t              plan_request_id     = 0;   // monotonically increasing
    uint32_t              agent_iter          = 0;   // current agent-loop iteration
    uint8_t               tools_registered_   = 0;
    uint8_t               dispatch_state_     = 0;   // 0=Idle 1=WaitingForResponse
    // FR-PHYRIAGER-7: externally-driven planning (replaces the old _pad[2] — same 2 B).
    uint8_t               external_plan_control_ = 0; // 1 = brain FSM gates planning
    uint8_t               plan_requested_     = 0;     // 1 = plan once on the next Idle tick

    MockWorld*            world_              = nullptr;  // tool-execution ctx (mock mode); not owned
    DataTap               tap_                {};         // perception seam (mock or bridge backend); ctx not owned
    VoyagerOllamaClient   ollama;
    char                  model_[64]          = "qwen3:14b";
    // P4 telemetry: the "llm" round-trip record (adds 24 B → still ≪ 4 KiB, still trivially movable).
    EventLog*             event_log_          = nullptr;  // telemetry sink (not owned; nullptr = off)
    uint64_t              llm_start_ms_       = 0;        // wall epoch ms when the in-flight call started
    uint64_t              llm_start_tick_     = 0;        // game tick the in-flight call was composed at
    // P7 lessons digest injection (+8 B → still ≪ 4 KiB budget; see set_lessons() above).
    const Lessons*         lessons_            = nullptr;  // context-keyed lessons store (not owned; nullptr = off)

private:
    // ── Helpers (implemented in VoyagerPlannerLogic.cpp) ──────────────────────
    void compose_prompt_and_start_async_() noexcept;
    void process_async_response_()         noexcept;
    void dispatch_tool_calls_(const char* resp, std::size_t resp_len) noexcept;
};

static_assert(sizeof(VoyagerPlannerLogic) <= 4096u,
              "VoyagerPlannerLogic exceeds 4 KiB HolonLogic budget");
static_assert(std::is_nothrow_move_constructible_v<VoyagerPlannerLogic>,
              "VoyagerPlannerLogic must be nothrow-move-constructible");

// ── FR-PHYRIAGER-6: INSPECT trigger (called by phyriager_brain.cpp stuck arbiter) ─
// trigger_inspect(panorama=false) → SINGLE INSPECT (one yaw, richer VLM prompt).
// trigger_inspect(panorama=true)  → PANORAMA INSPECT (richer multi-direction prompt).
// Idempotent: calling while already inspecting is a no-op.
// Implemented in VoyagerPlannerLogic.cpp (same TU as the VLM worker that reads it).
void trigger_inspect(bool panorama) noexcept;

// compute_frame_luma: mean luma (0.299R+0.587G+0.114B) over npix RGB pixels.
// Exposed for unit tests of the honesty brightness gate.
float compute_frame_luma(const uint8_t* rgb, std::size_t npix) noexcept;

// ── FR-PHYRIAGER-6: INSPECT honesty surface (exposed for unit tests) ──────────

// inspect_view_prompt(): the SINGLE per-capture VLM prompt. HONEST — it asks the VLM
// ONLY about what is in the current frame's forward view (terrain/resources/mobs/
// obstacles ahead), never about directions not captured in that frame. The panorama
// composes 4 of these single-view captures (one per real yaw); it never asks one frame
// "what is behind / to the sides" (that would invite hallucination).
[[nodiscard]] const char* inspect_view_prompt() noexcept;

// inspect_compose_panorama(): build the honest surroundings digest from 4 single-view
// descriptions, each captured at a distinct REAL yaw (base, +90, +180, +270):
//   "ahead: <a>; right: <r>; behind: <b>; left: <l>"
// Each segment is what the VLM actually saw at that heading — no conjuring.
void inspect_compose_panorama(const char* ahead, const char* right,
                              const char* behind, const char* left,
                              char* out, std::size_t out_cap) noexcept;

// inspect_panorama_drive(): called by the brain loop each tick while INSPECT is active.
// The brain loop OWNS ctx.command.yaw; this function implements the worker↔brain-loop
// panorama handshake: it latches the base yaw on the rising edge, reports the camera yaw
// the brain should command this tick (*out_yaw = base + requested_offset), and detects
// gaze-settle (real yaw reached the requested heading) to advance the handshake so the
// VLM worker knows it may capture. Returns true while a panorama rotation is in progress
// (the brain should apply *out_yaw); false for SINGLE inspect (brain leaves yaw as-is).
[[nodiscard]] bool inspect_panorama_drive(float real_yaw, float* out_yaw) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
