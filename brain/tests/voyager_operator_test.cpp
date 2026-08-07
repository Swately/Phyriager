// brain/tests/voyager_operator_test.cpp
// inc 8 (COCKPIT control bus) — OperatorInbox routine-level run/stop ops + catalog name lookup.
//
// Validates the file-JSONL control path end-to-end minus the brain loop:
//
//   CATALOG   (a) build_p0_catalog + build_routine_catalog (the codegen'd lib object links) →
//                 the JSON routines are present (100 respawn, 101 chop_tree); find_by_name
//                 resolves; the "respawn" NAME is duplicated (P0 id 4 vs JSON id 100) and the
//                 P0 one wins by first-match — pinned here so it is a decision, not an accident.
//   RUN       (b) {"op":"run","routine":"chop_tree","params":[3]} → pending with p0=3 and the
//                 def's declared defaults for the unset params; consume_run fires exactly once.
//   RUN BY ID (c) {"op":"run","routine":101} (numeric, no params) → all params = def defaults.
//   BAD RUN   (d) unknown routine name → NO pending, ok:false ack.
//   STOP      (e) {"op":"stop"} → stop_pending; consume_stop exactly once.
//   RUN+STOP  (f) run then stop in ONE poll batch → the queued run is cancelled (stop means stop).
//   NO CATALOG(g) poll without a catalog acks run with an error and sets nothing (compat path).
//
// The inbox/outbox live in the CWD (ctest runs in the build tree); files are removed at start
// so a previous run's lines cannot leak into this one's offsets.
#include "voyager/OperatorInbox.hpp"
#include "voyager/ItemTable.hpp"
#include "voyager/MotionScript.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace phyriad::voyager;
namespace ms = phyriad::voyager::motionscript;

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

void append_line(const char* text) {
    std::FILE* f = std::fopen("operator_inbox.jsonl", "ab");
    if (f) { std::fputs(text, f); std::fputc('\n', f); std::fclose(f); }
}

bool outbox_last_contains(const char* needle) {
    std::FILE* f = std::fopen("operator_outbox.jsonl", "rb");
    if (!f) return false;
    char line[512] = {}, last[512] = {};
    while (std::fgets(line, sizeof(line), f)) std::memcpy(last, line, sizeof(last));
    std::fclose(f);
    return std::strstr(last, needle) != nullptr;
}

}  // namespace

int main() {
    std::remove("operator_inbox.jsonl");
    std::remove("operator_outbox.jsonl");

    static ms::MotionCatalog cat;   // static: MotionScriptDef table is large for a stack frame
    ms::build_p0_catalog(cat);
    const std::uint8_t p0_n = cat.n;
    ms::build_routine_catalog(cat);

    // (a) catalog + name lookup
    check(cat.n > p0_n, "catalog: build_routine_catalog appended at least one JSON routine");
    const ms::MotionScriptDef* chop = cat.find(101u);
    check(chop != nullptr, "catalog: id 101 (chop_tree) present");
    check(cat.find(100u) != nullptr, "catalog: id 100 (json respawn) present");
    check(cat.find_by_name("chop_tree") == chop, "find_by_name: chop_tree -> id 101");
    check(cat.find_by_name("nope_no_such") == nullptr, "find_by_name: unknown -> nullptr");
    const ms::MotionScriptDef* rs = cat.find_by_name("respawn");
    check(rs != nullptr && rs->id == ms::script_id::kRespawn,
          "find_by_name: duplicated name 'respawn' resolves to the P0 def (id 4, first match)");

    ItemTable items;   // empty is fine — run/stop never touch it
    OperatorInbox inbox;
    inbox.init(".");

    // (b) run by name with a partial params array
    append_line("{\"op\":\"run\",\"routine\":\"chop_tree\",\"params\":[3]}");
    check(inbox.poll(items, &cat) == 1, "run: one line consumed");
    check(inbox.task().run_pending, "run: pending after poll");
    check(inbox.task().run_script == 101u, "run: resolved to id 101");
    check(inbox.task().run_p0 == 3.0f, "run: given param overrides p0");
    check(inbox.task().run_p1 == chop->p1 && inbox.task().run_p2 == chop->p2,
          "run: unset params keep the def's declared defaults");
    check(outbox_last_contains("\"ok\":true") && outbox_last_contains("\"id\":101"),
          "run: acked ok with the resolved id");
    std::uint16_t rid = 0u; float rp0 = 0.0f, rp1 = 0.0f, rp2 = 0.0f;
    check(inbox.consume_run(rid, rp0, rp1, rp2) && rid == 101u && rp0 == 3.0f,
          "consume_run: fires once with the resolved values");
    check(!inbox.consume_run(rid, rp0, rp1, rp2), "consume_run: second call is false");

    // (c) run by numeric id, no params → all defaults
    append_line("{\"op\":\"run\",\"routine\":101}");
    inbox.poll(items, &cat);
    check(inbox.task().run_pending && inbox.task().run_script == 101u,
          "run-by-id: numeric routine resolves");
    check(inbox.task().run_p0 == chop->p0, "run-by-id: p0 = def default");
    (void)inbox.consume_run(rid, rp0, rp1, rp2);

    // (d) unknown routine
    append_line("{\"op\":\"run\",\"routine\":\"not_a_routine\"}");
    inbox.poll(items, &cat);
    check(!inbox.task().run_pending, "bad run: no pending set");
    check(outbox_last_contains("\"ok\":false"), "bad run: acked with ok:false");

    // (e) stop
    append_line("{\"op\":\"stop\"}");
    inbox.poll(items, &cat);
    check(inbox.task().stop_pending, "stop: pending after poll");
    check(inbox.consume_stop(), "consume_stop: fires once");
    check(!inbox.consume_stop(), "consume_stop: second call is false");

    // (f) run then stop in one batch → stop cancels the queued run
    append_line("{\"op\":\"run\",\"routine\":\"chop_tree\"}");
    append_line("{\"op\":\"stop\"}");
    check(inbox.poll(items, &cat) == 2, "run+stop: both lines consumed in one poll");
    check(!inbox.task().run_pending, "run+stop: queued run cancelled by the later stop");
    check(inbox.task().stop_pending, "run+stop: stop stands");
    (void)inbox.consume_stop();

    // (g) no catalog → run refused loudly, nothing set
    append_line("{\"op\":\"run\",\"routine\":\"chop_tree\"}");
    inbox.poll(items, nullptr);
    check(!inbox.task().run_pending, "no-catalog: run sets nothing");
    check(outbox_last_contains("no script catalog"), "no-catalog: acked with the error");

    // (e2) manual/auto — the COCKPIT mode switch parses and toggles
    append_line("{\"op\":\"manual\"}");
    inbox.poll(items, &cat);
    check(inbox.task().manual, "manual: mode set");
    append_line("{\"op\":\"auto\"}");
    inbox.poll(items, &cat);
    check(!inbox.task().manual, "auto: mode cleared");

    // (h) restart-replay guard: a NEW inbox object (fresh process) seeds its watermark from the
    // outbox and must consume ZERO of the already-acked lines — a replayed run would re-execute
    // the routine (observed live 2026-08-07 before the guard).
    OperatorInbox inbox2;
    inbox2.init(".");
    check(inbox2.poll(items, &cat) == 0, "restart: previously acked lines are skipped, none re-run");
    check(!inbox2.task().run_pending && !inbox2.task().stop_pending,
          "restart: no phantom pending state from the replay");
    append_line("{\"op\":\"run\",\"routine\":101}");
    check(inbox2.poll(items, &cat) == 1 && inbox2.task().run_pending,
          "restart: a genuinely NEW line after the watermark still consumes");

    std::remove("operator_inbox.jsonl");
    std::remove("operator_outbox.jsonl");

    if (failures == 0) std::fprintf(stdout, "\nALL OPERATOR TESTS PASSED\n");
    else               std::fprintf(stderr, "\n%d OPERATOR TEST(S) FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
// Made with my soul - Swately <3
