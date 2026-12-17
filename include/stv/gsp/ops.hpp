#pragma once
// Helpers used by generated L8 translation units (tools/gsp2cpp/emit.py).
#include <bit>
#include "stv/gsp/machine.hpp"

namespace stv::gsp {

using ChunkFn = u32 (*)(Machine&, u32 pc);

// Generated: pc -> chunk function lookup for the L8 program (0 = not code).
ChunkFn l8_chunk_for(u32 pc);

STV_NOINLINE inline u32 rf_slow(Machine& m, u32 a, int f) { return rfield_ext(m, m.c, a, f); }
STV_NOINLINE inline void wf_slow(Machine& m, u32 a, u32 v, int f) { wfield(m, a, v, fw(m.c, f)); }

STV_FORCEINLINE u32 rf(Machine& m, u32 a, int f) {
    if (!(a & 0x0fu)) {
        const u32 fsfe = (m.c.st >> (f ? 6 : 0)) & 0x3fu;
        if ((fsfe & 0x1fu) == 0u) return m.rd32(a);
        if (fsfe == 0x10u) return m.rw(a);
        if (fsfe == 0x30u) return u32(s32(s16(m.rw(a))));
    }
    return rf_slow(m, a, f);
}
STV_FORCEINLINE void wf(Machine& m, u32 a, u32 v, int f) {
    if (!(a & 0x0fu)) {
        const u32 fs = (m.c.st >> (f ? 6 : 0)) & 0x1fu;
        if (fs == 16u) { m.ww(a, u16(v)); return; }
        if (fs == 0u) { m.wr32(a, v); return; }
    }
    wf_slow(m, a, v, f);
}
STV_FORCEINLINE u32 rlong(Machine& m, u32 a) {
    return !(a & 0x0fu) ? m.rd32(a) : rfield_slow(m, a, 32);
}
STV_FORCEINLINE void wlong(Machine& m, u32 a, u32 v) {
    if (!(a & 0x0fu)) { m.wr32(a, v); return; }
    wfield_slow(m, a, v, 32);
}
inline u32 rb(Machine& m, u32 a) { return rfield(m, a, 8); }
inline void wb(Machine& m, u32 a, u32 v) { wfield(m, a, v, 8); }

// TMS34010 graphics instructions (src/gsp/gfx.cpp)
void gsp_cvxyl(Machine& m, u32& rd, u32 rs);
void gsp_pixt_ri(Machine& m, u32 rs, u32 rd);
void gsp_pixt_rixy(Machine& m, u32 rs, u32 rdxy);
void gsp_pixt_ir(Machine& m, u32 rs, u32& rd);
void gsp_pixt_ii(Machine& m, u32 rs, u32 rd);
void gsp_pixt_ixyr(Machine& m, u32 rsxy, u32& rd);
void gsp_pixt_ixyixy(Machine& m, u32 rsxy, u32 rdxy);
void gsp_drav(Machine& m, u32 rs, u32& rd);
u32 gsp_fill(Machine& m, bool linear, u32 self, u32 next);
u32 gsp_pixblt_b(Machine& m, bool linear, u32 self, u32 next);

// Run translated code until the cycle budget is reached or a fault occurs.
// Returns the PC to resume from.
u32 l8_run(Machine& m, u32 pc, u64 until_cycle);
// Executed-instruction flags, one per row of l8_translation_index.csv (generated).
extern u8 l8_cov[];
extern const u32 l8_cov_count;

#ifdef STV_DISABLE_L8_COV
#define STV_L8_COV(idx) ((void)0)
#else
#define STV_L8_COV(idx) (l8_cov[(idx)] = 1)
#endif

} // namespace stv::gsp
