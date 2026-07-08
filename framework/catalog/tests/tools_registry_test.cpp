// framework/tools/tests/tools_registry_test.cpp
// tools pillar — P0 unit tests for ToolRegistry.
//
// Self-contained (no test framework): a CHECK macro tallies failures and main()
// returns non-zero on any failure. Each sub-test uses a fresh local ToolRegistry
// for isolation (the class is constructible; copy/move deleted). Covers: register
// round-trip, lookup miss, duplicate-name guard, schema-hash gate pass/fail,
// registration-order independence, full-registry ResourceExhausted, iter_descriptors,
// and ctx threading.
#include <phyriad/catalog/Catalog.hpp>
#include <phyriad/schema/SchemaHash.hpp>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace pt = phyriad::catalog;

namespace {

int g_fail = 0;
#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        if (!(cond)) { std::printf("  FAIL: %s\n", (msg)); ++g_fail; }       \
        else         { std::printf("  ok:   %s\n", (msg)); }                 \
    } while (0)

struct EchoCtx { int calls = 0; void* last_ctx_seen = nullptr; };

bool tool_echo(void* ctx, const char* /*args*/, char* out, std::size_t cap) noexcept {
    if (ctx != nullptr) { auto* c = static_cast<EchoCtx*>(ctx); c->calls++; c->last_ctx_seen = ctx; }
    if (out != nullptr && cap != 0u) std::snprintf(out, cap, "{\"ok\":true,\"value\":\"echo\"}");
    return true;
}
bool tool_fail(void* /*ctx*/, const char* /*args*/, char* out, std::size_t cap) noexcept {
    if (out != nullptr && cap != 0u) std::snprintf(out, cap, "{\"ok\":false,\"error\":\"intentional\"}");
    return false;
}

pt::ToolDescriptor make_desc(const char* name, pt::CapabilityTag cap, pt::DispatchFn fn,
                             phyriad::schema::Hash128 argh = {}) noexcept {
    pt::ToolDescriptor d{};
    std::strncpy(d.name, name, sizeof(d.name) - 1u);
    d.capability_tag   = static_cast<std::uint32_t>(cap);
    d.side_effects     = pt::SideEffects::NONE;
    d.args_schema_hash = argh;
    d.dispatch_fn      = fn;
    d.latency_class    = static_cast<std::uint8_t>(pt::LatencyClass::FAST);
    std::strncpy(d.docstring, "test tool", sizeof(d.docstring) - 1u);
    return d;
}

char g_buf[4096];
pt::ToolResult mk_result() noexcept {
    pt::ToolResult r{};
    r.buf     = g_buf;
    r.buf_cap = sizeof(g_buf);
    return r;
}

} // namespace

int main() {
    using phyriad::ErrorCode;
    using phyriad::schema::Hash128;

    // POD layout sanity (mirrors the header static_asserts at runtime).
    CHECK(sizeof(pt::ToolDescriptor) == 376u, "ToolDescriptor is 376 B");

    // T1 — register + dispatch round-trip.
    {
        pt::ToolRegistry reg;
        auto h = reg.register_tool(make_desc("echo", pt::CapabilityTag::COMPUTE, tool_echo), "{schema}");
        CHECK(h.has_value(), "T1 register_tool returns a handle");
        pt::ToolArgs args{}; args.json_bytes = "{}";
        auto r = mk_result();
        const auto code = reg.dispatch_by_name("echo", args, r);
        CHECK(code == ErrorCode::None, "T1 dispatch -> None");
        CHECK(r.ok, "T1 result.ok == true");
        CHECK(std::strstr(g_buf, "echo") != nullptr, "T1 result JSON contains echo");
        CHECK(reg.registered_count() == 1u, "T1 registered_count == 1");
    }

    // T2 — lookup miss.
    {
        pt::ToolRegistry reg;
        pt::ToolArgs args{}; args.json_bytes = "{}";
        auto r = mk_result();
        const auto code = reg.dispatch_by_name("nonexistent", args, r);
        CHECK(code == ErrorCode::Unavailable, "T2 unknown tool -> Unavailable");
        CHECK(!r.ok, "T2 result.ok == false");
    }

    // T3 — duplicate name.
    {
        pt::ToolRegistry reg;
        (void)reg.register_tool(make_desc("dup", pt::CapabilityTag::COMPUTE, tool_echo), "{}");
        auto h2 = reg.register_tool(make_desc("dup", pt::CapabilityTag::COMPUTE, tool_echo), "{}");
        CHECK(!h2.has_value(), "T3 duplicate -> error");
        CHECK(!h2.has_value() && h2.error().code == ErrorCode::AlreadyConnected,
              "T3 duplicate -> AlreadyConnected");
    }

    // T4 — schema gate, matching hash.
    {
        pt::ToolRegistry reg;
        EchoCtx ctx{};
        (void)reg.register_tool(
            make_desc("gated", pt::CapabilityTag::COMPUTE, tool_echo, Hash128{7u, 0u}), "{}", &ctx);
        pt::ToolArgs args{}; args.json_bytes = "{}"; args.schema_hash = Hash128{7u, 0u};
        auto r = mk_result();
        const auto code = reg.dispatch_by_name("gated", args, r);
        CHECK(code == ErrorCode::None, "T4 matching hash -> None");
        CHECK(ctx.calls == 1, "T4 tool fn was called");
    }

    // T5 — schema gate, mismatched hash (fn must NOT run).
    {
        pt::ToolRegistry reg;
        EchoCtx ctx{};
        (void)reg.register_tool(
            make_desc("gated", pt::CapabilityTag::COMPUTE, tool_echo, Hash128{7u, 0u}), "{}", &ctx);
        pt::ToolArgs args{}; args.json_bytes = "{}"; args.schema_hash = Hash128{9u, 0u};
        auto r = mk_result();
        const auto code = reg.dispatch_by_name("gated", args, r);
        CHECK(code == ErrorCode::SchemaMismatch, "T5 mismatched hash -> SchemaMismatch");
        CHECK(ctx.calls == 0, "T5 tool fn was NOT called");
    }

    // T6 — registration-order independence.
    {
        pt::ToolRegistry reg;
        (void)reg.register_tool(make_desc("B", pt::CapabilityTag::COMPUTE, tool_echo), "{}");
        (void)reg.register_tool(make_desc("A", pt::CapabilityTag::COMPUTE, tool_fail), "{}");
        pt::ToolArgs args{}; args.json_bytes = "{}";
        auto rA = mk_result(); const auto cA = reg.dispatch_by_name("A", args, rA);
        const bool A_failed = !rA.ok;
        auto rB = mk_result(); const auto cB = reg.dispatch_by_name("B", args, rB);
        const bool B_ok = rB.ok;
        CHECK(cA == ErrorCode::None && A_failed, "T6 A resolves to tool_fail (ok==false)");
        CHECK(cB == ErrorCode::None && B_ok,    "T6 B resolves to tool_echo (ok==true)");
    }

    // T7 — full registry -> ResourceExhausted.
    {
        pt::ToolRegistry reg;
        char nm[16];
        bool all_ok = true;
        for (std::uint32_t i = 0u; i < pt::ToolRegistry::kMaxTools; ++i) {
            std::snprintf(nm, sizeof(nm), "t%u", i);
            if (!reg.register_tool(make_desc(nm, pt::CapabilityTag::COMPUTE, tool_echo), "{}").has_value()) {
                all_ok = false; break;
            }
        }
        CHECK(all_ok, "T7 registering kMaxTools all succeed");
        CHECK(reg.registered_count() == pt::ToolRegistry::kMaxTools, "T7 count == kMaxTools");
        auto over = reg.register_tool(make_desc("overflow", pt::CapabilityTag::COMPUTE, tool_echo), "{}");
        CHECK(!over.has_value() && over.error().code == ErrorCode::ResourceExhausted,
              "T7 one past full -> ResourceExhausted");
    }

    // T8 — iter_descriptors sees all committed tools (captureless callback).
    {
        pt::ToolRegistry reg;
        (void)reg.register_tool(make_desc("i1", pt::CapabilityTag::COMPUTE, tool_echo), "{schemaA}");
        (void)reg.register_tool(make_desc("i2", pt::CapabilityTag::COMPUTE, tool_echo), "{schemaB}");
        (void)reg.register_tool(make_desc("i3", pt::CapabilityTag::COMPUTE, tool_echo), "{schemaC}");
        struct Seen { int n = 0; bool a = false, b = false, c = false; } seen;
        reg.iter_descriptors(&seen, [](void* u, const char* name, const char* schema) noexcept {
            auto* s = static_cast<Seen*>(u);
            s->n++;
            if (std::strcmp(name, "i1") == 0) s->a = true;
            if (std::strcmp(name, "i2") == 0) s->b = true;
            if (std::strcmp(name, "i3") == 0) s->c = true;
            (void)schema;
        });
        CHECK(seen.n == 3 && seen.a && seen.b && seen.c, "T8 iter_descriptors sees i1/i2/i3");
    }

    // T9 — ctx pointer is threaded to the dispatch fn unchanged.
    {
        pt::ToolRegistry reg;
        EchoCtx ctx{};
        (void)reg.register_tool(make_desc("ctxt", pt::CapabilityTag::COMPUTE, tool_echo), "{}", &ctx);
        pt::ToolArgs args{}; args.json_bytes = "{}";
        auto r = mk_result();
        (void)reg.dispatch_by_name("ctxt", args, r);
        CHECK(ctx.calls == 1, "T9 ctx tool called once");
        CHECK(ctx.last_ctx_seen == &ctx, "T9 ctx pointer threaded correctly");
    }

    // T10 — unregister tombstones the tool; re-register claims a fresh slot.
    {
        pt::ToolRegistry reg;
        (void)reg.register_tool(make_desc("temp", pt::CapabilityTag::COMPUTE, tool_echo), "{}");
        CHECK(reg.registered_count() == 1u, "T10 count == 1 after register");
        CHECK(reg.unregister_tool("temp"), "T10 unregister returns true");
        CHECK(reg.registered_count() == 0u, "T10 count == 0 after unregister");
        CHECK(reg.find_by_name("temp") == nullptr, "T10 find_by_name -> nullptr after unregister");
        pt::ToolArgs args{}; args.json_bytes = "{}";
        auto r = mk_result();
        CHECK(reg.dispatch_by_name("temp", args, r) == ErrorCode::Unavailable,
              "T10 dispatch -> Unavailable after unregister");
        CHECK(!reg.unregister_tool("temp"), "T10 second unregister -> false");
        auto h = reg.register_tool(make_desc("temp", pt::CapabilityTag::COMPUTE, tool_echo), "{}");
        CHECK(h.has_value(), "T10 re-register after unregister succeeds");
        CHECK(reg.registered_count() == 1u, "T10 count == 1 after re-register");
    }

    std::printf("\ntools_registry_test: %s (%d failure%s)\n",
                g_fail == 0 ? "PASS" : "FAIL", g_fail, g_fail == 1 ? "" : "s");
    return g_fail == 0 ? 0 : 1;
}
// Made with my soul - Swately <3
