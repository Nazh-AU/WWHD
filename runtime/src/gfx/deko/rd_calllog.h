// (this fork) The repeat-draw call log, part of the fast path's check mode (WWHD_DK_REPEAT_DRAW=2, draw.cpp; also
// WWHD_DK_RD_CALLLOG=1 with =1, =3 or =4 to list a repeat's own calls): the deko3d command-buffer calls of the
// renderer, wrapped (included at the end of dk.h). Off (the default), each wrapper only tests g_on and makes the call.
// On, every wrapped call updates the last arguments seen per call and key; while a window is open (check mode: a draw
// that would repeat, run through the full path; otherwise a repeated draw) each call is counted by name, with whether
// its arguments differ from the last ones seen (a real state change), and listed in the repeat-draw report. In check
// mode a call a repeat would not make, or a draw with other arguments, is a mismatch.
#pragma once
#include <deko3d.h>
#include <cstddef>
#include <cstdint>

namespace gfxdk::rdlog {
extern bool g_on;    // tracking (WWHD_DK_RD_CALLLOG=1)
extern int g_window; // 0 closed, 1 verify (full path of a would-repeat draw), 2 fast path (a repeat)
extern uint64_t g_windows[2];  // draws in each window (verify, fast path)
void report();  // the per-report lines (draw.cpp log_repeat_stats)
enum Fn : uint8_t {
    kBarrier, kBindShaders, kBindUniformBuffers, kBindTextures, kBindRenderTargets, kBindRasterizerState,
    kBindDepthStencilState, kBindColorState, kBindColorWriteState, kBindBlendStates, kBindVtxAttribState,
    kBindVtxBufferState, kBindVtxBuffers, kBindIdxBuffer, kSetViewports, kSetViewportSwizzles, kSetScissors,
    kSetPrimitiveRestart, kSetDepthBias, kSetPointSize, kSetStencil, kSetBlendConst, kPushConstants, kPushData,
    kDraw, kDrawIndexed, kClearColorFloat, kFnCount
};
// h: the arguments' hash; key: what the call sets (stage, slot, address)
void note(Fn fn, uint64_t key, uint64_t h);
inline uint64_t mix(uint64_t h, const void* p, size_t n) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}
template <class T> inline uint64_t mixv(uint64_t h, const T& v) { return mix(h, &v, sizeof v); }
constexpr uint64_t kSeed = 0xCBF29CE484222325ull;
inline uint64_t draw_hash(DkPrimitive p, uint32_t vc, uint32_t ic, uint32_t fv, uint32_t fi) {
    return mixv(mixv(mixv(mixv(mixv(kSeed, p), vc), ic), fv), fi);
}
inline uint64_t draw_indexed_hash(DkPrimitive p, uint32_t c, uint32_t ic, uint32_t fi, int32_t vo, uint32_t fin) {
    return mixv(mixv(mixv(mixv(mixv(mixv(kSeed, p), c), ic), fi), vo), fin);
}
}  // namespace gfxdk::rdlog

#define RDL_NOTE(fn, key, h) \
    do { \
        if (::gfxdk::rdlog::g_on) ::gfxdk::rdlog::note(::gfxdk::rdlog::fn, (key), (h)); \
    } while (0)

inline void rdl_dkCmdBufBarrier(DkCmdBuf o, DkBarrier m, uint32_t f) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kBarrier, 0, mixv(mixv(kSeed, m), f));
    dkCmdBufBarrier(o, m, f);
}
inline void rdl_dkCmdBufBindShaders(DkCmdBuf o, uint32_t mask, DkShader const* const s[], uint32_t n) {
    using namespace gfxdk::rdlog;
    if (g_on) {
        uint64_t h = mixv(mixv(kSeed, mask), n);
        for (uint32_t i = 0; i < n; i++) h = mixv(h, s[i]);
        note(kBindShaders, mask, h);
    }
    dkCmdBufBindShaders(o, mask, s, n);
}
inline void rdl_dkCmdBufBindUniformBuffers(DkCmdBuf o, DkStage st, uint32_t first, DkBufExtents const b[], uint32_t n) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kBindUniformBuffers, (uint64_t(st) << 32) | (first << 8) | n, mix(kSeed, b, n * sizeof *b));
    dkCmdBufBindUniformBuffers(o, st, first, b, n);
}
inline void rdl_dkCmdBufBindTextures(DkCmdBuf o, DkStage st, uint32_t first, DkResHandle const h[], uint32_t n) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kBindTextures, (uint64_t(st) << 32) | (first << 8) | n, mix(kSeed, h, n * sizeof *h));
    dkCmdBufBindTextures(o, st, first, h, n);
}
inline void rdl_dkCmdBufBindRenderTargets(DkCmdBuf o, DkImageView const* const c[], uint32_t n, DkImageView const* d) {
    using namespace gfxdk::rdlog;
    if (g_on) {
        uint64_t h = mixv(kSeed, n);
        for (uint32_t i = 0; i < n; i++) h = mixv(mixv(mixv(mixv(mixv(h, c[i]->pImage), c[i]->layerOffset), c[i]->layerCount), c[i]->mipLevelOffset), c[i]->format);
        if (d) h = mixv(mixv(mixv(mixv(h, d->pImage), d->layerOffset), d->layerCount), d->mipLevelOffset);
        note(kBindRenderTargets, 0, h);
    }
    dkCmdBufBindRenderTargets(o, c, n, d);
}
#define RDL_STATE(Name, T) \
    inline void rdl_dkCmdBuf##Name(DkCmdBuf o, T const* s) { \
        using namespace gfxdk::rdlog; \
        RDL_NOTE(k##Name, 0, mix(kSeed, s, sizeof *s)); \
        dkCmdBuf##Name(o, s); \
    }
RDL_STATE(BindRasterizerState, DkRasterizerState)
RDL_STATE(BindDepthStencilState, DkDepthStencilState)
RDL_STATE(BindColorState, DkColorState)
RDL_STATE(BindColorWriteState, DkColorWriteState)
#undef RDL_STATE
inline void rdl_dkCmdBufBindBlendStates(DkCmdBuf o, uint32_t first, DkBlendState const s[], uint32_t n) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kBindBlendStates, (first << 8) | n, mix(kSeed, s, n * sizeof *s));
    dkCmdBufBindBlendStates(o, first, s, n);
}
inline void rdl_dkCmdBufBindVtxAttribState(DkCmdBuf o, DkVtxAttribState const a[], uint32_t n) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kBindVtxAttribState, 0, mixv(mix(kSeed, a, n * sizeof *a), n));
    dkCmdBufBindVtxAttribState(o, a, n);
}
inline void rdl_dkCmdBufBindVtxBufferState(DkCmdBuf o, DkVtxBufferState const b[], uint32_t n) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kBindVtxBufferState, 0, mixv(mix(kSeed, b, n * sizeof *b), n));
    dkCmdBufBindVtxBufferState(o, b, n);
}
inline void rdl_dkCmdBufBindVtxBuffers(DkCmdBuf o, uint32_t first, DkBufExtents const b[], uint32_t n) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kBindVtxBuffers, (first << 8) | n, mix(kSeed, b, n * sizeof *b));
    dkCmdBufBindVtxBuffers(o, first, b, n);
}
inline void rdl_dkCmdBufBindIdxBuffer(DkCmdBuf o, DkIdxFormat f, DkGpuAddr a) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kBindIdxBuffer, 0, mixv(mixv(kSeed, f), a));
    dkCmdBufBindIdxBuffer(o, f, a);
}
inline void rdl_dkCmdBufSetViewports(DkCmdBuf o, uint32_t first, DkViewport const v[], uint32_t n) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kSetViewports, (first << 8) | n, mix(kSeed, v, n * sizeof *v));
    dkCmdBufSetViewports(o, first, v, n);
}
inline void rdl_dkCmdBufSetViewportSwizzles(DkCmdBuf o, uint32_t first, DkViewportSwizzle const v[], uint32_t n) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kSetViewportSwizzles, (first << 8) | n, mix(kSeed, v, n * sizeof *v));
    dkCmdBufSetViewportSwizzles(o, first, v, n);
}
inline void rdl_dkCmdBufSetScissors(DkCmdBuf o, uint32_t first, DkScissor const v[], uint32_t n) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kSetScissors, (first << 8) | n, mix(kSeed, v, n * sizeof *v));
    dkCmdBufSetScissors(o, first, v, n);
}
inline void rdl_dkCmdBufSetPrimitiveRestart(DkCmdBuf o, bool e, uint32_t i) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kSetPrimitiveRestart, 0, mixv(mixv(kSeed, e), i));
    dkCmdBufSetPrimitiveRestart(o, e, i);
}
inline void rdl_dkCmdBufSetDepthBias(DkCmdBuf o, float a, float b, float c) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kSetDepthBias, 0, mixv(mixv(mixv(kSeed, a), b), c));
    dkCmdBufSetDepthBias(o, a, b, c);
}
inline void rdl_dkCmdBufSetPointSize(DkCmdBuf o, float s) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kSetPointSize, 0, mixv(kSeed, s));
    dkCmdBufSetPointSize(o, s);
}
inline void rdl_dkCmdBufSetStencil(DkCmdBuf o, DkFace f, uint8_t m, uint8_t r, uint8_t fm) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kSetStencil, uint64_t(f), mixv(mixv(mixv(kSeed, m), r), fm));
    dkCmdBufSetStencil(o, f, m, r, fm);
}
inline void rdl_dkCmdBufSetBlendConst(DkCmdBuf o, float r, float g, float b, float a) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kSetBlendConst, 0, mixv(mixv(mixv(mixv(kSeed, r), g), b), a));
    dkCmdBufSetBlendConst(o, r, g, b, a);
}
inline void rdl_dkCmdBufPushConstants(DkCmdBuf o, DkGpuAddr ubo, uint32_t uboSize, uint32_t off, uint32_t size,
                                      const void* data) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kPushConstants, ubo + off, mix(mixv(kSeed, size), data, size));
    dkCmdBufPushConstants(o, ubo, uboSize, off, size, data);
}
inline void rdl_dkCmdBufPushData(DkCmdBuf o, DkGpuAddr a, const void* data, uint32_t size) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kPushData, a, mix(mixv(kSeed, size), data, size));
    dkCmdBufPushData(o, a, data, size);
}
inline void rdl_dkCmdBufDraw(DkCmdBuf o, DkPrimitive p, uint32_t vc, uint32_t ic, uint32_t fv, uint32_t fi) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kDraw, 0, draw_hash(p, vc, ic, fv, fi));
    dkCmdBufDraw(o, p, vc, ic, fv, fi);
}
inline void rdl_dkCmdBufDrawIndexed(DkCmdBuf o, DkPrimitive p, uint32_t c, uint32_t ic, uint32_t fi, int32_t vo,
                                    uint32_t fin) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kDrawIndexed, 0, draw_indexed_hash(p, c, ic, fi, vo, fin));
    dkCmdBufDrawIndexed(o, p, c, ic, fi, vo, fin);
}
inline void rdl_dkCmdBufClearColorFloat(DkCmdBuf o, uint32_t id, uint32_t mask, float r, float g, float b, float a) {
    using namespace gfxdk::rdlog;
    RDL_NOTE(kClearColorFloat, id, mixv(mixv(mixv(mixv(mixv(kSeed, mask), r), g), b), a));
    dkCmdBufClearColorFloat(o, id, mask, r, g, b, a);
}
#undef RDL_NOTE

#define dkCmdBufBarrier rdl_dkCmdBufBarrier
#define dkCmdBufBindShaders rdl_dkCmdBufBindShaders
#define dkCmdBufBindUniformBuffers rdl_dkCmdBufBindUniformBuffers
#define dkCmdBufBindTextures rdl_dkCmdBufBindTextures
#define dkCmdBufBindRenderTargets rdl_dkCmdBufBindRenderTargets
#define dkCmdBufBindRasterizerState rdl_dkCmdBufBindRasterizerState
#define dkCmdBufBindDepthStencilState rdl_dkCmdBufBindDepthStencilState
#define dkCmdBufBindColorState rdl_dkCmdBufBindColorState
#define dkCmdBufBindColorWriteState rdl_dkCmdBufBindColorWriteState
#define dkCmdBufBindBlendStates rdl_dkCmdBufBindBlendStates
#define dkCmdBufBindVtxAttribState rdl_dkCmdBufBindVtxAttribState
#define dkCmdBufBindVtxBufferState rdl_dkCmdBufBindVtxBufferState
#define dkCmdBufBindVtxBuffers rdl_dkCmdBufBindVtxBuffers
#define dkCmdBufBindIdxBuffer rdl_dkCmdBufBindIdxBuffer
#define dkCmdBufSetViewports rdl_dkCmdBufSetViewports
#define dkCmdBufSetViewportSwizzles rdl_dkCmdBufSetViewportSwizzles
#define dkCmdBufSetScissors rdl_dkCmdBufSetScissors
#define dkCmdBufSetPrimitiveRestart rdl_dkCmdBufSetPrimitiveRestart
#define dkCmdBufSetDepthBias rdl_dkCmdBufSetDepthBias
#define dkCmdBufSetPointSize rdl_dkCmdBufSetPointSize
#define dkCmdBufSetStencil rdl_dkCmdBufSetStencil
#define dkCmdBufSetBlendConst rdl_dkCmdBufSetBlendConst
#define dkCmdBufPushConstants rdl_dkCmdBufPushConstants
#define dkCmdBufPushData rdl_dkCmdBufPushData
#define dkCmdBufDraw rdl_dkCmdBufDraw
#define dkCmdBufDrawIndexed rdl_dkCmdBufDrawIndexed
#define dkCmdBufClearColorFloat rdl_dkCmdBufClearColorFloat
