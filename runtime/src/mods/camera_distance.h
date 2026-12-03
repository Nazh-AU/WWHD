// (this fork) Camera distance mod: the normal follow camera (and the right-stick camera on foot) aims 1.0x to 2.0x as
// far from Link. Only the distances the game reads from its camera style table are scaled, for the length of one
// call of the camera function: the game's own easing and its collision check (dCamera_c::bumpCheck, which runs
// after the camera function) work with the longer distance, so the camera still comes in front of walls.
// Z-targeting, talking, first person, aiming, the boat, the hookshot, cutscenes and fixed cameras keep their own.
// 1.0x (or the mod off) changes nothing. A distance never grows past the maximum (default 1500): the big-room styles
// (already 1250 to 1500) stay as they are.
#pragma once

#include <algorithm>
#include <cstdint>

namespace mods {
namespace camera_distance {
constexpr float kMinFactor = 1.0f, kMaxFactor = 2.0f;
constexpr float kMinCap = 800.0f, kMaxCap = 3000.0f, kDefaultCap = 1500.0f;
enum Engine : uint32_t { kEngineFollow = 1, kEngineManual = 10 };

inline float clamp_factor(float f) { return f == f ? std::clamp(f, kMinFactor, kMaxFactor) : kMinFactor; }
inline float clamp_cap(float c) { return c == c ? std::clamp(c, kMinCap, kMaxCap) : kDefaultCap; }
// one distance of the style table: `v` the game's, `k` the factor, `cap` the maximum. Values that are not
// distances (the table's -100000 / -10000 "unused") stay; a distance already past the cap stays as it is.
inline float scaled(float v, float k, float cap) {
    if (!(v > 0.0f && v < 10000.0f) || k <= 1.0f) return v;
    return std::max(v, std::min(v * k, cap));
}
}  // namespace camera_distance

// Around one followCamera / manualCamera call (true60.cpp, camera.cpp): the style row's distances scaled, the exact
// words put back when it ends.
class CameraDistanceScope {
public:
    CameraDistanceScope(uint32_t style, camera_distance::Engine engine, bool in_ship);
    ~CameraDistanceScope();
    CameraDistanceScope(const CameraDistanceScope&) = delete;
    CameraDistanceScope& operator=(const CameraDistanceScope&) = delete;

private:
    uint32_t addr_[3] = {}, word_[3] = {};
    int n_ = 0;
};
}  // namespace mods
