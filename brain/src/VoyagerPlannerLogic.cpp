// apps/voyager_agent/src/VoyagerPlannerLogic.cpp
// VoyagerPlannerLogic — tick loop + replicated async Ollama client implementation.
//
// Pattern mirrors apps/master_holon/src/MasterHolon.cpp (HG#F4 async state
// machine, TU-static buffers, WakeEvent worker thread).  No master_holon_lib link.
//
// Build-time dependency note: this TU includes S1 headers (DataTap + game PODs)
// and S2 (ToolCatalog).  It will compile once those arcs land; supervisor (Opus)
// does the integration build.  All logic is correct-by-design against the §3
// frozen layouts in VOYAGER_AGENT_DESIGN.md.
//
// Dogma compliance:
//   1. Zero-alloc — all buffers TU-static or caller-supplied; no heap in tick.
//   8. HAL discipline — atomics via hal::ctrl_store_release / hal::ctrl_load_acquire.
//   9. Captureless — iter_descriptors callback is a plain function pointer lambda.

#include <voyager/VoyagerPlannerLogic.hpp>
#include <voyager/EventLog.hpp>          // P4 (ADVANCEMENT_GRAPH S5): "llm" round-trip telemetry
#include <voyager/Lessons.hpp>           // P7 (ADVANCEMENT_GRAPH S8): bounded lessons digest block
#include <voyager/ActionTranslator.hpp>  // action_from_tool_call (§4/§5, Phase 1c)
#include <voyager/FrameTap.hpp>          // FR-PHYRIAGER-5 5c: non-fatal frame reader (SCOUT)
#include <voyager/FrameHiTap.hpp>        // FR-PHYRIAGER-6: hi-res INSPECT reader
#include <voyager/FrameAnalysis.hpp>     // FR-PHYRIAGER-5 5c: encode_frame_b64_png

// stb_image_write implementation (vendorized; MIT/PD — see third_party/stb_image_write.h).
// Defined here (single TU) — do NOT include with STB_IMAGE_WRITE_IMPLEMENTATION elsewhere.
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb_image_write.h"

#include <phyriad/hal/MemoryOrder.hpp>   // hal::ctrl_store_release / ctrl_load_acquire
#include <phyriad/hal/WakeEvent.hpp>     // hal::WakeEvent (cross-platform)

#include <atomic>
#include <chrono>
#include <cmath>     // std::fabs — panorama gaze-settle angular distance
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <optional>

// Win32 HTTP or POSIX stub
#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <winhttp.h>
// MSVC-only auto-link directive. MinGW/GCC do not understand it (and warn under
// -Wunknown-pragmas); on that toolchain winhttp is linked via CMake instead
// (target_link_libraries(phyriad_voyager_agent_lib ... winhttp)).
#  if defined(_MSC_VER)
#    pragma comment(lib, "winhttp.lib")
#  endif
#endif

namespace phyriad::voyager {

namespace ph = phyriad::hal;

// ── JSON string helpers (cold/warm path — not on inner hot loop) ──────────────

static int str_append(char* buf, int pos, int cap, const char* s) noexcept
{
    while (*s && pos < cap - 1) buf[pos++] = *s++;
    return pos;
}

static int json_esc_append(char* buf, int pos, int cap,
                            const char* src, std::size_t slen) noexcept
{
    for (std::size_t i = 0; i < slen && pos < cap - 2; ++i) {
        const unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') { buf[pos++] = '\\'; buf[pos++] = (char)c; }
        else if (c == '\n') { buf[pos++] = '\\'; buf[pos++] = 'n'; }
        else if (c == '\r') { buf[pos++] = '\\'; buf[pos++] = 'r'; }
        else if (c == '\t') { buf[pos++] = '\\'; buf[pos++] = 't'; }
        else if (c >= 0x20) { buf[pos++] = (char)c; }
    }
    return pos;
}

// Unescape a JSON-encoded string value into dst (NUL-terminated).
static std::size_t json_unescape(const char* src, std::size_t src_len,
                                  char* dst, std::size_t dst_cap) noexcept
{
    std::size_t o = 0;
    for (std::size_t i = 0; i < src_len && o + 1 < dst_cap; ++i) {
        if (src[i] == '\\' && i + 1 < src_len) {
            ++i;
            switch (src[i]) {
                case '"':  dst[o++] = '"';  break;
                case '\\': dst[o++] = '\\'; break;
                case 'n':  dst[o++] = '\n'; break;
                case 'r':  dst[o++] = '\r'; break;
                case 't':  dst[o++] = '\t'; break;
                default:   dst[o++] = src[i]; break;
            }
        } else {
            dst[o++] = src[i];
        }
    }
    if (dst_cap) dst[o] = '\0';
    return o;
}

// ── TU-static async client state ─────────────────────────────────────────────
//
// All these live in BSS — they are not stored in VoyagerPlannerLogic (keeping
// sizeof ≤ 4 KiB).  Design invariant: only one VoyagerPlannerLogic instance
// may be active per process (process-singleton pattern, same as master_holon).

namespace {

// P4 telemetry: wall-clock epoch ms (system_clock) — the "llm" latency clock. Called on the tick
// thread only (compose start + response drain), so no concurrency with the HTTP worker.
[[nodiscard]] uint64_t tel_now_ms() noexcept {
    const auto d = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(d).count());
}

// Async state machine — guarded by hal::ctrl_* wrappers (dogma 8).
static std::atomic<uint32_t> s_async_state{static_cast<uint32_t>(
    VoyagerOllamaClient::AsyncState::Idle)};

// Request buffers (written by tick thread before signalling worker).
static char     s_req_model[64]         = {};
static char     s_req_messages[32768]   = {};
static char     s_req_tools[8192]       = {};
static uint32_t s_req_timeout_s         = VoyagerOllamaClient::kDefaultTimeoutSeconds;
static char     s_req_endpoint[256]     = "http://localhost:11434/api/chat";

// Response buffer (written by worker after HTTP call, read by fetch_chat_result).
static char     s_resp_buf[65536]       = {};
static uint32_t s_resp_len              = 0u;

// Prompt-building scratch buffers (tick-thread only; no concurrent access).
static char     s_messages_json[32768]  = {};
static char     s_tools_json[8192]      = {};
static char     s_tool_result[8192]     = {};

// Worker lifecycle.
static std::optional<ph::WakeEvent> s_wake;
static std::thread                  s_worker_thread;
static bool                         s_worker_stop = false;

// Close-position in s_messages_json so agent iterations can extend the array.
static int s_mj_close_pos = 0;

// ── FR-PHYRIAGER-5 backend B — VLM describe worker + digest injection ─────────
// Live finding (2026-05-31): qwen2.5-vl gives HTTP 400 on any tools field → cannot
// be the planner.  PIVOT: a separate VLM-describe worker posts to the vision model
// WITHOUT tools; the resulting text digest is injected as "vision: ..." into the text
// planner's observation.  The planner (qwen3:8b) remains text-only (no images field).
// D-2 zero-alloc: all buffers TU-static (BSS).  Worker runs in its own thread.

// FrameTap opened in init(); try_latest is called by vlm_worker_main only.
static FrameTap s_frame_tap;

// VLM describe worker — dedicated thread (blocking HTTP ~5-8 s is the throttle).
static std::thread s_vlm_worker_thread;
static bool        s_vlm_worker_stop = false;

// VLM config (env: PHYRIAGER_VLM_MODEL / PHYRIAGER_VLM_ENDPOINT).
static char s_vlm_model[64]     = "qwen2.5vl:3b";            // default VLM tag
static char s_vlm_endpoint[256] = "http://localhost:11435/api/chat"; // default: 1080 Ti

// Digest shared between VLM worker (writer) and tick thread (reader).
// Both sides run at ≤1 Hz; mutex contention is practically zero.
static std::mutex s_vlm_mutex;
static char       s_vlm_digest[512]   = {};    // latest VLM scene description
static bool       s_vlm_has_digest    = false;

// VLM worker private buffers (BSS; only vlm_worker_main touches these).
// FR-PHYRIAGER-6: sized for the 768×432 (16:9) NATIVE hi-res INSPECT frame — the feature's
// whole point. A 768×432 RGB stored-deflate PNG ≈ 996 KB → base64 ≈ 1.33 MB. BSS, not a
// hot-path allocation — D-2 permits arbitrarily large static buffers.
static shm::FramePayload s_vlm_frame_snap;            // ~243 KB SCOUT (384×216) read target
static char              s_vlm_b64[1400000]    = {};  // PNG→base64 scratch (768×432 ≈ 1.33 MB)
static char              s_vlm_body[1500000]   = {};  // VLM POST body (b64 + JSON framing)
static char              s_vlm_raw_resp[8192]  = {};  // VLM HTTP response

// ── FR-PHYRIAGER-6 INSPECT state ─────────────────────────────────────────────
// Honesty brightness gate: mean luma threshold (0–255 range, 40/255 ≈ 0.157 norm).
// Below this the VLM is SKIPPED and a honest "too dark" message is written.
// Applies to BOTH SCOUT and INSPECT captures (night/no-light is un-describable).
static constexpr float kLumaBrightThreshold = 40.0f;

// INSPECT request (set by trigger_inspect(), cleared by vlm_worker after completion).
static std::atomic<bool> s_inspect_requested{false};
static std::atomic<bool> s_inspect_panorama{false};  // true = 4-yaw panorama rotation

// INSPECT digest (written by VLM worker, read by compose_prompt; protected by s_vlm_mutex).
static char s_inspect_digest[512] = {};
static bool s_inspect_has_digest  = false;

// FrameHiTap + hi-res snapshot (INSPECT-only path; BSS).
static FrameHiTap          s_hi_tap;                    // opened on first INSPECT request
static shm::FrameHiPayload s_hi_snap;                   // 512×512×3 ≈ 768 KB BSS (sent NATIVE)

// ── Panorama handshake (worker ↔ brain-loop) ─────────────────────────────────
// The VLM worker SEQUENCES the panorama (it owns the VLM calls); the brain loop OWNS
// ctx.command.yaw (only it has perception → the real gaze yaw). Coordination:
//   • worker sets s_pano_active=true, then for each heading stores s_pano_offset
//     (0/90/180/270 degrees) + bumps s_pano_request_seq.
//   • brain loop (inspect_panorama_drive) latches the base yaw on the rising edge,
//     commands yaw = base + offset, and when the REAL gaze yaw reaches that heading it
//     sets s_pano_settled_seq = s_pano_request_seq (gaze-settle confirmed from honest
//     perception, not assumed).
//   • worker waits settled_seq == its request, then waits for a fresh hi-res capture
//     (seq advance) at the settled heading, describes it, and stores the segment.
// The agent is STATIONARY throughout, so frames are stable once the gaze settles.
static std::atomic<bool>     s_pano_active{false};
static std::atomic<int>      s_pano_offset{0};        // degrees from base (0/90/180/270)
static std::atomic<uint32_t> s_pano_request_seq{0u};  // worker bumps to request a heading
static std::atomic<uint32_t> s_pano_settled_seq{0u};  // brain bumps when gaze reached it
static std::atomic<float>    s_pano_base_yaw{0.0f};    // latched by brain on rising edge
static std::atomic<bool>     s_pano_base_valid{false}; // false until the brain latches base

// Gaze-settle tolerance: the mod turns the head at ~7°/tick, so a 90° turn takes ~13
// ticks; we accept the heading as "reached" within this many degrees of the target.
static constexpr float kPanoYawSettleDeg = 8.0f;

// Note: the stuck-position counter lives in phyriager_brain.cpp (it reads position each
// brain-loop tick). When the counter crosses a threshold it calls trigger_inspect() above.

} // namespace

// ── FR-PHYRIAGER-6: public helpers (declared in VoyagerPlannerLogic.hpp) ─────

// Mean luma over npix RGB pixels: 0.299R + 0.587G + 0.114B (BT.601 coefficients).
// Used by the honesty brightness gate; exposed for unit tests.
float compute_frame_luma(const uint8_t* rgb, std::size_t npix) noexcept
{
    if (!rgb || npix == 0u) return 0.0f;
    float sum = 0.0f;
    for (std::size_t i = 0; i < npix * 3u; i += 3u)
        sum += 0.299f * rgb[i] + 0.587f * rgb[i+1] + 0.114f * rgb[i+2];
    return sum / static_cast<float>(npix);
}

// Trigger an INSPECT cycle (called by the brain loop's stuck arbiter).
// Idempotent: no-op if already inspecting.
void trigger_inspect(bool panorama) noexcept
{
    bool expected = false;
    if (s_inspect_requested.compare_exchange_strong(expected, true)) {
        s_inspect_panorama.store(panorama);
        std::fprintf(stderr, "[INSPECT] triggered (%s)\n",
                     panorama ? "PANORAMA" : "SINGLE");
    }
}

// VoyagerPlannerLogic method — returns true while INSPECT is in progress.
bool VoyagerPlannerLogic::inspect_active() const noexcept
{
    return s_inspect_requested.load();
}

// ── FR-PHYRIAGER-6: honest INSPECT prompt + panorama compositor ──────────────

// The SINGLE per-capture VLM prompt. Asks ONLY about the current frame's forward view —
// never about directions not captured (honesty contract: no conjuring the unseen).
static const char kInspectViewPrompt[] =
    "Describe what you see ahead in this Minecraft screenshot: "
    "terrain, resources, mobs, obstacles. Two sentences.";

const char* inspect_view_prompt() noexcept { return kInspectViewPrompt; }

// Compose the honest surroundings digest from 4 single-view captures (one per real yaw).
void inspect_compose_panorama(const char* ahead, const char* right,
                              const char* behind, const char* left,
                              char* out, std::size_t out_cap) noexcept
{
    if (!out || out_cap == 0u) return;
    std::snprintf(out, out_cap, "ahead: %s; right: %s; behind: %s; left: %s",
                  ahead  ? ahead  : "(unseen)",
                  right  ? right  : "(unseen)",
                  behind ? behind : "(unseen)",
                  left   ? left   : "(unseen)");
}

// Brain-loop side of the panorama handshake (see the atomics block above for the protocol).
bool inspect_panorama_drive(float real_yaw, float* out_yaw) noexcept
{
    if (!s_pano_active.load()) return false;            // SINGLE inspect → brain keeps yaw

    // Latch the base yaw on the rising edge (the worker cleared base_valid when it began).
    if (!s_pano_base_valid.load()) {
        s_pano_base_yaw.store(real_yaw);
        s_pano_base_valid.store(true);
    }
    const float base   = s_pano_base_yaw.load();
    const float target = base + static_cast<float>(s_pano_offset.load());
    if (out_yaw) *out_yaw = target;                     // brain commands this heading

    // Gaze-settle: shortest signed angular distance, wrapped to [-180, 180].
    float d = real_yaw - target;
    while (d >  180.0f) d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    const uint32_t req = s_pano_request_seq.load();
    if (std::fabs(d) < kPanoYawSettleDeg && s_pano_settled_seq.load() < req) {
        s_pano_settled_seq.store(req);                  // confirm gaze reached the heading
    }
    return true;
}

// Forward declaration — vlm_worker_main is defined after encode_frame_b64_png (which it calls).
// encode_frame_b64_png is already declared in FrameAnalysis.hpp (included at top).
static void vlm_worker_main() noexcept;

// ── Win32 WinHTTP blocking POST ───────────────────────────────────────────────

#if defined(_WIN32)

// POST body_bytes to url; write response into resp_buf (resp_cap bytes).
// Returns true on HTTP 200; false on any error (resp_buf may hold partial data).
static bool winhttp_post(const char* url, const char* body,
                          uint32_t timeout_ms,
                          char* resp_buf, uint32_t resp_cap,
                          uint32_t* bytes_written) noexcept
{
    *bytes_written = 0u;

    // Convert URL to wide string.
    wchar_t w_url[512] = {};
    if (!MultiByteToWideChar(CP_UTF8, 0, url, -1, w_url, 512)) return false;

    // Parse URL into components.
    URL_COMPONENTS uc = {};
    uc.dwStructSize  = sizeof(uc);
    wchar_t w_host[256] = {}, w_path[512] = {};
    uc.lpszHostName     = w_host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath      = w_path;
    uc.dwUrlPathLength  = 512;
    if (!WinHttpCrackUrl(w_url, 0, 0, &uc)) return false;

    HINTERNET hsess = WinHttpOpen(L"VoyagerAgent/1.0",
                                   WINHTTP_ACCESS_TYPE_NO_PROXY,
                                   WINHTTP_NO_PROXY_NAME,
                                   WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hsess) return false;
    WinHttpSetTimeouts(hsess, 5000, 5000, (int)timeout_ms, (int)timeout_ms);

    INTERNET_PORT port = (uc.nPort != 0) ? uc.nPort : 11434;
    HINTERNET hconn = WinHttpConnect(hsess, w_host, port, 0);
    if (!hconn) { WinHttpCloseHandle(hsess); return false; }

    HINTERNET hreq = WinHttpOpenRequest(hconn, L"POST", w_path, nullptr,
                                          WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hreq) { WinHttpCloseHandle(hconn); WinHttpCloseHandle(hsess); return false; }

    WinHttpAddRequestHeaders(hreq,
        L"Content-Type: application/json\r\n",
        (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD);

    const DWORD body_len = static_cast<DWORD>(std::strlen(body));
    if (!WinHttpSendRequest(hreq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                             (LPVOID)body, body_len, body_len, 0) ||
        !WinHttpReceiveResponse(hreq, nullptr)) {
        WinHttpCloseHandle(hreq);
        WinHttpCloseHandle(hconn);
        WinHttpCloseHandle(hsess);
        return false;
    }

    // Check HTTP status.
    DWORD http_status = 0;
    DWORD status_size = sizeof(http_status);
    WinHttpQueryHeaders(hreq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &http_status, &status_size,
                        WINHTTP_NO_HEADER_INDEX);
    if (http_status != 200) {
        WinHttpCloseHandle(hreq);
        WinHttpCloseHandle(hconn);
        WinHttpCloseHandle(hsess);
        return false;
    }

    // Read response.
    uint32_t total = 0u;
    DWORD avail = 0, read = 0;
    while (WinHttpQueryDataAvailable(hreq, &avail) && avail > 0) {
        const DWORD want = (avail < (resp_cap - total - 1)) ? avail
                                                             : (resp_cap - total - 1);
        if (!WinHttpReadData(hreq, resp_buf + total, want, &read)) break;
        total += read;
        if (total + 1u >= resp_cap) break;
    }
    resp_buf[total] = '\0';
    *bytes_written = total;

    WinHttpCloseHandle(hreq);
    WinHttpCloseHandle(hconn);
    WinHttpCloseHandle(hsess);
    return true;
}

#endif  // _WIN32

// ── Ollama response normaliser ────────────────────────────────────────────────
// Ollama /api/chat returns:
//   {"message":{"role":"assistant","content":"...","tool_calls":[
//     {"function":{"name":"...","arguments":{...}}},...]},...}
// Normalise into the master_holon convention for VoyagerPlannerLogic:
//   {"content":"...","tool_calls":[{"name":"...","arguments":"<esc_json_str>"},...]}
// The normalised form is written into resp_buf (resp_cap bytes).
static void normalise_ollama_response(const char* raw, std::size_t raw_len,
                                       char* resp_buf, uint32_t resp_cap) noexcept
{
    if (!raw || raw_len == 0 || !resp_buf || resp_cap == 0) {
        if (resp_buf && resp_cap) resp_buf[0] = '\0';
        return;
    }

    // Very simple extraction: look for "content":" in the raw JSON.
    // Real production code would use a proper parser; this mirrors master_holon v0.
    const char* content_start = std::strstr(raw, "\"content\":\"");
    char content_buf[32768] = {};
    if (content_start) {
        content_start += std::strlen("\"content\":\"");
        const char* p = content_start;
        std::size_t ci = 0;
        while (*p && *p != '"' && ci + 1 < sizeof(content_buf)) {
            if (*p == '\\' && *(p+1)) {
                content_buf[ci++] = *p++;
                content_buf[ci++] = *p++;
            } else {
                content_buf[ci++] = *p++;
            }
        }
        content_buf[ci] = '\0';
    }

    // Look for tool_calls array.
    char tool_calls_buf[4096] = {};
    const char* tc_start = std::strstr(raw, "\"tool_calls\":");
    if (tc_start) {
        // Copy the raw tool_calls value (array) verbatim for now.
        // A full Voyager impl extracts name + arguments; supervisor-phase does
        // exact parse.  For v0 stub the TU-static parse below handles it.
        tc_start += std::strlen("\"tool_calls\":");
        const char* p = tc_start;
        std::size_t depth = 0, tci = 0;
        bool in_str = false;
        while (*p && tci + 1 < sizeof(tool_calls_buf)) {
            tool_calls_buf[tci++] = *p;
            if (*p == '"' && (p == raw || *(p-1) != '\\')) in_str = !in_str;
            if (!in_str) {
                if (*p == '[') ++depth;
                else if (*p == ']') { if (depth-- == 1) { break; } }
            }
            ++p;
        }
        tool_calls_buf[tci] = '\0';
    }

    // Write normalised form.
    std::snprintf(resp_buf, resp_cap,
        "{\"content\":\"%s\",\"tool_calls\":%s}",
        content_buf,
        tool_calls_buf[0] ? tool_calls_buf : "[]");
}

// ── Worker thread function ────────────────────────────────────────────────────
static void worker_main() noexcept
{
    while (true) {
        // Block until signalled or stop. wait(~0u) is INFINITE: it returns only on
        // signal() (or a rare OS-handle failure → false). The bool carries no
        // decision here — on every wake the worker re-checks s_worker_stop and the
        // atomic state below regardless — so the nodiscard result is intentionally
        // discarded.
        if (s_wake.has_value()) (void)s_wake->wait(~0u);
        if (s_worker_stop) return;

        // Check state is InProgress.
        const uint32_t expected = static_cast<uint32_t>(VoyagerOllamaClient::AsyncState::InProgress);
        if (ph::ctrl_load_acquire(s_async_state) != expected) continue;

        // Read request from TU-static buffers.
        char local_model[64], local_endpoint[256];
        std::memcpy(local_model,    s_req_model,    sizeof(local_model));
        std::memcpy(local_endpoint, s_req_endpoint, sizeof(local_endpoint));

        // Build JSON body for /api/chat.
        // Body may include a base64-encoded frame (~270 KB) so the buffer is large.
        // TU-static (BSS) — no per-request heap allocation (dogma D-2).
        static char body_buf[400000];
        int blen = 0;
        blen = str_append(body_buf, blen, (int)sizeof(body_buf), "{\"model\":\"");
        blen = json_esc_append(body_buf, blen, (int)sizeof(body_buf),
                                local_model, std::strlen(local_model));
        blen = str_append(body_buf, blen, (int)sizeof(body_buf), "\",\"messages\":");

        // Backend B: planner request is text-only — no images[] field.
        // The VLM describe digest is already injected into s_req_messages as
        // "vision: ..." by compose_prompt_and_start_async_(); the worker copies verbatim.
        blen = str_append(body_buf, blen, (int)sizeof(body_buf), s_req_messages);

        if (s_req_tools[0] != '\0') {
            blen = str_append(body_buf, blen, (int)sizeof(body_buf), ",\"tools\":");
            blen = str_append(body_buf, blen, (int)sizeof(body_buf), s_req_tools);
        }
        // stream:false → one JSON response (not NDJSON). think:false → disable the
        // qwen3 reasoning trace: an agent loop cannot wait minutes for a thinking dump;
        // tool selection does not need it. Ollama ignores "think" for non-thinking models.
        blen = str_append(body_buf, blen, (int)sizeof(body_buf), ",\"stream\":false,\"think\":false}");
        if (blen < (int)sizeof(body_buf)) body_buf[blen] = '\0';

        // Perform the blocking HTTP call.
        bool http_ok = false;
        uint32_t written = 0u;
        static char raw_resp[65536];
        raw_resp[0] = '\0';

#if defined(_WIN32)
        http_ok = winhttp_post(local_endpoint, body_buf,
                                s_req_timeout_s * 1000u,
                                raw_resp, sizeof(raw_resp), &written);
#else
        // POSIX stub — supervisor wires real HTTP backend if needed.
        (void)s_req_timeout_s;
        std::snprintf(raw_resp, sizeof(raw_resp),
                      "{\"message\":{\"role\":\"assistant\","
                      "\"content\":\"[VoyagerOllamaClient: POSIX not implemented]\","
                      "\"tool_calls\":[]}}");
        written = (uint32_t)std::strlen(raw_resp);
        http_ok = true;
#endif

        // Normalise and store in TU-static response buffer.
        if (http_ok && written > 0) {
            normalise_ollama_response(raw_resp, (std::size_t)written,
                                       s_resp_buf, (uint32_t)sizeof(s_resp_buf));
            s_resp_len = (uint32_t)std::strlen(s_resp_buf);
        } else {
            std::snprintf(s_resp_buf, sizeof(s_resp_buf),
                "{\"content\":\"[VoyagerOllamaClient: HTTP call failed]\","
                "\"tool_calls\":[]}");
            s_resp_len = (uint32_t)std::strlen(s_resp_buf);
        }

        // Publish: release-store transitions InProgress → Complete.
        ph::ctrl_store_release(s_async_state,
            static_cast<uint32_t>(VoyagerOllamaClient::AsyncState::Complete));
    }
}

// ── VoyagerOllamaClient methods ───────────────────────────────────────────────

void VoyagerOllamaClient::set_endpoint(const char* url) noexcept
{
    if (!url) return;
    std::strncpy(endpoint_, url, sizeof(endpoint_) - 1u);
    endpoint_[sizeof(endpoint_) - 1u] = '\0';
}

bool VoyagerOllamaClient::start_chat_async(const char* model,
                                             const char* messages_json,
                                             const char* tools_json) noexcept
{
    const uint32_t cur = ph::ctrl_load_acquire(s_async_state);
    if (cur != static_cast<uint32_t>(AsyncState::Idle)) return false;

    // Copy request into TU-static buffers before signalling the worker.
    if (model)         std::strncpy(s_req_model, model, sizeof(s_req_model) - 1u);
    if (messages_json) std::strncpy(s_req_messages, messages_json, sizeof(s_req_messages) - 1u);
    if (tools_json)    std::strncpy(s_req_tools, tools_json, sizeof(s_req_tools) - 1u);
    std::strncpy(s_req_endpoint, endpoint_, sizeof(s_req_endpoint) - 1u);
    s_req_timeout_s = timeout_s_;
    // Backend B: no image buffer to snapshot — planner is text-only.
    // Transition to InProgress then wake worker.
    ph::ctrl_store_release(s_async_state,
        static_cast<uint32_t>(AsyncState::InProgress));
    if (s_wake.has_value()) s_wake->signal();
    return true;
}

bool VoyagerOllamaClient::is_chat_ready() const noexcept
{
    const uint32_t st = ph::ctrl_load_acquire(s_async_state);
    return st == static_cast<uint32_t>(AsyncState::Complete) ||
           st == static_cast<uint32_t>(AsyncState::Aborted);
}

VoyagerOllamaClient::AsyncState VoyagerOllamaClient::async_state() const noexcept
{
    return static_cast<AsyncState>(ph::ctrl_load_acquire(s_async_state));
}

VoyagerChatResult VoyagerOllamaClient::fetch_chat_result(char* out_response,
                                                           std::size_t out_cap) noexcept
{
    const uint32_t st = ph::ctrl_load_acquire(s_async_state);
    if (st == static_cast<uint32_t>(AsyncState::Idle)) {
        if (out_response && out_cap) out_response[0] = '\0';
        return VoyagerChatResult::Ok;  // nothing was in flight
    }

    // Copy response and reset state to Idle.
    if (out_response && out_cap > 0) {
        const std::size_t copy = (s_resp_len < out_cap - 1u) ? s_resp_len : out_cap - 1u;
        std::memcpy(out_response, s_resp_buf, copy);
        out_response[copy] = '\0';
    }

    ph::ctrl_store_release(s_async_state,
        static_cast<uint32_t>(AsyncState::Idle));

    if (st == static_cast<uint32_t>(AsyncState::Aborted))
        return VoyagerChatResult::NetworkError;
    return VoyagerChatResult::Ok;
}

bool VoyagerOllamaClient::abort_chat() noexcept
{
    const uint32_t cur = ph::ctrl_load_acquire(s_async_state);
    if (cur != static_cast<uint32_t>(AsyncState::InProgress)) return false;
    ph::ctrl_store_release(s_async_state,
        static_cast<uint32_t>(AsyncState::Aborted));
    return true;
}

namespace VoyagerOllamaClientShutdown {
void shutdown_async_worker() noexcept
{
    // Shut down the planner's async Ollama worker.
    s_worker_stop = true;
    if (s_wake.has_value()) s_wake->signal();
    if (s_worker_thread.joinable()) s_worker_thread.join();
    // Shut down the VLM describe worker (backend B).
    s_vlm_worker_stop = true;
    if (s_vlm_worker_thread.joinable()) s_vlm_worker_thread.join();
}
} // namespace VoyagerOllamaClientShutdown

// ── Tool call parsing ─────────────────────────────────────────────────────────
// Parses the normalised {"content":"...","tool_calls":[{"name":"...","arguments":"..."},...]}
// format produced by normalise_ollama_response.  Mirrors master_holon's parse_chat_result.

struct VoyagerToolCall {
    char        name[64];
    char        args_unescaped[2048];
    std::size_t args_len;
};

static const char* find_json_key(const char* s, const char* e,
                                  const char* key) noexcept
{
    const std::size_t klen = std::strlen(key);
    while (s < e) {
        while (s < e && *s != '"') ++s;
        if (s >= e) break;
        if ((std::size_t)(e - s) >= klen + 2 &&
            s[klen + 1] == '"' &&
            std::memcmp(s + 1, key, klen) == 0) {
            const char* p = s + klen + 2;
            while (p < e && (*p == ' ' || *p == '\t')) ++p;
            if (p < e && *p == ':') {
                ++p;
                while (p < e && (*p == ' ' || *p == '\t')) ++p;
                return p;
            }
        }
        ++s;
        while (s < e && *s != '"') {
            if (*s == '\\') ++s;
            if (s < e) ++s;
        }
        if (s < e) ++s;
    }
    return nullptr;
}

static const char* extract_json_str(const char* s, const char* e,
                                     char* buf, std::size_t cap,
                                     std::size_t* out_len) noexcept
{
    if (!s || s >= e || *s != '"') {
        if (buf && cap) buf[0] = '\0';
        if (out_len) *out_len = 0;
        return s;
    }
    ++s;
    std::size_t pos = 0;
    while (s < e && *s != '"') {
        if (*s == '\\') {
            if (pos + 1 < cap) buf[pos++] = *s;
            ++s;
            if (s < e && pos < cap) buf[pos++] = *s;
            if (s < e) ++s;
            continue;
        }
        if (pos + 1 < cap) buf[pos++] = *s;
        ++s;
    }
    if (pos < cap) buf[pos] = '\0';
    if (out_len) *out_len = pos;
    return (s < e) ? s + 1 : e;
}

// Parse the normalised response into an array of VoyagerToolCall descriptors.
static void parse_tool_calls(const char* resp, std::size_t resp_len,
                              VoyagerToolCall* tc_buf, uint32_t tc_cap,
                              uint32_t* tc_count) noexcept
{
    *tc_count = 0;
    if (!resp || resp_len == 0) return;
    const char* end = resp + resp_len;
    const char* tv = find_json_key(resp + 1, end, "tool_calls");
    if (!tv || *tv != '[') return;

    const char* p = tv + 1;
    while (p < end && *tc_count < tc_cap) {
        while (p < end && (*p == ' ' || *p == ',' || *p == '\n')) ++p;
        if (p >= end || *p == ']') break;
        if (*p != '{') { ++p; continue; }

        // Find closing '}'.
        const char* elem_end = p;
        {
            int d = 0;
            const char* q = p;
            while (q < end) {
                if (*q == '"') {
                    ++q;
                    while (q < end && *q != '"') {
                        if (*q == '\\') ++q;
                        if (q < end) ++q;
                    }
                    if (q < end) ++q;
                    continue;
                }
                if (*q == '{') ++d;
                if (*q == '}') { if (d == 1) { elem_end = q + 1; break; } --d; }
                ++q;
            }
        }

        VoyagerToolCall& tc = tc_buf[*tc_count];
        tc.name[0] = '\0'; tc.args_unescaped[0] = '\0'; tc.args_len = 0;

        const char* nv = find_json_key(p + 1, elem_end, "name");
        if (nv && *nv == '"') {
            char raw[64] = {};
            std::size_t rlen = 0;
            extract_json_str(nv, elem_end, raw, sizeof(raw), &rlen);
            const std::size_t cp = (rlen < sizeof(tc.name) - 1) ? rlen : sizeof(tc.name) - 1;
            std::memcpy(tc.name, raw, cp);
            tc.name[cp] = '\0';
        }

        const char* av = find_json_key(p + 1, elem_end, "arguments");
        if (av && *av == '"') {
            // OpenAI-style: arguments is an escaped JSON string.
            char raw_args[2048] = {};
            std::size_t raw_len = 0;
            extract_json_str(av, elem_end, raw_args, sizeof(raw_args), &raw_len);
            tc.args_len = json_unescape(raw_args, raw_len,
                                         tc.args_unescaped, sizeof(tc.args_unescaped));
        } else if (av && *av == '{') {
            // Ollama-style: arguments is a NATIVE JSON object (e.g. {"x":108,"y":64,"z":205}).
            // Copy the balanced {...} substring verbatim — it is already valid JSON for the
            // tool dispatch + action translator (qwen3 returns this form, not an escaped
            // string). Without this, args parse to empty → every move_to degenerates to explore.
            int depth = 0;
            const char* q = av;
            const char* obj_end = elem_end;
            while (q < elem_end) {
                if (*q == '"') {
                    ++q;
                    while (q < elem_end && *q != '"') { if (*q == '\\') ++q; if (q < elem_end) ++q; }
                    if (q < elem_end) ++q;
                    continue;
                }
                if (*q == '{') ++depth;
                else if (*q == '}') { if (depth == 1) { obj_end = q + 1; break; } --depth; }
                ++q;
            }
            std::size_t n = static_cast<std::size_t>(obj_end - av);
            if (n >= sizeof(tc.args_unescaped)) n = sizeof(tc.args_unescaped) - 1;
            std::memcpy(tc.args_unescaped, av, n);
            tc.args_unescaped[n] = '\0';
            tc.args_len = n;
        }

        if (tc.name[0] != '\0') ++(*tc_count);
        p = elem_end;
    }
}

// ── VoyagerPlannerLogic methods ───────────────────────────────────────────────

void VoyagerPlannerLogic::set_model(const char* model_tag) noexcept
{
    if (!model_tag) return;
    std::strncpy(model_, model_tag, sizeof(model_) - 1u);
    model_[sizeof(model_) - 1u] = '\0';
}

void VoyagerPlannerLogic::init() noexcept
{
    if (tools_registered_) return;

    // Start the async worker thread + WakeEvent (TU-static singletons).
    s_worker_stop = false;
    s_wake = ph::WakeEvent::create();
    s_worker_thread = std::thread(worker_main);

    // Register all voyager game tools via S2's register_voyager_tools(reg, ctx).
    // ctx = world_ (MockWorld*) — each tool's DispatchFn casts it to MockWorld* in
    // mock mode. The DataTap seam is the bridge-mode path (§8), not wired in v0.
    if (world_) {
        register_voyager_tools(phyriad::catalog::ToolRegistry::instance(), world_);
        std::fprintf(stderr,
            "[VoyagerPlannerLogic] init: %u tools registered. model=%s\n",
            phyriad::catalog::ToolRegistry::instance().registered_count(), model_);
    } else {
        std::fprintf(stderr,
            "[VoyagerPlannerLogic] init: WARNING world_==nullptr; "
            "construct with a MockWorld& or call set_world() before init().\n");
    }

    // FR-PHYRIAGER-5 backend B: non-fatally attach to the frame region.
    // The VLM describe worker reads frames; the planner remains text-only.
    if (s_frame_tap.open()) {
        std::fprintf(stderr,
            "[VoyagerPlannerLogic] frame.v1 attached — VLM describe worker will start.\n");
    } else {
        std::fprintf(stderr,
            "[VoyagerPlannerLogic] frame.v1 not found — VLM describe worker waits for 5b.\n");
    }

    // FR-PHYRIAGER-5 backend B: start the dedicated VLM describe worker thread.
    // Env overrides: PHYRIAGER_VLM_MODEL (default qwen2.5vl:3b),
    //                PHYRIAGER_VLM_ENDPOINT (default http://localhost:11435/api/chat).
    {
        const char* vlm_model = std::getenv("PHYRIAGER_VLM_MODEL");
        const char* vlm_ep    = std::getenv("PHYRIAGER_VLM_ENDPOINT");
        if (vlm_model) {
            std::strncpy(s_vlm_model, vlm_model, sizeof(s_vlm_model) - 1u);
            s_vlm_model[sizeof(s_vlm_model) - 1u] = '\0';
        }
        if (vlm_ep) {
            std::strncpy(s_vlm_endpoint, vlm_ep, sizeof(s_vlm_endpoint) - 1u);
            s_vlm_endpoint[sizeof(s_vlm_endpoint) - 1u] = '\0';
        }
        std::fprintf(stderr,
            "[VoyagerPlannerLogic] VLM describe worker: model='%s' endpoint='%s'\n",
            s_vlm_model, s_vlm_endpoint);
        s_vlm_worker_stop = false;
        s_vlm_worker_thread = std::thread(vlm_worker_main);
    }

    tools_registered_ = 1u;
}

// Step 2: build the prompt and fire the first async chat of this planning cycle.
void VoyagerPlannerLogic::compose_prompt_and_start_async_() noexcept
{
    ++plan_request_id;
    agent_iter = 1u;

    // ── Read perception through the DataTap seam (mock or bridge backend) ─────
    // The agent no longer reads MockWorld fields directly; perception arrives as a
    // PlayerState POD, identical whether the backend is MockWorld or the bridge ring.
    PlayerState ps{};
    const bool     have_ps = read_player(&ps);
    const float    px      = have_ps ? ps.pos_x              : 0.0f;
    const float    py      = have_ps ? ps.pos_y              : 0.0f;
    const float    pz      = have_ps ? ps.pos_z              : 0.0f;
    const float    health  = have_ps ? ps.health             : 0.0f;
    const uint32_t food    = have_ps ? static_cast<uint32_t>(ps.hunger) : 0u;
    const uint32_t biome   = have_ps ? ps.biome_id           : 0u;
    const uint64_t gtick   = have_ps ? ps.game_tick          : 0ull;
    const char*    inv_sum = have_ps ? ps.inventory_summary  : "";

    // Environment + chat context: drained through the seam. In bridge mode the Fabric
    // mod publishes the surroundings observation as an ENV event on this channel
    // (sender "ENV"); real player chat rides it too. Mock backend returns 0.
    static ChatRingEvent chat_ring[4];
    uint32_t chat_count = 0u;
    if (tap_.drain_chat != nullptr) {
        chat_count = tap_.drain_chat(tap_.ctx, chat_ring, 4u);
    }

    // ── Build game-state description string ──────────────────────────────────
    static char gamestate_buf[1024];
    std::snprintf(gamestate_buf, sizeof(gamestate_buf),
        "Position: (%.1f, %.1f, %.1f) | Health: %.1f | Food: %u | "
        "BiomeId: %u | GameTick: %llu | Inventory: %s",
        (double)px, (double)py, (double)pz,
        (double)health, food, biome, (unsigned long long)gtick,
        inv_sum[0] ? inv_sum : "(empty)");

    // ── Build system prompt ──────────────────────────────────────────────────
    static const char kSystemPrompt[] =
        "You are an autonomous Minecraft player (the Phyriad agent). Survive and progress.\n"
        "\n"
        "WHAT YOU KNOW (Minecraft common sense every player has):\n"
        "- PROGRESSION: gather wood from trees -> craft planks & sticks -> craft wooden\n"
        "  tools (axe, pickaxe, sword) -> mine stone with a pickaxe -> stone tools -> coal\n"
        "  & iron. You start empty-handed; wood is the first goal.\n"
        "- BIOMES: FOREST/PLAINS/TAIGA/JUNGLE/SAVANNA have trees. DESERT/OCEAN/BEACH/SNOWY/\n"
        "  STONY have NO trees -- you must TRAVEL to a wooded biome for wood. Desert is\n"
        "  sand & cactus; oceans are water.\n"
        "- DAY/NIGHT: at night hostile mobs spawn. At night you may sleep_in_bed to skip to\n"
        "  morning (needs a bed). Daytime is safer to explore and work.\n"
        "- ANIMALS (passive; basic player knowledge): pig -> kill for porkchop (food). cow ->\n"
        "  kill for beef + leather, OR use a bucket on it for milk. sheep -> shear for wool,\n"
        "  OR kill for mutton + wool. chicken -> kill for meat + feathers (drops eggs too).\n"
        "  Cook raw meat in a furnace for better food. Fish/squid live in water.\n"
        "- HOSTILES: zombie, skeleton, spider attack you (mostly at night). creeper EXPLODES\n"
        "  -> keep your distance or it destroys terrain. Fight with a sword; flee if low HP.\n"
        "- SURVIVAL: hunger drops over time; eat (kill animals) when food is low. Health\n"
        "  only regenerates when food is high. You can swim but drown if underwater too\n"
        "  long; avoid lava and long falls.\n"
        "- TOOLS: axe chops wood, pickaxe mines stone/ore, sword fights, shovel digs\n"
        "  sand/dirt. Use the right tool.\n"
        "\n"
        "WHAT YOU PERCEIVE: ONLY the GAME STATE + ENV lines (position, health, food, biome,\n"
        "inventory, nearby ground/front blocks, nearby mobs, and 'wood@x,y,z' if a tree is\n"
        "near). You cannot query the world -- act on what you are given.\n"
        "\n"
        "HOW TO ACT (exactly ONE tool call per turn, then one short reason):\n"
        "- See 'wood@x,y,z' -> move_to it to reach the tree (then break_block to chop).\n"
        "- Need something NOT nearby (e.g. wood while biome is desert) -> EXPLORE: move_to\n"
        "  a point 60+ blocks away in a direction to reach a new biome; VARY the direction,\n"
        "  do not repeat the same spot.\n"
        "- Passive animal near + food low -> attack_entity it. Hostile mob near + health\n"
        "  low -> move_to away. Night + have a bed -> sleep_in_bed.\n"
        "Never invent tool names. Call exactly one provided tool.";

    // ── Compose messages_json ────────────────────────────────────────────────
    int mj = 0;
    s_messages_json[mj++] = '[';

    // System message.
    mj = str_append(s_messages_json, mj, (int)sizeof(s_messages_json),
                     "{\"role\":\"system\",\"content\":\"");
    mj = json_esc_append(s_messages_json, mj, (int)sizeof(s_messages_json),
                          kSystemPrompt, sizeof(kSystemPrompt) - 1u);
    mj = str_append(s_messages_json, mj, (int)sizeof(s_messages_json), "\"}");

    // Game-state user message.
    mj = str_append(s_messages_json, mj, (int)sizeof(s_messages_json),
                     ",{\"role\":\"user\",\"content\":\"");
    mj = json_esc_append(s_messages_json, mj, (int)sizeof(s_messages_json),
                          gamestate_buf, std::strlen(gamestate_buf));

    // Append recent chat events (if any).
    for (uint32_t ci = 0; ci < chat_count; ++ci) {
        static const char kChatSep[] = "\\n";
        mj = str_append(s_messages_json, mj, (int)sizeof(s_messages_json), kChatSep);
        mj = json_esc_append(s_messages_json, mj, (int)sizeof(s_messages_json),
                              chat_ring[ci].sender, sizeof(chat_ring[ci].sender));
        mj = str_append(s_messages_json, mj, (int)sizeof(s_messages_json), ": ");
        mj = json_esc_append(s_messages_json, mj, (int)sizeof(s_messages_json),
                              chat_ring[ci].message, sizeof(chat_ring[ci].message));
    }

    // ── FR-PHYRIAGER-5 backend B: inject VLM vision digest ───────────────────
    // The VLM describe worker (vlm_worker_main) describes the current frame as text;
    // we inject it here as "vision: <digest>" so the text planner can reason about
    // what is visually in the scene without receiving images in its own request.
    // Guard: mutex protects the shared digest from the concurrent VLM worker thread.
    {
        std::lock_guard<std::mutex> lk(s_vlm_mutex);
        // FR-PHYRIAGER-6: prefer the richer INSPECT digest if available.
        if (s_inspect_has_digest && s_inspect_digest[0] != '\0') {
            mj = str_append(s_messages_json, mj, (int)sizeof(s_messages_json),
                             "\\nvision[inspect]: ");
            mj = json_esc_append(s_messages_json, mj, (int)sizeof(s_messages_json),
                                  s_inspect_digest, std::strlen(s_inspect_digest));
            // Consume the INSPECT digest (one-shot; next cycle reverts to SCOUT).
            s_inspect_digest[0] = '\0';
            s_inspect_has_digest = false;
        } else if (s_vlm_has_digest && s_vlm_digest[0] != '\0') {
            mj = str_append(s_messages_json, mj, (int)sizeof(s_messages_json), "\\nvision: ");
            mj = json_esc_append(s_messages_json, mj, (int)sizeof(s_messages_json),
                                  s_vlm_digest, std::strlen(s_vlm_digest));
        }
    }

    // ── P7 (ADVANCEMENT_GRAPH S8): inject bounded lessons digest block ────────
    // ctx key = "planner|biome<N>": this tick loop does not track a WorldGraph goal/primitive
    // (WorldGraph.hpp/next_goal() is not wired into VoyagerPlannerLogic as of P7 — that
    // integration is separate, later work), so `biome` is the only stable per-cycle context
    // signal available here; "planner" names this generic text-planner routine (there is no
    // finer-grained primitive selector at this call site to key on instead). compose_lessons_block
    // itself enforces the <=512-char, whole-entries-only bound (Lessons.hpp); a nullptr lessons_
    // (tests/standalone) or an empty result skips the block entirely, same as the vision digest.
    if (lessons_ != nullptr) {
        char lessons_ctx_key[64];
        std::snprintf(lessons_ctx_key, sizeof(lessons_ctx_key), "planner|biome%u", biome);
        char lessons_block[Lessons::kDigestMaxChars + 1];
        const std::size_t ll = compose_lessons_block(*lessons_, lessons_ctx_key,
                                                       lessons_block, sizeof(lessons_block));
        if (ll > 0) {
            mj = str_append(s_messages_json, mj, (int)sizeof(s_messages_json), "\\n");
            mj = json_esc_append(s_messages_json, mj, (int)sizeof(s_messages_json),
                                  lessons_block, ll);
        }
    }

    mj = str_append(s_messages_json, mj, (int)sizeof(s_messages_json), "\"}");

    // Close array; record close pos for agent iteration extension.
    s_mj_close_pos = mj;
    s_messages_json[mj++] = ']';
    if (mj < (int)sizeof(s_messages_json)) s_messages_json[mj] = '\0';

    // ── Build tools_json via ToolRegistry::iter_descriptors ──────────────────
    // Captureless lambda — dogma 9.
    struct ToolsCtx { char* buf; int* pos; int cap; bool first; };
    int tj = 0;
    s_tools_json[tj++] = '[';
    ToolsCtx tctx = {s_tools_json, &tj, (int)sizeof(s_tools_json), true};
    phyriad::catalog::ToolRegistry::instance().iter_descriptors(&tctx,
        [](void* user, const char* /*name*/, const char* schema_json) noexcept {
            auto* c = static_cast<ToolsCtx*>(user);
            if (!schema_json) return;
            if (!c->first) {
                if (*c->pos < c->cap - 1) c->buf[(*c->pos)++] = ',';
            }
            c->first = false;
            const char* s = schema_json;
            while (*s && *c->pos < c->cap - 1) c->buf[(*c->pos)++] = *s++;
        });
    if (tj < (int)sizeof(s_tools_json)) s_tools_json[tj++] = ']';
    if (tj < (int)sizeof(s_tools_json)) s_tools_json[tj]   = '\0';

    // ── Fire async chat ───────────────────────────────────────────────────────
    if (ollama.start_chat_async(model_, s_messages_json, s_tools_json)) {
        dispatch_state_ = 1u;  // WaitingForResponse
        // P4 telemetry: mark the round-trip start (the "llm" record is emitted on drain).
        llm_start_ms_   = tel_now_ms();
        llm_start_tick_ = last_player_tick;
    } else {
        std::fprintf(stderr,
            "[VoyagerPlannerLogic] start_chat_async refused "
            "(already in flight?) request_id=%llu\n",
            (unsigned long long)plan_request_id);
    }
}

// Step 4: dispatch tool calls from the LLM response.
void VoyagerPlannerLogic::dispatch_tool_calls_(const char* resp,
                                                std::size_t resp_len) noexcept
{
    static VoyagerToolCall tc_buf[8];
    uint32_t tc_count = 0u;
    // resp_len bounds the parse (it is the caller's strlen of resp), so
    // parse_tool_calls need not re-scan for the terminator.
    parse_tool_calls(resp, resp_len, tc_buf, 8u, &tc_count);

    std::fprintf(stderr,
        "[VoyagerPlannerLogic] response received: %zu bytes, %u tool_call(s)\n",
        resp_len, tc_count);
    if (tc_count == 0u) {
        std::fprintf(stderr, "[VoyagerPlannerLogic] resp head: %.200s\n", resp);
    }

    using namespace phyriad::catalog;

    for (uint32_t i = 0; i < tc_count; ++i) {
        const VoyagerToolCall& tc = tc_buf[i];
        if (tc.name[0] == '\0') continue;

        ToolArgs args{};
        args.json_bytes = tc.args_unescaped;
        args.json_len   = static_cast<uint32_t>(tc.args_len);

        ToolResult result{};
        result.buf     = s_tool_result;
        result.buf_cap = static_cast<uint32_t>(sizeof(s_tool_result));

        const ErrorCode ec =
            ToolRegistry::instance().dispatch_by_name(tc.name, args, result);

        if (ec == ErrorCode::None) {
            std::fprintf(stderr,
                "[VoyagerPlannerLogic] tool dispatch: %s args=%.120s → %s\n",
                tc.name, tc.args_unescaped, result.ok ? "ok" : "fn-returned-false");
        } else {
            // In bridge mode no MockWorld-backed tools are registered, so dispatch
            // returns Unavailable — expected; the action is still emitted below.
            std::fprintf(stderr,
                "[VoyagerPlannerLogic] tool dispatch error: %s ec=%u\n",
                tc.name, static_cast<uint32_t>(ec));
        }

        // ── Emit the decision as a GameAction through the DataTap seam (§4/§5) ──
        // For the 8 ACTION tools, translate name+args → GameAction → emit_action.
        // Mock backend: emit_action is a no-op (the dispatch above mutated MockWorld).
        // Bridge backend: emit_action publishes to the action ring for the game side.
        // Perception/META tools translate to nothing (action_from_tool_call → false).
        if (tap_.emit_action != nullptr) {
            GameAction act{};
            if (action_from_tool_call(tc.name, tc.args_unescaped, &act, plan_request_id)) {
                tap_.emit_action(tap_.ctx, &act);
            }
        }

        // P4 milestone hook (deferred — needs SkillFact Category access via HolonContext):
        // if (is_milestone_achieved(tc.name, result)) {
        //     Category<SkillFact>::put(skill_key, skill_fact);
        //     pheromone_channel.deposit(...);
        // }
    }

    // If there were tool calls, extend messages_json and start the next agent iter
    // (assistant + tool turns → next LLM call), up to kMaxAgentIter.
    if (tc_count > 0u && agent_iter < kMaxAgentIter) {
        ++agent_iter;
        // Extension: re-open array at s_mj_close_pos, add assistant+tool turns,
        // close.  For v0 a simple re-start is sufficient; supervisor can add
        // multi-turn extension per master_holon's f4_process_async_response pattern.
        if (ollama.start_chat_async(model_, s_messages_json, s_tools_json)) {
            dispatch_state_ = 1u;
            llm_start_ms_ = tel_now_ms();   // P4: the agent-iter continuation is its own round-trip
        } else {
            dispatch_state_ = 0u;
        }
    } else {
        // No tool calls (pure text) or max iterations reached → back to Idle.
        dispatch_state_ = 0u;
    }
}

// Drain the worker's response, parse, dispatch.
void VoyagerPlannerLogic::process_async_response_() noexcept
{
    static char resp_local[65536];
    resp_local[0] = '\0';

    const VoyagerChatResult cr = ollama.fetch_chat_result(resp_local, sizeof(resp_local));

    // ── P4 telemetry: the "llm" round-trip record (tier, input digest, decision, real latency ms) ──
    // Emitted for BOTH success and failure (a failed/timed-out call is itself signal). tier="t1a"
    // for now (the always-hot tactical pair, VISION.md); in/out are truncated to 256 chars + escaped
    // inside EventLog. On the tick thread → no race with the HTTP worker.
    if (event_log_) {
        const uint64_t ms = tel_now_ms() - llm_start_ms_;
        event_log_->llm(llm_start_tick_, "t1a", s_messages_json,
                        (cr == VoyagerChatResult::Ok) ? resp_local : "[fetch-error]",
                        static_cast<uint32_t>(ms));
    }

    if (cr != VoyagerChatResult::Ok) {
        std::fprintf(stderr,
            "[VoyagerPlannerLogic] fetch_chat_result error: code=%u\n",
            static_cast<uint32_t>(cr));
        dispatch_state_ = 0u;
        return;
    }

    const std::size_t resp_len = std::strlen(resp_local);
    dispatch_tool_calls_(resp_local, resp_len);
    // dispatch_state_ is set inside dispatch_tool_calls_.
}

// ── Main tick entry point ─────────────────────────────────────────────────────
void VoyagerPlannerLogic::tick() noexcept
{
    ++tick_counter;

    // First tick: boot.
    if (tick_counter == 1u) {
        init();
    }

    // ── WaitingForResponse branch ─────────────────────────────────────────────
    // Depends only on the Ollama async state — no perception needed.
    if (dispatch_state_ == 1u) {
        if (ollama.is_chat_ready()) {
            process_async_response_();
        }
        return;  // non-blocking: substrate sweep continues
    }

    // ── Idle branch: decide whether to trigger a new planning cycle ───────────
    // Perception (and the game-tick clock) come through the DataTap seam — mock or
    // bridge backend, indistinguishable to the agent. Skip the tick if no snapshot
    // is available yet (no backend wired, or the bridge ring is still empty).
    PlayerState ps{};
    if (!read_player(&ps)) return;
    const uint64_t gtick = ps.game_tick;

    // FR-PHYRIAGER-7: when the brain FSM gates planning, NEVER auto-re-plan on the interval.
    // Plan exactly once per request_plan() (fired in DECIDE on a fresh INSPECT digest).
    if (external_plan_control_) {
        if (plan_requested_) {
            plan_requested_  = 0u;
            last_player_tick = gtick;
            compose_prompt_and_start_async_();
        }
        return;
    }

    // Default (standalone runner / tests): trigger the first plan immediately
    // (plan_request_id still 0), then re-plan once kPlanIntervalTicks (~1 s) elapsed.
    if (plan_request_id == 0u || gtick >= last_player_tick + kPlanIntervalTicks) {
        last_player_tick = gtick;
        compose_prompt_and_start_async_();
    }
}

// ── FR-PHYRIAGER-5/6 — shared VLM describe helpers ───────────────────────────

// Build a VLM /api/chat POST body: model + keep_alive + ONE user message carrying the
// prompt and the base64 image. NO "tools" (vision models 400 on tools). keep_alive=30m
// keeps the model resident on the GPU between calls (measured: a cold reload costs ~3 s).
// Returns the body length (>0 on success).
static int build_vlm_describe_body(const char* prompt, const char* b64,
                                   char* out, int out_cap) noexcept
{
    int n = 0;
    n = str_append(out, n, out_cap, "{\"model\":\"");
    n = str_append(out, n, out_cap, s_vlm_model);
    n = str_append(out, n, out_cap, "\",\"keep_alive\":\"30m\","
                                    "\"messages\":[{\"role\":\"user\",\"content\":\"");
    n = str_append(out, n, out_cap, prompt);
    n = str_append(out, n, out_cap, "\",\"images\":[\"");
    n = str_append(out, n, out_cap, b64);
    n = str_append(out, n, out_cap, "\"]}],\"stream\":false}");
    if (n < out_cap) out[n] = '\0';
    return n;
}

// Parse "content":"..." (Ollama /api/chat) from raw into out (NUL-terminated, unescaped).
// Returns true when a non-empty content field was found.
static bool parse_vlm_content(const char* raw, char* out, std::size_t out_cap) noexcept
{
    if (!out || out_cap == 0u) return false;
    out[0] = '\0';
    const char* cv = raw ? std::strstr(raw, "\"content\":\"") : nullptr;
    if (!cv) return false;
    cv += std::strlen("\"content\":\"");
    std::size_t di = 0;
    while (*cv && *cv != '"' && di + 1u < out_cap) {
        if (*cv == '\\' && *(cv + 1u)) ++cv;            // skip the escape prefix
        if (*cv && di + 1u < out_cap) out[di++] = *cv++;
    }
    out[di] = '\0';
    return di > 0;
}

// Encode an RGB frame at its NATIVE resolution, POST the single-view describe prompt to
// the VLM, and write the parsed description into out. Returns true on success.
// Used by SINGLE inspect and by each per-heading capture of the panorama.
static bool vlm_describe_view(const uint8_t* px, uint32_t w, uint32_t h,
                              const shm::FrameHeader* hdr,
                              char* out, std::size_t out_cap) noexcept
{
    const int nb64 = encode_rgb_b64_png(px, w, h, 3u, hdr && hdr->flip_v,
                                        s_vlm_b64, sizeof(s_vlm_b64));
    if (nb64 <= 0) return false;
    const int blen = build_vlm_describe_body(kInspectViewPrompt, s_vlm_b64,
                                             s_vlm_body, (int)sizeof(s_vlm_body));
    if (blen <= 0) return false;

    uint32_t written = 0u;
    s_vlm_raw_resp[0] = '\0';
    bool http_ok = false;
#if defined(_WIN32)
    http_ok = winhttp_post(s_vlm_endpoint, s_vlm_body, 60u * 1000u,
                            s_vlm_raw_resp, sizeof(s_vlm_raw_resp), &written);
#else
    (void)written;
#endif
    if (!http_ok || written == 0u) return false;
    return parse_vlm_content(s_vlm_raw_resp, out, out_cap);
}

// ── FR-PHYRIAGER-6 — SINGLE inspect: one hi-res capture at the current yaw ────
// Captures one 512² NATIVE frame (handshake: wait for the mod to write a fresh hi-res
// frame after inspect=1), brightness-gates it, describes it, stores the digest.
// Falls back to the SCOUT 256² frame if framehi.v1 is absent (mod 5b not deployed).
static void run_inspect_single() noexcept
{
    const uint8_t*   px = nullptr;
    uint32_t         vw = 0u, vh = 0u;
    shm::FrameHeader hdr{};
    bool             got_hi = false;

    if (s_hi_tap.is_open()) {
        const uint32_t pre = s_hi_tap.current_seq();
        for (int wait = 0; wait < 60 && !s_vlm_worker_stop; ++wait) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if (s_hi_tap.current_seq() > pre + 1u) {
                got_hi = s_hi_tap.try_latest(&s_hi_snap, &hdr);
                break;
            }
        }
        if (got_hi) { px = s_hi_snap.px; vw = shm::frame_hi::kW; vh = shm::frame_hi::kH; }
    }
    if (!got_hi && s_frame_tap.is_open()) {             // degrade to SCOUT quality
        if (s_frame_tap.try_latest(&s_vlm_frame_snap, &hdr)) {
            px = s_vlm_frame_snap.px; vw = shm::frame::kW; vh = shm::frame::kH;
        }
    }

    char result[512];
    if (!px) {
        std::strncpy(result, "(no frame available to inspect)", sizeof(result) - 1u);
        result[sizeof(result) - 1u] = '\0';
    } else {
        const float luma = compute_frame_luma(px, static_cast<std::size_t>(vw) * vh);
        if (luma < kLumaBrightThreshold) {
            std::strncpy(result, "too dark to make out details (night / no light source)",
                         sizeof(result) - 1u);
            result[sizeof(result) - 1u] = '\0';
            std::fprintf(stderr, "[INSPECT] brightness gate: luma=%.1f < %.1f — skip VLM\n",
                         luma, kLumaBrightThreshold);
        } else if (!vlm_describe_view(px, vw, vh, &hdr, result, sizeof(result))) {
            std::strncpy(result, "(inspect describe failed)", sizeof(result) - 1u);
            result[sizeof(result) - 1u] = '\0';
            std::fprintf(stderr, "[INSPECT] single VLM POST failed\n");
        }
    }

    std::lock_guard<std::mutex> lk(s_vlm_mutex);
    std::strncpy(s_inspect_digest, result, sizeof(s_inspect_digest) - 1u);
    s_inspect_digest[sizeof(s_inspect_digest) - 1u] = '\0';
    s_inspect_has_digest = true;
    std::fprintf(stderr, "[INSPECT] single digest: %.160s\n", result);
}

// ── FR-PHYRIAGER-6 — PANORAMA: 4 REAL yaw rotations, one capture+describe each ─
// HONEST: the agent physically turns to 4 headings (base, +90, +180, +270) and the VLM
// describes ONLY the forward view at each — never one frame asked "what is behind". The
// brain loop applies the requested yaw (inspect_panorama_drive) and confirms gaze-settle
// from real perception. The 4 single-view descriptions are then composed by direction.
static void run_inspect_panorama() noexcept
{
    static const int kOffsets[4] = {0, 90, 180, 270};
    char segs[4][256];
    for (int i = 0; i < 4; ++i) std::strncpy(segs[i], "(unseen)", sizeof(segs[i]));

    // Begin the handshake: clear base + counters, then announce the panorama is live.
    s_pano_base_valid.store(false);
    s_pano_request_seq.store(0u);
    s_pano_settled_seq.store(0u);
    s_pano_offset.store(0);
    s_pano_active.store(true);

    for (int i = 0; i < 4 && !s_vlm_worker_stop; ++i) {
        // 1. Request heading i; the brain loop turns the gaze there.
        s_pano_offset.store(kOffsets[i]);
        const uint32_t my_req = s_pano_request_seq.fetch_add(1u) + 1u;

        // 2. Wait for the brain loop to confirm the REAL gaze reached the heading (~4 s cap).
        bool settled = false;
        for (int w = 0; w < 80 && !s_vlm_worker_stop; ++w) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if (s_pano_settled_seq.load() >= my_req) { settled = true; break; }
        }
        if (!settled) {
            std::snprintf(segs[i], sizeof(segs[i]), "(gaze did not settle)");
            continue;
        }

        // 3. Wait for a fresh hi-res capture at the settled heading (~3 s cap).
        const uint32_t pre = s_hi_tap.current_seq();
        bool             got = false;
        shm::FrameHeader hdr{};
        for (int w = 0; w < 60 && !s_vlm_worker_stop; ++w) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if (s_hi_tap.current_seq() > pre + 1u) {
                got = s_hi_tap.try_latest(&s_hi_snap, &hdr);
                break;
            }
        }
        if (!got) { std::snprintf(segs[i], sizeof(segs[i]), "(no capture)"); continue; }

        // 4. Brightness gate per heading.
        const float luma = compute_frame_luma(
            s_hi_snap.px, static_cast<std::size_t>(shm::frame_hi::kW) * shm::frame_hi::kH);
        if (luma < kLumaBrightThreshold) {
            std::snprintf(segs[i], sizeof(segs[i]), "too dark");
            continue;
        }

        // 5. Describe ONLY this forward view (single-view prompt — no unseen directions).
        if (!vlm_describe_view(s_hi_snap.px, shm::frame_hi::kW, shm::frame_hi::kH,
                               &hdr, segs[i], sizeof(segs[i]))) {
            std::snprintf(segs[i], sizeof(segs[i]), "(describe failed)");
        }
    }

    s_pano_active.store(false);

    // Compose the honest surroundings digest: each segment is what the VLM actually saw.
    char composed[512];
    inspect_compose_panorama(segs[0], segs[1], segs[2], segs[3],
                             composed, sizeof(composed));
    {
        std::lock_guard<std::mutex> lk(s_vlm_mutex);
        std::strncpy(s_inspect_digest, composed, sizeof(s_inspect_digest) - 1u);
        s_inspect_digest[sizeof(s_inspect_digest) - 1u] = '\0';
        s_inspect_has_digest = true;
    }
    std::fprintf(stderr, "[INSPECT] panorama digest: %.200s\n", composed);
}

// ── FR-PHYRIAGER-5 backend B — VLM describe worker ───────────────────────────
// Dedicated thread: loops grabbing the latest frame, encoding it to PNG/base64,
// POSTing to the VLM WITHOUT tools (vision models give HTTP 400 with tools),
// parsing the text response, storing in s_vlm_digest.
// The ~5-8 s VLM latency is the natural throttle — no explicit sleep on success.
static void vlm_worker_main() noexcept
{
    while (!s_vlm_worker_stop) {

        // ── FR-PHYRIAGER-6 INSPECT path ──────────────────────────────────────
        if (s_inspect_requested.load()) {
            // Open the hi-res tap if not already done (non-fatal: SINGLE degrades to
            // the SCOUT frame; PANORAMA needs hi-res but still produces honest segments).
            if (!s_hi_tap.is_open()) {
                if (s_hi_tap.open()) std::fprintf(stderr, "[INSPECT] framehi.v1 opened\n");
                else std::fprintf(stderr,
                    "[INSPECT] framehi.v1 absent — SINGLE degrades to SCOUT frame\n");
            }

            // Dispatch by mode. The 512² NATIVE frame is sent to the VLM at full
            // resolution (FIX 1 — no downsample). PANORAMA physically rotates through
            // 4 real yaws and composes 4 single-view descriptions (FIX 2 — honest).
            if (s_inspect_panorama.load()) run_inspect_panorama();
            else                          run_inspect_single();

            // Done — clear flag so the brain stops sending inspect=1.
            s_inspect_requested.store(false);
            continue;  // back to SCOUT loop
        }

        // ── SCOUT path (normal continuous VLM describe) ───────────────────────

        // 1. Need the frame region to be open.
        if (!s_frame_tap.is_open()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }

        // 2. Get the latest consistent frame.
        shm::FrameHeader hdr{};
        if (!s_frame_tap.try_latest(&s_vlm_frame_snap, &hdr)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        // 2b. Honesty brightness gate (D-13): before encoding + posting.
        {
            const float luma = compute_frame_luma(s_vlm_frame_snap.px,
                                                   shm::frame::kW * shm::frame::kH);
            if (luma < kLumaBrightThreshold) {
                std::lock_guard<std::mutex> lk(s_vlm_mutex);
                const char kDark[] =
                    "too dark to make out details (night / no light source)";
                std::strncpy(s_vlm_digest, kDark, sizeof(s_vlm_digest) - 1u);
                s_vlm_digest[sizeof(s_vlm_digest) - 1u] = '\0';
                s_vlm_has_digest = true;
                std::fprintf(stderr,
                    "[VLM-worker] brightness gate: luma=%.1f < %.1f — skip VLM\n",
                    luma, kLumaBrightThreshold);
                std::this_thread::sleep_for(std::chrono::seconds(2));
                continue;
            }
        }

        // 3. Encode to PNG → base64 (reuses encode_frame_b64_png + stb_image_write).
        const int nb64 = encode_frame_b64_png(s_vlm_frame_snap, &hdr,
                                               s_vlm_b64, sizeof(s_vlm_b64));
        if (nb64 <= 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        // 4. Build POST body via the shared builder (NO "tools" + keep_alive=30m).
        //    SCOUT prompt: a fast one-sentence gist (the continuous low-acuity stream).
        static const char kScoutPrompt[] =
            "Describe this Minecraft view in one sentence: objects + rough positions.";
        if (build_vlm_describe_body(kScoutPrompt, s_vlm_b64,
                                    s_vlm_body, (int)sizeof(s_vlm_body)) <= 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        // 5. POST (blocking — the VLM call IS the throttle).
        uint32_t written = 0u;
        s_vlm_raw_resp[0] = '\0';
        bool http_ok = false;
#if defined(_WIN32)
        http_ok = winhttp_post(s_vlm_endpoint, s_vlm_body,
                                60u * 1000u,   // 60 s timeout for slow VLM
                                s_vlm_raw_resp, sizeof(s_vlm_raw_resp), &written);
#else
        // POSIX stub — supervisor wires real HTTP backend if needed.
        (void)written;
        http_ok = false;
#endif

        if (!http_ok || written == 0u) {
            std::fprintf(stderr,
                "[VLM-worker] POST failed (model=%s endpoint=%s) — will retry\n",
                s_vlm_model, s_vlm_endpoint);
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }

        // 6. Parse "content":"..." from the Ollama response.
        const char* cv = std::strstr(s_vlm_raw_resp, "\"content\":\"");
        if (!cv) {
            std::fprintf(stderr, "[VLM-worker] no 'content' in response; head: %.80s\n",
                         s_vlm_raw_resp);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            continue;
        }
        cv += std::strlen("\"content\":\"");
        char new_digest[512] = {};
        std::size_t di = 0;
        while (*cv && *cv != '"' && di + 1u < sizeof(new_digest)) {
            if (*cv == '\\' && *(cv + 1u)) { ++cv; }  // skip escape prefix
            if (*cv && di + 1u < sizeof(new_digest)) new_digest[di++] = *cv++;
        }
        new_digest[di] = '\0';

        // 7. Publish the digest (protected by mutex so tick thread reads consistently).
        {
            std::lock_guard<std::mutex> lk(s_vlm_mutex);
            std::strncpy(s_vlm_digest, new_digest, sizeof(s_vlm_digest) - 1u);
            s_vlm_digest[sizeof(s_vlm_digest) - 1u] = '\0';
            s_vlm_has_digest = true;
        }
        std::fprintf(stderr, "[VLM-worker] vision digest: %.120s\n", new_digest);
        // No explicit sleep: the ~5-8 s VLM latency is the natural throttle.
    }
}

// ── Test helpers — exposed to voyager_vision_test (same TU, no header needed) ─

void vlm_test_set_digest(const char* digest) noexcept
{
    std::lock_guard<std::mutex> lk(s_vlm_mutex);
    if (digest && digest[0] != '\0') {
        std::strncpy(s_vlm_digest, digest, sizeof(s_vlm_digest) - 1u);
        s_vlm_digest[sizeof(s_vlm_digest) - 1u] = '\0';
        s_vlm_has_digest = true;
    } else {
        s_vlm_digest[0]  = '\0';
        s_vlm_has_digest = false;
    }
}

// Build the VLM describe request body for a given b64 string (mirrors vlm_worker_main).
// Routes through the shared builder so the test exercises the SAME body the worker sends
// (images present, NO tools, keep_alive). Returns true when the body was written.
bool vlm_test_build_describe_body(const char* b64, char* out, std::size_t out_cap) noexcept
{
    if (!b64 || !out || out_cap == 0u) return false;
    return build_vlm_describe_body(
        "Describe this Minecraft view in one sentence: objects + rough positions.",
        b64, out, (int)out_cap) > 0;
}

// Simulate the vision injection that compose_prompt_and_start_async_() performs.
// Sets the digest, then builds the fragment that would appear in the user message.
// Returns true iff a non-empty vision line was produced; writes it into out.
bool vlm_test_observation_has_vision(const char* digest_to_set,
                                      char* out, std::size_t out_cap) noexcept
{
    vlm_test_set_digest(digest_to_set);
    if (!out || out_cap == 0u) return false;
    out[0] = '\0';
    std::lock_guard<std::mutex> lk(s_vlm_mutex);
    if (!s_vlm_has_digest || s_vlm_digest[0] == '\0') return false;
    int n = 0;
    n = str_append(out, n, (int)out_cap, "vision: ");
    n = str_append(out, n, (int)out_cap, s_vlm_digest);
    if (n < (int)out_cap) out[n] = '\0';
    return true;
}

// ── FR-PHYRIAGER-6 INSPECT test helpers ──────────────────────────────────────

void inspect_test_trigger(bool panorama) noexcept
{
    trigger_inspect(panorama);
}

bool inspect_test_is_requested() noexcept
{
    return s_inspect_requested.load();
}

bool inspect_test_has_digest() noexcept
{
    std::lock_guard<std::mutex> lk(s_vlm_mutex);
    return s_inspect_has_digest && s_inspect_digest[0] != '\0';
}

const char* inspect_test_get_digest() noexcept
{
    // Caller must not use the pointer after releasing the mutex; for test-only use.
    return s_inspect_digest;
}

void inspect_test_reset() noexcept
{
    s_inspect_requested.store(false);
    s_inspect_panorama.store(false);
    std::lock_guard<std::mutex> lk(s_vlm_mutex);
    s_inspect_digest[0]  = '\0';
    s_inspect_has_digest = false;
}

// ── FR-PHYRIAGER-5 5c — encode_frame_b64_png ────────────────────────────────
// Implements FrameAnalysis.hpp.  Used by both the VLM worker and tests.
// Step 1: write PNG via stbi_write_png_to_func into s_png_scratch (TU-static).
// Step 2: base64-encode s_png_scratch into out_b64.
// Returns number of b64 chars written (>0 = success), 0 on failure.

namespace {

// PNG write callback: appends bytes into a fixed caller-owned buffer.
struct PngBuf { uint8_t* data; int cap; int pos; };
static void png_cb(void* ctx, void* data, int n) noexcept {
    PngBuf* b = static_cast<PngBuf*>(ctx);
    if (b->pos + n > b->cap) n = b->cap - b->pos;
    if (n > 0) { std::memcpy(b->data + b->pos, data, static_cast<std::size_t>(n)); b->pos += n; }
}

// Base64 alphabet (standard, not URL-safe — Ollama accepts standard).
static const char kB64Chars[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// Encode `src_len` bytes of `src` as base64 into `dst` (NUL-terminated).
// Returns number of base64 chars written (excluding NUL).
static int base64_encode(const uint8_t* src, int src_len,
                          char* dst, int dst_cap) noexcept {
    int out = 0;
    for (int i = 0; i < src_len && out + 5 < dst_cap; i += 3) {
        const uint32_t n =
            (static_cast<uint32_t>(src[i]) << 16) |
            ((i+1 < src_len ? static_cast<uint32_t>(src[i+1]) : 0u) << 8) |
             (i+2 < src_len ? static_cast<uint32_t>(src[i+2]) : 0u);
        dst[out++] = kB64Chars[(n >> 18) & 0x3Fu];
        dst[out++] = kB64Chars[(n >> 12) & 0x3Fu];
        dst[out++] = (i+1 < src_len) ? kB64Chars[(n >>  6) & 0x3Fu] : '=';
        dst[out++] = (i+2 < src_len) ? kB64Chars[ n        & 0x3Fu] : '=';
    }
    if (out < dst_cap) dst[out] = '\0';
    return out;
}

// TU-static PNG scratch sized for the 768×432 RGB stored-deflate INSPECT PNG (FR-PHYRIAGER-6).
// Raw scanlines = 432×(1+768×3) = 995760 B; stored-deflate + PNG chunk framing ≈ +200 B
// → ~996 KB. 1050000 B leaves headroom. The 384×216 SCOUT frame uses the first ~249 KB.
// BSS (D-2 — not a hot-path allocation).
static uint8_t s_png_scratch[1050000];

} // anonymous namespace

// Generic dimensioned encoder (FR-PHYRIAGER-6): serves SCOUT (256²) and INSPECT (512²).
int encode_rgb_b64_png(const std::uint8_t* pixels,
                        std::uint32_t       w,
                        std::uint32_t       h,
                        std::uint32_t       channels,
                        bool                flip_v,
                        char*               out_b64,
                        std::size_t         out_cap) noexcept
{
    if (!out_b64 || out_cap == 0u) return 0;
    out_b64[0] = '\0';
    if (!pixels || w == 0u || h == 0u || channels == 0u) return 0;

    // If flip_v (GL bottom-up), pass a negative stride so stb walks rows in reverse
    // (producing a correct top-down PNG).
    const std::uint8_t* src = pixels;
    int stride = static_cast<int>(w * channels);
    if (flip_v) {
        src    = pixels + (static_cast<std::size_t>(h) - 1u) * static_cast<std::size_t>(stride);
        stride = -stride;
    }

    // Encode to PNG into s_png_scratch (fails cleanly if the PNG exceeds the scratch).
    PngBuf pb = { s_png_scratch, (int)sizeof(s_png_scratch), 0 };
    const int ok = stbi_write_png_to_func(png_cb, &pb,
                                           static_cast<int>(w),
                                           static_cast<int>(h),
                                           static_cast<int>(channels),
                                           src, stride);
    if (!ok || pb.pos == 0) return 0;

    return base64_encode(s_png_scratch, pb.pos, out_b64, static_cast<int>(out_cap));
}

// SCOUT wrapper: encode a 256×256×3 FramePayload (flip_v from hdr).
int encode_frame_b64_png(const shm::FramePayload& frame,
                          const shm::FrameHeader*   hdr,
                          char*                     out_b64,
                          std::size_t               out_cap) noexcept
{
    return encode_rgb_b64_png(frame.px, shm::frame::kW, shm::frame::kH, shm::frame::kC,
                              hdr && hdr->flip_v, out_b64, out_cap);
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
