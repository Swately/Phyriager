// brain/include/voyager/ChatGate.hpp
// The TRUST gate for addressed chat (ABI v6, 2026-08-08).
//
// Two independent questions, deliberately answered in two different places:
//   "is this for me?"  — answered in the MOD, by the activation token (@Phyriager). Text that
//                        fails it never crosses into this process at all, so ambient chat is
//                        neither an injection surface nor an LLM cost.
//   "may I obey it?"   — answered HERE, against an operator-editable whitelist, keyed on the
//                        sender the CHAT PACKET reported. Never on anything inside the message.
//
// The two are not the same question and must not share a mechanism: the activation token is
// public (anyone can type it), so it addresses, it does not authorise.
//
// HONEST LIMIT (operator-stated 2026-08-08): the target server is not premium, so a nick is
// takeable while its owner is offline. This whitelist therefore bounds NUISANCE — it is not an
// identity proof. That is exactly why the trust ladder tops out below anything irreversible:
// a spoofed name must not be able to reach an act that cannot be undone.
#pragma once
#include <cstdint>
#include <cstdio>

namespace phyriad::voyager {

// Trust ladder. Deliberately short — every rung must be defensible on a server where a name is
// takeable, so nothing here reaches destruction, item transfer, or command execution.
enum class ChatTrust : std::uint8_t {
    None    = 0u,   // not on the list: heard, logged, never obeyed
    Talk    = 1u,   // may be answered in public chat
    Request = 2u,   // may additionally enqueue a prompt goal (marked source="player")
    Owner   = 3u,   // the operator's own nick: everything the chat seat can do at all
};

struct ChatEntry {
    char      name[20] = {};
    ChatTrust trust    = ChatTrust::None;
};

class ChatGate {
public:
    static constexpr int kMaxEntries = 16;

    // `state_dir` holds chat_whitelist.json. A missing file is not an error: it means NOBODY is
    // trusted yet, which is the correct default for a gate — an absent allow-list that silently
    // allowed everything would be the worst possible failure mode.
    void init(const char* state_dir) noexcept;

    // Re-read when the file's mtime moves. Called on the slow cadence; a stale allow-list is a
    // security defect, and the operator must be able to revoke a nick without a brain restart.
    void reload_if_changed() noexcept;

    // Trust for a sender name, case-insensitive. Unknown → None.
    [[nodiscard]] ChatTrust trust_of(const char* sender) const noexcept;

    [[nodiscard]] int  count()   const noexcept { return n_; }
    [[nodiscard]] bool loaded()  const noexcept { return loaded_; }

    // Append one ACCEPTED (or rejected, with trust=None) addressed message to chat_inbox.jsonl —
    // the surface the player-seat LLM polls. Rejected lines are recorded too: an incident that
    // was never written down cannot be read afterwards, and the volume is bounded by the
    // activation token upstream.
    void record(std::uint64_t tick, const char* sender, ChatTrust trust, const char* text) noexcept;

    [[nodiscard]] std::uint32_t next_id() noexcept { return ++seq_; }

private:
    char        wl_path_[512]    = {};
    char        inbox_path_[512] = {};
    ChatEntry   e_[kMaxEntries]{};
    int         n_        = 0;
    bool        loaded_   = false;
    long long   mtime_    = -1;
    std::uint32_t seq_    = 0u;
};

} // namespace phyriad::voyager

// signature: ChatGate.hpp — who the agent obeys in chat. Made with my soul - Swately <3
