// (this fork) Camera distance mod (camera_distance.h). The camera style table (1004487C, 145 rows of 0x84 bytes:
// a 4-letter name, the engine, then 31 floats) as the game reads it in dCamera_c::followCamera (025028B8) and
// dCamera_c::manualCamera (0250FDC8), both called with the style in r4:
//   follow (engine 1, FN01 to FN43, FP01, FP38, LE01, LW01, FN81, FN82): +0x30 the distance while moving, +0x34 the
//     distance at rest (FN01: 480 / 280);
//   manual (engine 10, the right-stick camera, MM01 to MM23, MM81 to MM83): +0x30, +0x34, +0x38 its distances
//     (MM01: 250 / 150 / 700). The boat's free look (MM07) keeps its own: not while Link is in the boat.
// The words are scaled before the call and the exact words put back after it, so nothing else ever reads a changed
// table. WWHD_CAMERA_DISTANCE_LOG=1 logs every style change (otherwise the first 20 of a session).
#include "camera_distance.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "guest_addr.h"
#include "mods.h"
#include "runtime.h"

namespace mods {
namespace {
using namespace camera_distance;
constexpr uint32_t kStyleSize = 0x84, kStyleCount = 145, kStyleEngine = 4;
constexpr uint32_t kFollow[2] = {0x30, 0x34};
constexpr uint32_t kManual[3] = {0x30, 0x34, 0x38};
const uint32_t kStyles = GD(0x1004487C);

void log_style(uint32_t style, uint32_t row, Engine engine, const float* before, const float* after, int n) {
    static uint32_t last = ~0u;
    static int logged = 0;
    static const bool all = std::getenv("WWHD_CAMERA_DISTANCE_LOG") != nullptr;
    if (style == last) return;
    last = style;
    if (!all && logged++ >= 20) return;
    char name[5] = {};
    for (int i = 0; i < 4; i++) {
        const char ch = char(ld8(row + i));
        name[i] = ch >= 32 && ch < 127 ? ch : '?';
    }
    char text[96] = {};
    int at = 0;
    for (int i = 0; i < n && at < int(sizeof text); i++)
        at += std::snprintf(text + at, sizeof text - at, "%s%.0f -> %.0f", i ? ", " : "", before[i], after[i]);
    LOG("[camera-distance] style %u %s (%s): %s", style, name, engine == kEngineFollow ? "follow" : "manual", n ? text : "unchanged");
}
}  // namespace

CameraDistanceScope::CameraDistanceScope(uint32_t style, Engine engine, bool in_ship) {
    if (!camera_distance_on() || style >= kStyleCount) return;
    const float k = camera_distance_factor();
    if (k <= kMinFactor) return;
    if (engine == kEngineManual && in_ship) return;
    const uint32_t row = kStyles + style * kStyleSize;
    if (ld32(row + kStyleEngine) != engine) return;
    const float cap = camera_distance_max();
    const uint32_t* offs = engine == kEngineFollow ? kFollow : kManual;
    const int count = engine == kEngineFollow ? 2 : 3;
    float before[3] = {}, after[3] = {};
    int logged = 0;
    for (int i = 0; i < count; i++) {
        const uint32_t a = row + offs[i], w = ld32(a);
        const float v = u32_as_f32(w), s = scaled(v, k, cap);
        if (s == v) continue;
        addr_[n_] = a, word_[n_] = w, n_++;
        st32(a, f32_as_u32(s));
        before[logged] = v, after[logged] = s, logged++;
    }
    log_style(style, row, engine, before, after, logged);
}

CameraDistanceScope::~CameraDistanceScope() {
    while (n_ > 0) {
        n_--;
        st32(addr_[n_], word_[n_]);  // the exact words back
    }
}
}  // namespace mods
