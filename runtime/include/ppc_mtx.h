/* (this fork, campaign C) A native version of the game's hottest matrix routine (the Wii U SDK's paired-single
 * PSMTXConcat), for the generated code (tools/recomp/fork_passes.py NATIVE_MTX puts a fast path at its top, f_X and
 * its inline copies fi_X). PSMTXMultVec and PSMTXCopy were tried the same way and were not faster than the recompiled
 * code (campaign C report). WWHD_FAST_MTX ([dev], unset = off, as before) /
 * debug command "fastmtx 0|1|2": 0 the recompiled code, 1 the native one, 2 check (both run, the recompiled code's results are
 * kept, differences are counted; ppc_mtx.c).
 *
 * Same results: it does the recompiled code's arithmetic lane for lane, two lanes at a time (NEON): a
 * paired-single multiply is a double multiply rounded to single, a multiply-add a double multiply, a double add (not
 * fused: the game code is built with -ffp-contract=off) and a rounding to single, a float load a float-to-double
 * conversion; the vector instructions round and treat NaNs as the scalar ones do (one FPCR). It reads all of both
 * matrices before the first store, as the original. Final register values: every register the
 * original writes gets the value it would hold at the blr, so its write-back (whatever the caller reads) is the same.
 * Not reproduced: the original's spills below the stack pointer (PSMTXConcat saves f14, f15 and f31 in its own frame),
 * memory no code reads after the return. Switch (AArch64, host float conversions) only: elsewhere wwhd_fast_mtx is
 * never set and the fast paths are dead code. */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern int wwhd_fast_mtx;
/* every register value the native routine sets, and the words they would store (mode 2: compared, not stored) */
typedef struct {
    double f[32][2];
    uint32_t r6;
    uint32_t out[12];  /* host-order single bits */
} PpcMtxRes;
enum { PPC_MTX_CONCAT = 0 };  /* wwhd_mtx_check's kind */
/* mode 2 (ppc_mtx.c): the native result into *o without storing, then `ref` (the original, f_X_ref) on c, then compare
 * the stored words and the registers in fmask (the original's write-back) and put the original's values into *o */
void wwhd_mtx_check(Cpu* c, int kind, PpcFunc ref, uint32_t fmask, PpcMtxRes* o);

#if defined(__SWITCH__) && defined(__aarch64__) && !defined(PPC_EXACT_F32)
#define PPC_MTX_NATIVE 1
#include <arm_neon.h>

static inline __attribute__((always_inline)) float32x4_t pmx_ld4(uint32_t ea) {
    return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(ppc_ptr(ea))));
}
static inline __attribute__((always_inline)) float32x2_t pmx_ld2(uint32_t ea) {
    return vreinterpret_f32_u8(vrev32_u8(vld1_u8(ppc_ptr(ea))));
}
static inline __attribute__((always_inline)) void pmx_st4(uint32_t ea, float32x4_t v) {
    vst1q_u8(ppc_ptr(ea), vrev32q_u8(vreinterpretq_u8_f32(v)));
}
static inline __attribute__((always_inline)) void pmx_put(double* r, float64x2_t v) {
    r[0] = vgetq_lane_f64(v, 0);
    r[1] = vgetq_lane_f64(v, 1);
}
#define PMX_W(x) vcvt_f64_f32(x)                      /* a single pair as doubles (exact) */
#define PMX_LO(q) vcvt_f64_f32(vget_low_f32(q))
#define PMX_HI(q) vcvt_high_f64_f32(q)
/* ps_muls0/1: to_single(b * a[lane]) per lane */
#define PMX_MULS(b, a, l) vcvt_f32_f64(vmulq_laneq_f64((b), (a), (l)))
/* ps_madds0/1: to_single(b * a[lane] + acc) per lane (acc: the single pair) */
#define PMX_MADDS(b, a, l, acc) vcvt_f32_f64(vaddq_f64(vmulq_laneq_f64((b), (a), (l)), PMX_W(acc)))

/* PSMTXConcat(a, b, ab) (028E9108): ab = a x b, 3x4. Reads all of a and b before the first store (as the original). */
static inline __attribute__((always_inline)) void ppc_mtx_concat(uint32_t a, uint32_t b, uint32_t ab, int store, PpcMtxRes* o) {
    const float32x4_t A0 = pmx_ld4(a), A1 = pmx_ld4(a + 16), A2 = pmx_ld4(a + 32);
    const float32x4_t B0 = pmx_ld4(b), B1 = pmx_ld4(b + 16), B2 = pmx_ld4(b + 32);
    const float32x2_t K = pmx_ld2(0x101FCBA0u);  /* the original's constant pair (0, 1) through r6 */
    const float64x2_t a0l = PMX_LO(A0), a0h = PMX_HI(A0), a1l = PMX_LO(A1), a1h = PMX_HI(A1), a2l = PMX_LO(A2), a2h = PMX_HI(A2);
    const float64x2_t b0l = PMX_LO(B0), b0h = PMX_HI(B0), b1l = PMX_LO(B1), b1h = PMX_HI(B1), b2l = PMX_LO(B2), b2h = PMX_HI(B2);
    const float64x2_t k = PMX_W(K);
    float32x2_t r0l = PMX_MULS(b0l, a0l, 0), r0h = PMX_MULS(b0h, a0l, 0);   /* f12, f13 */
    float32x2_t r1l = PMX_MULS(b0l, a1l, 0), r1h = PMX_MULS(b0h, a1l, 0);   /* f14, f15 */
    r0l = PMX_MADDS(b1l, a0l, 1, r0l);
    r1l = PMX_MADDS(b1l, a1l, 1, r1l);
    r0h = PMX_MADDS(b1h, a0l, 1, r0h);
    r1h = PMX_MADDS(b1h, a1l, 1, r1h);
    r0l = PMX_MADDS(b2l, a0h, 0, r0l);
    r0h = PMX_MADDS(b2h, a0h, 0, r0h);
    r1l = PMX_MADDS(b2l, a1h, 0, r1l);
    r1h = PMX_MADDS(b2h, a1h, 0, r1h);
    r0h = PMX_MADDS(k, a0h, 1, r0h);
    r1h = PMX_MADDS(k, a1h, 1, r1h);
    float32x2_t r2l = PMX_MULS(b0l, a2l, 0), r2h = PMX_MULS(b0h, a2l, 0);   /* f2, f0 */
    r2l = PMX_MADDS(b1l, a2l, 1, r2l);
    r2h = PMX_MADDS(b1h, a2l, 1, r2h);
    r2l = PMX_MADDS(b2l, a2h, 0, r2l);
    r2h = PMX_MADDS(b2h, a2h, 0, r2h);
    r2h = PMX_MADDS(k, a2h, 1, r2h);
    const float32x4_t R0 = vcombine_f32(r0l, r0h), R1 = vcombine_f32(r1l, r1h), R2 = vcombine_f32(r2l, r2h);
    if (store) {
        pmx_st4(ab, R0);
        pmx_st4(ab + 16, R1);
        pmx_st4(ab + 32, R2);
    } else {
        vst1q_u32(o->out, vreinterpretq_u32_f32(R0));
        vst1q_u32(o->out + 4, vreinterpretq_u32_f32(R1));
        vst1q_u32(o->out + 8, vreinterpretq_u32_f32(R2));
    }
    /* the registers at the original's blr */
    pmx_put(o->f[0], PMX_W(r2h));
    pmx_put(o->f[1], a0h);
    pmx_put(o->f[2], PMX_W(r2l));
    pmx_put(o->f[3], a1h);
    pmx_put(o->f[4], a2l);
    pmx_put(o->f[5], a2h);
    pmx_put(o->f[6], b0l);
    pmx_put(o->f[7], b0h);
    pmx_put(o->f[8], b1l);
    pmx_put(o->f[9], b1h);
    pmx_put(o->f[10], b2l);
    pmx_put(o->f[11], b2h);
    pmx_put(o->f[12], PMX_W(r0l));
    pmx_put(o->f[13], PMX_W(r0h));
    o->r6 = 0x101FCBA0u;
    /* f14, f15, f31 (callee-saved) come back from the original's psq_st/psq_l + stfd/lfd spill: ps0 exact, ps1 rounded
     * to single; set by the caller from its own values (ppc_mtx_saved_ps1) */
}
/* a callee-saved register's ps1 after PSMTXConcat's spill and reload */
static inline __attribute__((always_inline)) double ppc_mtx_saved_ps1(double v) { return (double)(float)v; }

#else
#define PPC_MTX_NATIVE 0
static inline void ppc_mtx_concat(uint32_t a, uint32_t b, uint32_t ab, int store, PpcMtxRes* o) { (void)a; (void)b; (void)ab; (void)store; (void)o; }
static inline double ppc_mtx_saved_ps1(double v) { return v; }
#endif

#ifdef __cplusplus
}
#endif
