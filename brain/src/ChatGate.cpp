// brain/src/ChatGate.cpp — the trust gate for addressed chat (ABI v6).
// Stdlib-only, no heap after init (D-2): fixed arrays, bounded parse, bounded write.
#include "voyager/ChatGate.hpp"

#include <cstring>
#include <cstdlib>
#include <ctime>
#include <sys/stat.h>

namespace phyriad::voyager {
namespace {

bool ieq(const char* a, const char* b) noexcept {
    if (!a || !b) return false;
    for (;; ++a, ++b) {
        const char ca = (*a >= 'A' && *a <= 'Z') ? static_cast<char>(*a + 32) : *a;
        const char cb = (*b >= 'A' && *b <= 'Z') ? static_cast<char>(*b + 32) : *b;
        if (ca != cb) return false;
        if (ca == '\0') return true;
    }
}

ChatTrust trust_from(const char* s) noexcept {
    if (!s) return ChatTrust::None;
    if (ieq(s, "owner"))   return ChatTrust::Owner;
    if (ieq(s, "request")) return ChatTrust::Request;
    if (ieq(s, "talk"))    return ChatTrust::Talk;
    return ChatTrust::None;   // an unrecognised word is NOT a licence — fail closed
}

const char* trust_name(ChatTrust t) noexcept {
    switch (t) {
        case ChatTrust::Owner:   return "owner";
        case ChatTrust::Request: return "request";
        case ChatTrust::Talk:    return "talk";
        default:                 return "none";
    }
}

// Copy a JSON string value for `key` out of `line`. Bounded; returns false if absent.
bool json_str_of(const char* line, const char* key, char* dst, std::size_t cap) noexcept {
    if (!line || !key || !dst || cap == 0) return false;
    char pat[48];
    std::snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = std::strstr(line, pat);
    if (!p) return false;
    p = std::strchr(p + std::strlen(pat), ':');
    if (!p) return false;
    ++p;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != '"') return false;
    ++p;
    std::size_t i = 0;
    while (*p && *p != '"' && i + 1 < cap) {
        if (*p == '\\' && p[1]) ++p;          // keep it simple: skip the escape marker
        dst[i++] = *p++;
    }
    dst[i] = '\0';
    return true;
}

// Escape a value into a JSON string body (bounded). Control bytes are DROPPED — a newline in a
// chat line would otherwise forge a second JSONL record downstream.
void json_esc(char* dst, std::size_t cap, const char* src) noexcept {
    std::size_t o = 0;
    if (cap == 0) return;
    for (const char* p = src; p && *p && o + 2 < cap; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c == '"' || c == '\\') { dst[o++] = '\\'; dst[o++] = static_cast<char>(c); }
        else if (c >= 0x20)        { dst[o++] = static_cast<char>(c); }
        // else: dropped (newline, CR, NUL-adjacent control bytes)
    }
    dst[o] = '\0';
}

} // namespace

void ChatGate::init(const char* state_dir) noexcept {
    const char* sd = (state_dir && state_dir[0]) ? state_dir : "state";
    std::snprintf(wl_path_,    sizeof(wl_path_),    "%s/chat_whitelist.json", sd);
    std::snprintf(inbox_path_, sizeof(inbox_path_), "%s/chat_inbox.jsonl",    sd);
    mtime_ = -1;
    reload_if_changed();
    if (!loaded_) {
        std::fprintf(stderr,
            "[chatgate] no whitelist at %s — NOBODY is trusted in chat. Addressed lines will be "
            "heard and logged, never obeyed. Create the file to grant trust.\n", wl_path_);
    }
}

void ChatGate::reload_if_changed() noexcept {
    struct stat st{};
    if (::stat(wl_path_, &st) != 0) {
        if (loaded_) {
            std::fprintf(stderr, "[chatgate] whitelist vanished (%s) — trust revoked for everyone\n",
                         wl_path_);
        }
        n_ = 0; loaded_ = false; mtime_ = -1;
        return;
    }
    const long long mt = static_cast<long long>(st.st_mtime);
    if (loaded_ && mt == mtime_) return;

    std::FILE* f = std::fopen(wl_path_, "rb");
    if (!f) return;
    static char buf[8192];
    const std::size_t got = std::fread(buf, 1, sizeof(buf) - 1u, f);
    std::fclose(f);
    buf[got] = '\0';

    // Parse a flat array of {"name":..,"trust":..}. Deliberately a dumb scan and not a JSON
    // library: the file is ours, tiny, and a parser is one more thing that can be surprised.
    int n = 0;
    const char* p = buf;
    while (n < kMaxEntries) {
        const char* obj = std::strstr(p, "\"name\"");
        if (!obj) break;
        char nm[20] = {}, tr[16] = {};
        if (!json_str_of(obj, "name", nm, sizeof(nm))) break;
        (void)json_str_of(obj, "trust", tr, sizeof(tr));
        if (nm[0]) {
            std::snprintf(e_[n].name, sizeof(e_[n].name), "%s", nm);
            e_[n].trust = trust_from(tr);
            ++n;
        }
        p = obj + 6;
    }
    n_ = n;
    loaded_ = true;
    mtime_ = mt;
    std::fprintf(stderr, "[chatgate] whitelist loaded: %d entr%s from %s\n",
                 n_, n_ == 1 ? "y" : "ies", wl_path_);
    for (int i = 0; i < n_; ++i)
        std::fprintf(stderr, "[chatgate]   %s = %s\n", e_[i].name, trust_name(e_[i].trust));
}

ChatTrust ChatGate::trust_of(const char* sender) const noexcept {
    if (!sender || !sender[0]) return ChatTrust::None;
    for (int i = 0; i < n_; ++i)
        if (ieq(e_[i].name, sender)) return e_[i].trust;
    return ChatTrust::None;
}

void ChatGate::record(std::uint64_t tick, const char* sender, ChatTrust trust,
                      const char* text) noexcept {
    std::FILE* f = std::fopen(inbox_path_, "ab");
    if (!f) return;   // an unwritable state dir must never take the agent down with it
    static char esc_who[64], esc_txt[512];
    json_esc(esc_who, sizeof(esc_who), sender ? sender : "?");
    json_esc(esc_txt, sizeof(esc_txt), text ? text : "");
    std::fprintf(f,
        "{\"id\":%u,\"tick\":%llu,\"who\":\"%s\",\"trust\":\"%s\",\"text\":\"%s\"}\n",
        seq_, static_cast<unsigned long long>(tick), esc_who, trust_name(trust), esc_txt);
    std::fclose(f);
}

} // namespace phyriad::voyager

// signature: ChatGate.cpp — who the agent obeys in chat. Made with my soul - Swately <3
