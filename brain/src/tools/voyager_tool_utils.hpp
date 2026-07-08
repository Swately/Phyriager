// apps/voyager_agent/src/tools/voyager_tool_utils.hpp
// Internal JSON helpers shared by all voyager tool implementations.
//
// NOT part of the public voyager API — lives in src/tools/ and is never
// installed.  Minimal JSON field extractor (args parsing) + JSON string
// escaper (result building).  Mirrors the pattern in
// apps/master_holon/src/tools/tool_utils.hpp but scoped to the voyager
// namespace and stripped of the subprocess machinery (not needed here).
#pragma once

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace phyriad::voyager::tools::detail {

// ── JSON field extractor ───────────────────────────────────────────────────────

// Returns pointer to first char after the colon for `key`, or nullptr.
inline const char* json_find_key(const char* json, const char* key) noexcept {
    if (!json || !key) return nullptr;
    char search[80];
    std::snprintf(search, sizeof(search), "\"%s\"", key);
    const char* p = std::strstr(json, search);
    if (!p) return nullptr;
    p += std::strlen(search);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
    if (*p != ':') return nullptr;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
    return p;
}

// Extract a JSON string value for key into out[0..out_cap-1] (NUL-terminated).
inline bool json_str(const char* json, const char* key,
                     char* out, std::size_t out_cap) noexcept {
    const char* p = json_find_key(json, key);
    if (!p || *p != '"') return false;
    ++p;
    std::size_t i = 0;
    while (*p && *p != '"') {
        if (*p == '\\') {
            ++p;
            if (!*p) break;
            char c = '?';
            switch (*p) {
                case '"':  c = '"';  break;
                case '\\': c = '\\'; break;
                case '/':  c = '/';  break;
                case 'n':  c = '\n'; break;
                case 'r':  c = '\r'; break;
                case 't':  c = '\t'; break;
                default:   c = *p;  break;
            }
            if (i < out_cap - 1u) out[i++] = c;
        } else {
            if (i < out_cap - 1u) out[i++] = *p;
        }
        ++p;
    }
    if (out_cap > 0) out[i < out_cap ? i : out_cap - 1u] = '\0';
    return true;
}

// Extract a JSON integer value for key.
inline bool json_int(const char* json, const char* key, int* out_val) noexcept {
    const char* p = json_find_key(json, key);
    if (!p) return false;
    if (*p != '-' && (*p < '0' || *p > '9')) return false;
    char* end = nullptr;
    long v = std::strtol(p, &end, 10);
    if (end == p) return false;
    *out_val = static_cast<int>(v);
    return true;
}

// Extract a JSON float value for key.
inline bool json_float(const char* json, const char* key, float* out_val) noexcept {
    const char* p = json_find_key(json, key);
    if (!p) return false;
    if (*p != '-' && (*p < '0' || *p > '9')) return false;
    char* end = nullptr;
    double v = std::strtod(p, &end);
    if (end == p) return false;
    *out_val = static_cast<float>(v);
    return true;
}

// Extract a JSON boolean value for key.
inline bool json_bool(const char* json, const char* key, bool* out_val) noexcept {
    const char* p = json_find_key(json, key);
    if (!p) return false;
    if (std::strncmp(p, "true",  4) == 0) { *out_val = true;  return true; }
    if (std::strncmp(p, "false", 5) == 0) { *out_val = false; return true; }
    return false;
}

// Escape a string for JSON output. Returns bytes written (excl. NUL).
inline std::size_t json_escape(const char* src, char* dst,
                                std::size_t dst_cap) noexcept {
    if (!dst || dst_cap == 0) return 0;
    std::size_t i = 0;
    while (*src && i + 3 < dst_cap) {
        unsigned char c = static_cast<unsigned char>(*src++);
        if      (c == '"')  { dst[i++] = '\\'; dst[i++] = '"';  }
        else if (c == '\\') { dst[i++] = '\\'; dst[i++] = '\\'; }
        else if (c == '\n') { dst[i++] = '\\'; dst[i++] = 'n';  }
        else if (c == '\r') { dst[i++] = '\\'; dst[i++] = 'r';  }
        else if (c == '\t') { dst[i++] = '\\'; dst[i++] = 't';  }
        else if (c < 0x20u) {
            if (i + 7 < dst_cap) {
                dst[i++] = '\\'; dst[i++] = 'u';
                dst[i++] = '0';  dst[i++] = '0';
                dst[i++] = static_cast<char>('0' + ((c >> 4) & 0xF));
                dst[i++] = static_cast<char>("0123456789abcdef"[c & 0xF]);
            }
        } else {
            dst[i++] = static_cast<char>(c);
        }
    }
    dst[i] = '\0';
    return i;
}

} // namespace phyriad::voyager::tools::detail

// Pull helpers into the impl namespace for tool .cpp files.
namespace phyriad::voyager::tools {
    using detail::json_find_key;
    using detail::json_str;
    using detail::json_int;
    using detail::json_float;
    using detail::json_bool;
    using detail::json_escape;
} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
