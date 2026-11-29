// (local, diagnostic) late_read_diag.h: guest data rewritten between a command's queuing and its execution.
#include "late_read_diag.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "Cafe/HW/Latte/ISA/RegDefines.h"  // mmSQ_VTX_ATTRIBUTE_BLOCK_START
#include "gx2_cmd.h"
#include "runtime.h"

namespace gx2 {
void emit_late_check(const uint32_t* payload, uint32_t n);  // gx2_core.cpp: OP_LATE_CHECK in the queue, in order

namespace {
enum Kind : uint32_t { kList, kVertex, kIndex, kListVertex, kListIndex, kKinds };
const char* const kKindNames[kKinds] = {"display list", "vertex buffer", "index range",
                                        "vertex buffer in a display list", "index range in a display list"};
constexpr uint64_t kEvery = 30;            // one pass in 30 sampled
constexpr uint32_t kMaxHash = 256u << 10;  // bytes hashed of one buffer at most

std::atomic<uint64_t> g_pass{0};
std::atomic<bool> g_sampled{false};
std::thread::id g_main;

// who recorded each display list, and in which pass (game threads, a mutex: a few dozen lists a pass)
struct Recorded {
    bool byMain = false;
    uint64_t pass = 0;
};
std::mutex g_rec_mu;
std::unordered_map<uint32_t, Recorded> g_recorded;

// the direct draws' bound vertex buffers (per game thread) and the buffers checked this pass
struct Attrib {
    uint32_t addr = 0, size = 0;
};
thread_local Attrib t_attrib[16];
thread_local uint64_t t_checked_pass = ~0ull;
thread_local std::vector<uint32_t> t_checked;

// counts (checks and differences per kind; the render thread's and the game threads' sides)
std::atomic<uint64_t> s_checks[kKinds], s_diffs[kKinds];
std::atomic<uint32_t> s_lines{0};
std::mutex g_up_mu;
struct Upload {
    uint32_t count = 0, w = 0, h = 0, format = 0;
};
std::unordered_map<uint32_t, Upload> g_uploads;  // texture address -> uploads since the last report

bool readable(uint32_t addr, uint32_t size) {
    const uint64_t end = uint64_t(addr) + size;
    auto in = [&](uint64_t lo, uint64_t hi) { return addr >= lo && end <= hi; };
    return size && (in(mem::kMem2Start, mem::kMem2End) || in(mem::kMem1, uint64_t(mem::kMem1) + mem::kMem1Size) ||
                    in(mem::kRuntimeStart, mem::kRuntimeEnd));
}
uint64_t hash_bytes(uint32_t addr, uint32_t size) {
    const uint8_t* p = (const uint8_t*)mem::ptr(addr);
    uint64_t h = 0x9E3779B97F4A7C15ull ^ size;
    uint32_t i = 0;
    for (; i + 8 <= size; i += 8) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        h = (h ^ w) * 0x100000001B3ull;
        h ^= h >> 29;
    }
    for (; i < size; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}
void queue_check(Kind kind, uint32_t addr, uint32_t size) {
    size = std::min(size, kMaxHash);
    if (!readable(addr, size)) return;
    const uint64_t h = hash_bytes(addr, size), pass = g_pass.load(std::memory_order_relaxed);
    const uint32_t payload[6] = {kind, addr, size, uint32_t(h), uint32_t(h >> 32), uint32_t(pass)};
    emit_late_check(payload, 6);
}
}  // namespace

// WWHD_LATE_READ_DIAG: 1 one pass in kEvery checked, 2 every pass, 3 every pass and the vertex and index data of the
// draws inside each called display list too
int level() {
    static const int v = [] {
        const char* e = getenv("WWHD_LATE_READ_DIAG");
        const int l = e ? std::clamp(atoi(e), 0, 3) : 0;
        if (l) LOG("[latediag] on: display lists, direct draws' vertex and index data%s checked on %s, changed textures "
                   "counted (WWHD_LATE_READ_DIAG=%d)", l == 3 ? ", the vertex and index data inside display lists" : "",
                   l >= 2 ? "every pass" : "one pass in 30", l);
        return l;
    }();
    return v;
}

// (level 3) the vertex buffers and index ranges the draws of a display list use, from its command words (WWHD's own
// encoding: a header, op | payload words << 8, then the payload), nested calls followed; the slots start as the game
// has them bound at the call (late_diag_call), each distinct buffer once per call. Not seen: slots restored by
// GX2SetContextState.
struct ListData {
    uint32_t attrib[16][2] = {};  // the vertex buffer slots: address, size - 1
    std::vector<std::pair<uint32_t, uint32_t>> buffers, indices;
};
constexpr uint32_t kAttribBase = mmSQ_VTX_ATTRIBUTE_BLOCK_START, kAttribEnd = kAttribBase + 16 * 7;
void attrib_reg(ListData& d, uint32_t reg, uint32_t value) {
    if (reg < kAttribBase || reg >= kAttribEnd) return;
    const uint32_t slot = (reg - kAttribBase) / 7, word = (reg - kAttribBase) % 7;
    if (word < 2) d.attrib[slot][word] = value;
}
void add_once(std::vector<std::pair<uint32_t, uint32_t>>& v, uint32_t addr, uint32_t size) {
    for (auto& [a, s] : v)
        if (a == addr) {
            s = std::max(s, size);
            return;
        }
    if (v.size() < 256) v.push_back({addr, size});
}
void parse_list(uint32_t addr, uint32_t size, ListData& d, int depth) {
    if (depth > 4 || !readable(addr, size)) return;
    const uint32_t* w = (const uint32_t*)mem::ptr(addr);
    const uint32_t count = size / 4;
    for (uint32_t i = 0; i < count;) {
        const uint32_t hdr = w[i], op = hdr & 0xFF, n = hdr >> 8;
        if (op >= OP_COUNT || i + 1 + n > count) return;  // (not our encoding past here)
        const uint32_t* p = w + i + 1;
        if (op == OP_SET_REGS && n >= 2)
            for (uint32_t k = 1; k < n; k++) attrib_reg(d, p[0] + k - 1, p[k]);
        else if (op == OP_SET_REG_PAIRS)
            for (uint32_t k = 0; k + 1 < n; k += 2) attrib_reg(d, p[k], p[k + 1]);
        else if (op == OP_DRAW || op == OP_DRAW_INDEXED) {
            for (const auto& a : d.attrib)
                if (a[0]) add_once(d.buffers, a[0], a[1] + 1);
            if (op == OP_DRAW_INDEXED && n >= 4 && p[3])
                add_once(d.indices, p[3], p[1] * ((p[2] == 1 || p[2] == 9) ? 4u : 2u));
        } else if (op == OP_CALL && n >= 2)
            parse_list(p[0], p[1], d, depth + 1);
        i += 1 + n;
    }
}
bool late_diag_on() { return level() != 0; }

void late_diag_pass() {
    if (!late_diag_on()) return;
    g_main = std::this_thread::get_id();
    const uint64_t pass = g_pass.fetch_add(1, std::memory_order_relaxed) + 1;
    g_sampled.store(level() >= 2 || pass % kEvery == 0, std::memory_order_relaxed);
    if (pass % 600 != 0) return;
    char line[768];
    int len = snprintf(line, sizeof line, "[latediag] over 600 passes (%u checked):", level() >= 2 ? 600u : 20u);
    for (uint32_t k = 0; k < kKinds; k++)
        len += snprintf(line + len, sizeof line - size_t(len), " %s %llu checked, %llu changed;", kKindNames[k],
                        (unsigned long long)s_checks[k].exchange(0), (unsigned long long)s_diffs[k].exchange(0));
    std::vector<std::pair<uint32_t, uint32_t>> top;  // (uploads, address)
    uint64_t uploads = 0;
    std::unordered_map<uint32_t, Upload> up;
    {
        std::lock_guard<std::mutex> lk(g_up_mu);
        up.swap(g_uploads);
    }
    for (const auto& [a, u] : up) {
        top.push_back({u.count, a});
        uploads += u.count;
    }
    std::sort(top.rbegin(), top.rend());
    len += snprintf(line + len, sizeof line - size_t(len), " changed textures uploaded %llu times (%zu textures)",
                    (unsigned long long)uploads, up.size());
    for (size_t i = 0; i < top.size() && i < 5 && len < int(sizeof line) - 64; i++) {
        const Upload& u = up[top[i].second];
        len += snprintf(line + len, sizeof line - size_t(len), "%s %08X %ux%u f%X x%u", i ? "," : ":", top[i].second, u.w,
                        u.h, u.format, u.count);
    }
    LOG("%s", line);
}

void late_diag_recording(uint32_t start) {
    if (!late_diag_on() || !start) return;
    std::lock_guard<std::mutex> lk(g_rec_mu);
    g_recorded[start] = {std::this_thread::get_id() == g_main, g_pass.load(std::memory_order_relaxed)};
}

void late_diag_call(uint32_t list, uint32_t size) {
    if (!late_diag_on() || !g_sampled.load(std::memory_order_relaxed)) return;
    queue_check(kList, list, size);
    if (level() < 3) return;
    // the slots as the game has them bound now (this thread's GX2SetAttribBuffer outside recordings, and what earlier
    // calls left bound), the list's own register writes on top; what the list leaves bound stays bound after it
    ListData d;
    for (int i = 0; i < 16; i++)
        if (t_attrib[i].addr) {
            d.attrib[i][0] = t_attrib[i].addr;
            d.attrib[i][1] = t_attrib[i].size ? t_attrib[i].size - 1 : 0;
        }
    parse_list(list, size, d, 0);
    for (int i = 0; i < 16; i++) t_attrib[i] = {d.attrib[i][0], d.attrib[i][0] ? d.attrib[i][1] + 1 : 0};
    for (const auto& [a, s] : d.buffers) queue_check(kListVertex, a, s);
    for (const auto& [a, s] : d.indices) queue_check(kListIndex, a, s);
}

void late_diag_attrib(uint32_t index, uint32_t addr, uint32_t size) {
    if (!late_diag_on() || index >= 16) return;
    t_attrib[index] = {addr, size};
}

void late_diag_draw(bool indexed, uint32_t count, uint32_t indexType, uint32_t indexAddr) {
    if (!late_diag_on() || !g_sampled.load(std::memory_order_relaxed)) return;
    const uint64_t pass = g_pass.load(std::memory_order_relaxed);
    if (t_checked_pass != pass) {
        t_checked_pass = pass;
        t_checked.clear();
    }
    for (const Attrib& a : t_attrib) {
        if (!a.addr || std::find(t_checked.begin(), t_checked.end(), a.addr) != t_checked.end()) continue;
        t_checked.push_back(a.addr);  // (each buffer once a pass: its first draw)
        queue_check(kVertex, a.addr, a.size);
    }
    if (indexed && indexAddr) {
        const uint32_t bytes = count * ((indexType == 1 || indexType == 9) ? 4u : 2u);  // GX2 U32 types: 4 bytes
        queue_check(kIndex, indexAddr, bytes);
    }
}

void late_diag_check(const uint32_t* p, uint32_t n) {
    if (n < 6 || p[0] >= kKinds) return;
    const Kind kind = Kind(p[0]);
    const uint32_t addr = p[1], size = p[2];
    s_checks[kind].fetch_add(1, std::memory_order_relaxed);
    if (hash_bytes(addr, size) == (uint64_t(p[4]) << 32 | p[3])) return;
    s_diffs[kind].fetch_add(1, std::memory_order_relaxed);
    if (s_lines.fetch_add(1, std::memory_order_relaxed) >= 40) return;
    char who[96] = "";
    if (kind == kList) {
        std::lock_guard<std::mutex> lk(g_rec_mu);
        auto it = g_recorded.find(addr);
        if (it != g_recorded.end())
            snprintf(who, sizeof who, "; last recorded by %s in pass %llu", it->second.byMain ? "the main thread" : "another thread",
                     (unsigned long long)it->second.pass);
    }
    LOG("[latediag] %s %08X (0x%X bytes hashed) changed between its queuing (pass %u, low bits) and its execution "
        "(pass %llu)%s", kKindNames[kind], addr, size, p[5], (unsigned long long)g_pass.load(std::memory_order_relaxed), who);
}

void late_diag_upload(uint32_t addr, uint32_t w, uint32_t h, uint32_t format) {
    if (!late_diag_on()) return;
    std::lock_guard<std::mutex> lk(g_up_mu);
    Upload& u = g_uploads[addr];
    u.count++;
    u.w = w;
    u.h = h;
    u.format = format;
}
}  // namespace gx2
