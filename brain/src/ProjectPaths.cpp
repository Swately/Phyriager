// brain/src/ProjectPaths.cpp
// Implementation of the project-root resolution described in ProjectPaths.hpp.
//
// Everything here runs ONCE per accessor (function-local statics) and writes into fixed
// buffers — no heap, no exceptions. Platform split mirrors ipc/ShmRegion.hpp: Win32 first,
// POSIX second, so a future Linux host needs no new branch here.
#include "voyager/ProjectPaths.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <limits.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace phyriad::voyager::paths {
namespace {

// ── small, allocation-free helpers ───────────────────────────────────────────

void copy_into(char* out, std::size_t cap, const char* src) noexcept {
    if (!out || cap == 0u) return;
    if (!src) { out[0] = '\0'; return; }
    std::snprintf(out, cap, "%s", src);
}

// Normalise backslashes to forward slashes and drop any trailing separator.
void normalise(char* p) noexcept {
    if (!p) return;
    for (char* c = p; *c; ++c) if (*c == '\\') *c = '/';
    std::size_t n = std::strlen(p);
    while (n > 1u && p[n - 1u] == '/') p[--n] = '\0';
}

bool is_directory(const char* path) noexcept {
    if (!path || !path[0]) return false;
#if defined(_WIN32)
    const DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0u;
#else
    struct stat st{};
    return ::stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

// Absolute path of the running executable. Returns false if it cannot be determined.
bool executable_path(char* out, std::size_t cap) noexcept {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
#if defined(_WIN32)
    const DWORD n = GetModuleFileNameA(nullptr, out, static_cast<DWORD>(cap));
    if (n == 0u || n >= cap) { out[0] = '\0'; return false; }
#else
    const ssize_t n = ::readlink("/proc/self/exe", out, cap - 1u);
    if (n <= 0) { out[0] = '\0'; return false; }
    out[n] = '\0';
#endif
    normalise(out);
    return out[0] != '\0';
}

// Strip the last '/'-separated component. Returns false when nothing is left to strip.
bool strip_last_component(char* p) noexcept {
    if (!p) return false;
    char* slash = std::strrchr(p, '/');
    if (!slash || slash == p) return false;
    *slash = '\0';
    return true;
}

// The marker that identifies the project root: a directory containing `brain/data`.
// Chosen because it is the very tree the defaults need, so a hit is proof the derived
// paths will resolve — not merely a guess that looked plausible.
bool has_marker(const char* candidate) noexcept {
    char probe[kMaxPath];
    std::snprintf(probe, sizeof(probe), "%s/brain/data", candidate ? candidate : "");
    return is_directory(probe);
}

struct Resolved {
    char path[kMaxPath]{};
    bool found{false};
};

Resolved resolve_root() noexcept {
    Resolved r{};

    // 1. Explicit override always wins.
    if (const char* env = std::getenv("PHYRIAGER_ROOT"); env && env[0]) {
        copy_into(r.path, sizeof(r.path), env);
        normalise(r.path);
        r.found = true;
        return r;
    }

    // 2. Walk up from the executable looking for the marker.
    char cur[kMaxPath];
    if (executable_path(cur, sizeof(cur))) {
        strip_last_component(cur);                 // exe -> its directory
        for (int i = 0; i < kMaxWalkUp; ++i) {
            if (has_marker(cur)) {
                copy_into(r.path, sizeof(r.path), cur);
                r.found = true;
                return r;
            }
            if (!strip_last_component(cur)) break; // hit the drive/filesystem root
        }
    }

    // 3. Declared fallback: the CWD, with found=false so callers can say so out loud.
#if defined(_WIN32)
    if (GetCurrentDirectoryA(static_cast<DWORD>(sizeof(r.path)), r.path) == 0u) r.path[0] = '\0';
#else
    if (!::getcwd(r.path, sizeof(r.path))) r.path[0] = '\0';
#endif
    if (!r.path[0]) copy_into(r.path, sizeof(r.path), ".");
    normalise(r.path);
    r.found = false;
    return r;
}

const Resolved& resolved() noexcept {
    static const Resolved r = resolve_root();   // computed once, thread-safe init
    return r;
}

// Return the env override when set and non-empty, else <root>/<fallback_rel>.
const char* dir_from(char* cache, std::size_t cap, const char* env_name,
                     const char* fallback_rel) noexcept {
    if (cache[0]) return cache;                 // already resolved
    if (const char* env = std::getenv(env_name); env && env[0]) {
        copy_into(cache, cap, env);
    } else {
        std::snprintf(cache, cap, "%s/%s", root(), fallback_rel);
    }
    normalise(cache);
    return cache;
}

}  // namespace

// ── public API ───────────────────────────────────────────────────────────────

const char* root() noexcept { return resolved().path; }
bool root_resolved() noexcept { return resolved().found; }

const char* join(char* out, std::size_t cap, const char* relative) noexcept {
    if (!out || cap == 0u) return out;
    std::snprintf(out, cap, "%s/%s", root(), relative ? relative : "");
    return out;
}

const char* data_dir() noexcept {
    static char c[kMaxPath]{};
    return dir_from(c, sizeof(c), "PHYRIAGER_DATA_DIR", "brain/data");
}

const char* state_dir() noexcept {
    static char c[kMaxPath]{};
    return dir_from(c, sizeof(c), "PHYRIAGER_STATE_DIR", "state");
}

const char* telemetry_dir() noexcept {
    static char c[kMaxPath]{};
    return dir_from(c, sizeof(c), "PHYRIAGER_TELEMETRY_DIR", "telemetry");
}

const char* fixtures_dir() noexcept {
    static char c[kMaxPath]{};
    return dir_from(c, sizeof(c), "PHYRIAGER_FIXTURES_DIR", "brain/tests/fixtures");
}

namespace {
// Rotating buffer pool backing temp_data_file/temp_fixture. Fixed storage, no heap.
char* next_temp_slot() noexcept {
    static char pool[kTempSlots][kMaxPath]{};
    static int  cursor = 0;
    char* slot = pool[cursor];
    cursor = (cursor + 1) % kTempSlots;
    return slot;
}
}  // namespace

const char* temp_data_file(const char* stem) noexcept {
    char* slot = next_temp_slot();
    return data_file(slot, kMaxPath, stem);
}

const char* temp_fixture(const char* relative) noexcept {
    char* slot = next_temp_slot();
    std::snprintf(slot, kMaxPath, "%s/%s", fixtures_dir(), relative ? relative : "");
    return slot;
}

const char* data_file(char* out, std::size_t cap, const char* stem) noexcept {
    if (!out || cap == 0u) return out;
    std::snprintf(out, cap, "%s/%s_%s.json", data_dir(), stem ? stem : "", kDataVersion);
    return out;
}

}  // namespace phyriad::voyager::paths

// Made with my soul - Swately <3
