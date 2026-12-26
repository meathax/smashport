#!/usr/bin/env python3
"""gsp2cpp emitter: statically translate the L8 program ROM to C++ (PLAN D1/D2, P2).

Input: the user's L8 program ROM (via compare.retail) and the code map
(generated/private/l8_codemap.json). Every instruction becomes C++ that calls the
semantics in include/stv/gsp/{core,ops}.hpp with registers, immediates and
targets fixed at build time; nothing decodes instructions at runtime.

Code is grouped into resumable chunks: each chunk function switches on the entry
PC to a label per instruction, so control can re-enter anywhere (interrupt
returns, process wakes). Static branches inside a chunk use goto; everything
else returns the next PC to the dispatcher (l8_run). After every instruction the
cycle count is compared with the next timer event (MAME slice semantics).

Output (derived from the user's ROM, private, never redistributed):
  generated/private/l8/l8_chunk_NNN.cpp, l8_dispatch.cpp, l8_translation_index.csv

  python tools/gsp2cpp/emit.py [--chunk 192]
"""
import argparse, hashlib, json, os, re, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import compare
from decode import Decoder

ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
OUT = os.path.join(ROOT, "generated", "private", "l8")
ROM_LO = 0xFFE00000


class Unsupported(Exception):
    pass


def R(name):
    if name == "SP":
        return "c.sp"
    return f"c.{name[0].lower()}[{int(name[1:])}]"


def reg_file(name):
    return None if name == "SP" else name[0]


def regnum(name):
    return 15 if name == "SP" else int(name[1:])


def REGI(file, i):
    return "c.sp" if i == 15 else f"c.{file.lower()}[{i}]"


def h(v):
    return f"0x{v & 0xFFFFFFFF:08x}u"


class Emitter:
    def __init__(self, W, codemap, sources):
        self.W = W
        self.cm = codemap
        self.src = sources
        self.exact_cost = set()   # pcs that keep the retail cycle cost in every profile (geometry, data and balance sites)
        self.dec = Decoder()
        self.unsupported = {}

    # ---- one instruction -> list of C++ lines; returns (lines, kind)
    # kind: "fall" (continue to next), "end" (control transfer handled)
    def emit(self, ins, chunk_pcs):
        pc, nxt, t = ins.pc, ins.pc + ins.words * 16, ins.text
        m = ins.mnem
        ops = ins.ops
        L = []

        # These list walks, collision checks and display interrupts scale with
        # the population. Keep timing for individual actors and ROM services.
        note = self.src.get(pc, "")
        crowd_work = note.startswith(("NDSP1.ASM:", "MAIN.ASM:", "MPROC.ASM:", "COLL2.ASM:"))
        # A room of 100 grunts and 20 snakes overran the dispatch pass with only the list walks
        # discounted. While the room holds a crowd (scene.hpp enhanced_crowd), the ordinary enemies,
        # their shots, the pickups, the special weapons and the helpers they call run at one cycle too (ROBO and WAVES hold the seek and release code 150 droid processes call). Bosses
        # keep their cost, as do geometry, data and balance sites.
        crowd_actor = crowd_work or (not note) or note.startswith(
            ("HULKS.ASM:", "SNAKE.ASM:", "ROBOTS.ASM:", "FATMAN.ASM:", "LZRORB.ASM:", "TANK.ASM:",
             "WLMAN.ASM:", "GAL.ASM:", "CHASER.ASM:", "MINE.ASM:", "SHOTS.ASM:", "BAKGND.ASM:",
             "ROBODOOR.ASM:", "PALL.ASM:", "ICONS.ASM:", "POW1.ASM:", "POW2.ASM:",
             "UTIL.ASM:", "TRIG.ASM:", "ROBO.ASM:", "WAVES.ASM:"))

        crowd_ctrl = m.startswith(("J", "CALL", "RET", "DSJ", "TRAP", "EXGPC")) or m in ("POPST", "PUSHST")

        def cy(n):
            if crowd_work and n > 1 and m in ("MOVE", "MOVB", "MMTM", "MMFM"):
                L.append(f"c.cyc += enhanced_crowd(m) ? 0 : (enhanced_combat(m) ? 1 : {n});")
            elif crowd_actor and pc not in self.exact_cost:
                if not crowd_ctrl:
                    L.append(f"c.cyc += enhanced_crowd(m) ? 0 : {n};")
                elif n > 1:
                    L.append(f"c.cyc += enhanced_crowd(m) ? 1 : {n};")
                else:
                    L.append(f"c.cyc += {n};")
            else:
                L.append(f"c.cyc += {n};")

        def goto_or_ret(target, dyn=False):
            if not dyn and target in chunk_pcs:
                return f"goto L_{target:08x};"
            return f"return {target if dyn else h(target)};"

        def chk_then(target_expr, static_target=None):
            # boundary check, then continue to target
            if static_target is not None:
                L.append(f"if (c.cyc >= m.next_event_cycle) return m.boundary({h(static_target)});")
                L.append(goto_or_ret(static_target))
            else:
                L.append(f"{{ u32 npc = {target_expr}; if (c.cyc >= m.next_event_cycle) return m.boundary(npc); return npc; }}")

        def fall():
            L.append(f"if (c.cyc >= m.next_event_cycle) return m.boundary({h(nxt)});")
            return "fall"

        regs = [o.reg for o in ops if o.kind in ("R",)]
        F = None
        if ops and ops[-1].kind == "K" and m in ("MOVE", "SEXT", "ZEXT", "EXGF"):
            F = ops[-1].value

        # ---------------- register-register ALU
        if m in ("ADD", "ADDC", "SUB", "SUBB", "CMP", "AND", "ANDN", "OR", "XOR") and len(regs) == 2:
            s, d = R(regs[0]), R(regs[1])
            if m == "ADD":
                L.append(f"{{ u32 a={s}, b={d}, r=a+b; clr(c,ST_N|ST_C|ST_Z|ST_V); {d}=r; set_nzcv_add(c,a,b,r); }}")
            elif m == "ADDC":
                L.append(f"{{ u32 a={s}, b={d}, r=a+b+(C(c)?1u:0u); clr(c,ST_N|ST_C|ST_Z|ST_V); {d}=r; set_nzcv_add(c,a,b,r); }}")
            elif m == "SUB":
                L.append(f"{{ u32 a={d}, b={s}, r=a-b; clr(c,ST_N|ST_C|ST_Z|ST_V); set_nzcv_sub(c,a,b,r); {d}=r; }}")
            elif m == "SUBB":
                L.append(f"{{ u32 a={d}, b={s}, r=a-b-(C(c)?1u:0u); clr(c,ST_N|ST_C|ST_Z|ST_V); set_nzcv_sub(c,a,b,r); {d}=r; }}")
            elif m == "CMP":
                L.append(f"{{ u32 a={d}, b={s}, r=a-b; clr(c,ST_N|ST_C|ST_Z|ST_V); set_nzcv_sub(c,a,b,r); }}")
            elif m == "AND":
                L.append(f"clr(c,ST_Z); {d}&={s}; set_z(c,{d});")
            elif m == "ANDN":
                L.append(f"clr(c,ST_Z); {d}&=~{s}; set_z(c,{d});")
            elif m == "OR":
                L.append(f"clr(c,ST_Z); {d}|={s}; set_z(c,{d});")
            else:
                L.append(f"clr(c,ST_Z); {d}^={s}; set_z(c,{d});")
            cy(1)
            return L, fall()
        if m == "CLR":
            d = R(regs[0])
            L.append(f"{d}=0; c.st|=ST_Z;")
            cy(1)
            return L, fall()
        if m in ("ADDI", "SUBI", "CMPI", "ANDI", "ORI", "XORI"):
            v, d = ops[0].value, R(regs[0])
            longf = ins.words == 3
            if m == "ADDI":
                a = h(v) if longf else f"u32(s32(s16({v & 0xffff})))"
                L.append(f"{{ u32 a={a}, b={d}, r=a+b; clr(c,ST_N|ST_C|ST_Z|ST_V); {d}=r; set_nzcv_add(c,a,b,r); }}")
            elif m in ("SUBI", "CMPI"):
                tt = h(v) if longf else f"u32(s32(s16({v & 0xffff})))"
                store = f"{d}=r;" if m == "SUBI" else ""
                L.append(f"{{ u32 a={d}, b={tt}, r=a-b; clr(c,ST_N|ST_C|ST_Z|ST_V); set_nzcv_sub(c,a,b,r); {store} }}")
            elif m == "ANDI":
                L.append(f"clr(c,ST_Z); {d}&={h(v)}; set_z(c,{d});")
            elif m == "ORI":
                L.append(f"clr(c,ST_Z); {d}|={h(v)}; set_z(c,{d});")
            else:
                L.append(f"clr(c,ST_Z); {d}^={h(v)}; set_z(c,{d});")
            cy(3 if longf else 2)
            return L, fall()
        if m in ("ADDK", "SUBK", "INC", "DEC"):
            d = R(regs[0])
            k = ops[0].value if m in ("ADDK", "SUBK") else 1
            if m in ("ADDK", "INC"):
                L.append(f"{{ u32 a={k}u, b={d}, r=a+b; clr(c,ST_N|ST_C|ST_Z|ST_V); {d}=r; set_nzcv_add(c,a,b,r); }}")
            else:
                L.append(f"{{ u32 a={d}, b={k}u, r=a-b; clr(c,ST_N|ST_C|ST_Z|ST_V); set_nzcv_sub(c,a,b,r); {d}=r; }}")
            cy(1)
            return L, fall()
        if m == "MOVK":
            L.append(f"{R(regs[0])}={ops[0].value}u;")
            cy(1)
            return L, fall()
        if m == "MOVI":
            d = R(regs[0])
            v = ops[0].value if ins.words == 3 else ((ops[0].value ^ 0x8000) - 0x8000) & 0xFFFFFFFF
            nz = (" c.st|=ST_N;" if (v & 0x80000000) else "") + (" c.st|=ST_Z;" if v == 0 else "")
            L.append(f"clr(c,ST_N|ST_Z|ST_V); {d}={h(v)};{nz}")
            cy(3 if ins.words == 3 else 2)
            return L, fall()
        if m == "NOT":
            d = R(regs[0])
            L.append(f"clr(c,ST_Z); {d}=~{d}; set_z(c,{d});")
            cy(1)
            return L, fall()
        if m == "NEG":
            d = R(regs[0])
            L.append(f"{{ u32 b={d}, r=0u-b; clr(c,ST_N|ST_C|ST_Z|ST_V); set_nzcv_sub(c,0u,b,r); {d}=r; }}")
            cy(1)
            return L, fall()
        if m == "NEGB":
            d = R(regs[0])
            L.append(f"{{ u32 b={d}+(C(c)?1u:0u), r=0u-b; clr(c,ST_N|ST_C|ST_Z|ST_V); set_nzcv_sub(c,0u,b,r); {d}=r; }}")
            cy(1)
            return L, fall()
        if m == "ABS":
            d = R(regs[0])
            L.append(f"{{ s32 r=s32(0u-{d}); clr(c,ST_N|ST_Z|ST_V); if (r>0) {d}=u32(r); set_nz(c,u32(r)); "
                     f"if (u32(r)==0x80000000u) c.st|=ST_V; }}")
            cy(1)
            return L, fall()
        if m == "MOVE" and len(ops) == 2 and ops[0].kind == "R" and ops[1].kind == "R":
            s, d = R(ops[0].reg), R(ops[1].reg)
            L.append(f"clr(c,ST_N|ST_Z|ST_V); {d}={s}; set_nz(c,{d});")
            cy(1)
            return L, fall()
        if m in ("MOVX", "MOVY"):
            s, d = R(regs[0]), R(regs[1])
            if m == "MOVX":
                L.append(f"{d}=({d}&0xffff0000u)|({s}&0xffffu);")
            else:
                L.append(f"{d}=({s}&0xffff0000u)|({d}&0xffffu);")
            cy(1)
            return L, fall()
        if m in ("ADDXY", "SUBXY", "CMPXY"):
            s, d = R(regs[0]), R(regs[1])
            if m == "ADDXY":
                L.append(f"{{ s16 x=s16(s16({d})+s16({s})), y=s16(s16({d}>>16)+s16({s}>>16)); clr(c,ST_N|ST_C|ST_Z|ST_V); "
                         f"{d}=(u32(u16(y))<<16)|u16(x); if(x==0)c.st|=ST_N; if(y&0x8000)c.st|=ST_C; if(y==0)c.st|=ST_Z; if(x&0x8000)c.st|=ST_V; }}")
            elif m == "SUBXY":
                L.append(f"{{ s16 ax=s16({s}), ay=s16({s}>>16), bx=s16({d}), by=s16({d}>>16); clr(c,ST_N|ST_C|ST_Z|ST_V); "
                         f"if(ax==bx)c.st|=ST_N; if(ay>by)c.st|=ST_C; if(ay==by)c.st|=ST_Z; if(ax>bx)c.st|=ST_V; "
                         f"{d}=(u32(u16(by-ay))<<16)|u16(bx-ax); }}")
            else:
                L.append(f"{{ s16 rx=s16(s16({d})-s16({s})), ry=s16(s16({d}>>16)-s16({s}>>16)); clr(c,ST_N|ST_C|ST_Z|ST_V); "
                         f"if(rx==0)c.st|=ST_N; if(rx&0x8000)c.st|=ST_V; if(ry==0)c.st|=ST_Z; if(ry&0x8000)c.st|=ST_C; }}")
            cy(1)
            return L, fall()
        if m == "BTST":
            d = R(regs[-1])
            if ops[0].kind == "K":
                L.append(f"clr(c,ST_Z); if(!(({d}>>{ops[0].value})&1u)) c.st|=ST_Z;")
                cy(1)
            else:
                L.append(f"clr(c,ST_Z); if(!(({d}>>({R(regs[0])}&31u))&1u)) c.st|=ST_Z;")
                cy(2)
            return L, fall()
        if m in ("SLL", "SLA", "SRL", "SRA", "RL"):
            d = R(regs[-1])
            if ops[0].kind == "K":
                disp = ops[0].value
                k = str(disp & 31)
            else:
                rs = R(regs[0])
                k = f"({rs}&31u)" if m in ("SLL", "SLA", "RL") else f"((0u-{rs})&31u)"
            if m == "SLL":
                L.append(f"{{ u32 k={k}, r={d}; clr(c,ST_C|ST_Z); if(k){{ r<<=(k-1); if(r&0x80000000u)c.st|=ST_C; r<<=1; {d}=r; }} set_z(c,r); }}")
                cy(1)
            elif m == "SLA":
                L.append(f"{{ u32 k={k}, r={d}; clr(c,ST_N|ST_C|ST_Z|ST_V); if(k){{ u32 mask=(0xffffffffu<<(31-k))&0x7fffffffu; "
                         f"u32 r2=(r&0x80000000u)?r^mask:r; if(r2&mask)c.st|=ST_V; r<<=(k-1); if(r&0x80000000u)c.st|=ST_C; r<<=1; {d}=r; }} set_nz(c,r); }}")
                cy(3)
            elif m == "SRL":
                L.append(f"{{ u32 k={k}, r={d}; clr(c,ST_C|ST_Z); if(k){{ r>>=(k-1); if(r&1u)c.st|=ST_C; r>>=1; {d}=r; }} set_z(c,r); }}")
                cy(1)
            elif m == "SRA":
                L.append(f"{{ u32 k={k}; s32 r=s32({d}); clr(c,ST_N|ST_C|ST_Z); if(k){{ r>>=(k-1); if(r&1)c.st|=ST_C; r>>=1; {d}=u32(r); }} set_nz(c,u32(r)); }}")
                cy(1)
            else:
                L.append(f"{{ u32 k={k}, v={d}, r=v; clr(c,ST_C|ST_Z); if(k){{ r<<=(k-1); if(r&0x80000000u)c.st|=ST_C; r<<=1; r|=v>>((0u-k)&31u); {d}=r; }} set_z(c,r); }}")
                cy(1)
            return L, fall()
        if m in ("SEXT", "ZEXT"):
            d = R(regs[0])
            if m == "SEXT":
                L.append(f"clr(c,ST_N|ST_Z); {d}=sext({d},fw(c,{F})); set_nz(c,{d});")
                cy(3)
            else:
                L.append(f"clr(c,ST_Z); {d}=zext({d},fw(c,{F})); set_z(c,{d});")
                cy(1)
            return L, fall()
        if m == "LMO":
            s, d = R(regs[0]), R(regs[1])
            L.append(f"{{ u32 rs={s}; clr(c,ST_Z); if(rs){{ {d}=u32(std::countl_zero(rs)); }} else {{ c.st|=ST_Z; {d}=0; }} }}")
            cy(1)
            return L, fall()
        if m in ("MPYS", "MPYU", "DIVS", "DIVU", "MODS", "MODU"):
            s, d = regs[0], regs[1]
            fl, dn = d[0] if d != "SP" else "A", regnum(d)
            rd, rs, rd2 = R(d), R(s), REGI(fl, dn | 1)
            if m == "MPYS":
                L.append(f"{{ s64 p=s64(s32(sext({rs},fw(c,1))))*s64(s32({rd})); clr(c,ST_N|ST_Z); if(p==0)c.st|=ST_Z; "
                         f"if(u64(p)>>63)c.st|=ST_N; u32 hi=u32(u64(p)>>32), lo=u32(p); {rd}=hi; {rd2}=lo; }}")
                cy(20)
            elif m == "MPYU":
                L.append(f"{{ u64 p=u64(zext({rs},fw(c,1)))*u64({rd}); clr(c,ST_Z); if(p==0)c.st|=ST_Z; "
                         f"u32 hi=u32(p>>32), lo=u32(p); {rd}=hi; {rd2}=lo; }}")
                cy(21)
            elif m == "DIVS":
                if dn & 1:
                    L.append(f"clr(c,ST_N|ST_Z|ST_V); if(!{rs} || ({rd}==0x80000000u && {rs}==0xffffffffu)) c.st|=ST_V; else {{ {rd}=u32(s32({rd})/s32({rs})); set_nz(c,{rd}); }}")
                    cy(39)
                else:
                    rn = REGI(fl, dn + 1)
                    L.append(f"clr(c,ST_N|ST_Z|ST_V); if(!{rs} || ({rd}==0x80000000u && {rn}==0u && {rs}==0xffffffffu)) c.st|=ST_V; else {{ s64 dv=s64((u64({rd})<<32)|{rn}); "
                             f"s64 q=dv/s32({rs}); s32 rm=s32(dv%s32({rs})); if(s64(s32(q))!=q) c.st|=ST_V; else {{ {rd}=u32(q); {rn}=u32(rm); set_nz(c,{rd}); }} }}")
                    cy(40)
            elif m == "DIVU":
                if dn & 1:
                    L.append(f"clr(c,ST_Z|ST_V); if(!{rs}) c.st|=ST_V; else {{ {rd}={rd}/{rs}; set_z(c,{rd}); }}")
                else:
                    rn = REGI(fl, dn + 1)
                    L.append(f"clr(c,ST_Z|ST_V); if(!{rs}) c.st|=ST_V; else {{ u64 dv=(u64({rd})<<32)|{rn}; u64 q=dv/{rs}; "
                             f"u32 rm=u32(dv%{rs}); if(q>0xffffffffu) c.st|=ST_V; else {{ {rd}=u32(q); {rn}=rm; set_z(c,{rd}); }} }}")
                cy(37)
            elif m == "MODS":
                L.append(f"clr(c,ST_N|ST_Z|ST_V); if(!{rs}) c.st|=ST_V; else if({rd}==0x80000000u && {rs}==0xffffffffu){{ {rd}=0; c.st|=ST_Z; }} else {{ {rd}=u32(s32({rd})%s32({rs})); set_nz(c,{rd}); }}")
                cy(40)
            else:
                L.append(f"clr(c,ST_Z|ST_V); if({rs}!=0){{ {rd}={rd}%{rs}; set_z(c,{rd}); }} else c.st|=ST_V;")
                cy(35)
            return L, fall()

        # ---------------- status / misc
        if m == "SETF":
            fs, fe_, f = ops[0].value & 31, ops[1].value, ops[2].value
            val = fs | (fe_ << 5)
            sh = 6 if f else 0
            L.append(f"c.st=(c.st&~(0x3fu<<{sh}))|({val}u<<{sh});")
            cy(1 + f)
            return L, fall()
        if m == "EXGF":
            d, f = R(regs[0]), F
            sh = 6 if f else 0
            L.append(f"{{ u32 t=(c.st>>{sh})&0x3fu; c.st&=~(0x3fu<<{sh}); c.st|=({d}&0x3fu)<<{sh}; {d}=t; }}")
            cy(1)
            return L, fall()
        if m in ("SETC", "CLRC"):
            L.append("c.st|=ST_C;" if m == "SETC" else "clr(c,ST_C);")
            cy(1)
            return L, fall()
        if m == "NOP":
            cy(1)
            return L, fall()
        if m == "EMU":
            cy(6)
            return L, fall()
        if m == "REV":
            L.append(f"{R(regs[0])}=0x0008u;")
            cy(1)
            return L, fall()
        if m == "DINT":
            L.append("c.st&=~ST_IE;")
            cy(3)
            return L, fall()
        if m == "GETST":
            L.append(f"{R(regs[0])}=c.st;")
            cy(1)
            return L, fall()
        if m == "GETPC":
            L.append(f"{R(regs[0])}={h(nxt)};")
            cy(1)
            return L, fall()
        if m == "PUSHST":
            L.append("push(m,c,c.st);")
            cy(2)
            return L, fall()
        if m in ("EINT", "PUTST", "POPST"):
            if m == "EINT":
                L.append("c.st|=ST_IE;")
                n = 3
            elif m == "PUTST":
                L.append(f"c.st={R(regs[0])};")
                n = 3
            else:
                L.append("c.st=pop(m,c);")
                n = 8
            L.append(f"{{ u32 npc=m.check_interrupt({h(nxt)}); c.cyc+={n}; if(npc!={h(nxt)} || c.cyc>=m.next_event_cycle) "
                     f"return c.cyc>=m.next_event_cycle ? m.boundary(npc) : npc; }}")
            return L, "fall_nochk"
        if m == "MMTM" or m == "MMFM":
            rp = ops[0].reg
            fl = reg_file(rp) or ("B" if ins.op & 0x10 else "A")
            mask = ops[1].value
            P = R(rp)
            if m == "MMTM":
                n = 2
                for i in range(16):
                    if mask & (0x8000 >> i):
                        L.append(f"{P}-=0x20u; wlong(m,{P},{REGI(fl, i)});")
                        n += 4
            else:
                n = 3
                for i in range(15, -1, -1):
                    if mask & (1 << i):
                        L.append(f"{{ u32 v=rlong(m,{P}); {REGI(fl, i)}=v; {P}+=0x20u; }}")
                        n += 4
            cy(n)
            return L, fall()

        # ---------------- moves with memory
        if m in ("MOVE", "MOVB"):
            return self.emit_move(ins, L, cy, fall, nxt)

        # ---------------- control flow
        if m == "CALLA":
            L.append(f"push(m,c,{h(nxt)});")
            cy(4)
            chk_then(None, ins.target & 0xFFFFFFF0)
            return L, "end"
        if m == "CALLR":
            L.append(f"push(m,c,{h(nxt)});")
            cy(3)
            chk_then(None, ins.target)
            return L, "end"
        if m in ("CALL", "JUMP", "EXGPC"):
            d = R(regs[0])
            if m == "CALL":
                L.append(f"push(m,c,{h(nxt)}); c.cyc+=3;")
                chk_then(f"{d}&0xfffffff0u")
            elif m == "JUMP":
                L.append("c.cyc+=2;")
                chk_then(f"{d}&0xfffffff0u")
            else:
                L.append(f"{{ u32 t={d}; {d}={h(nxt)}; c.cyc+=2; u32 npc=t&0xfffffff0u; "
                         f"if (c.cyc >= m.next_event_cycle) return m.boundary(npc); return npc; }}")
            return L, "end"
        if m == "RETS":
            n = ops[0].value if ops else 0
            L.append(f"{{ u32 npc=pop(m,c)&0xfffffff0u; " + (f"c.sp+=({n}u<<4); " if n else "") +
                     "c.cyc+=7; if (c.cyc >= m.next_event_cycle) return m.boundary(npc); return npc; }")
            return L, "end"
        if m == "RETI":
            L.append("{ u32 st=pop(m,c); u32 rpc=pop(m,c)&0xfffffff0u; c.st=st; u32 npc=m.check_interrupt(rpc); c.cyc+=11; "
                     "if (c.cyc >= m.next_event_cycle) return m.boundary(npc); return npc; }")
            return L, "end"
        if m == "TRAP":
            n = ins.op & 0x1f
            if n:
                L.append(f"push(m,c,{h(nxt)}); push(m,c,c.st);")
            L.append(f"c.st=0x10u; c.cyc+=16; {{ u32 npc=rlong(m,{h(0xFFFFFFE0 - (n << 5))})&0xfffffff0u; "
                     "if (c.cyc >= m.next_event_cycle) return m.boundary(npc); return npc; }")
            return L, "end"
        if (ins.op & 0xF000) == 0xC000:
            cc = (ins.op >> 8) & 0xF
            low = ins.op & 0xFF
            tgt = ins.target
            if low == 0x80:      # JAcc
                tgt &= 0xFFFFFFF0
                taken, not_taken = 3, 4
            elif low == 0:
                taken, not_taken = 3, 2
            else:
                taken, not_taken = 2, 1
            if cc == 0:
                cy(taken)
                chk_then(None, tgt)
                return L, "end"
            L.append(f"if (cond(c,{cc})) {{ c.cyc+={taken};")
            chk_then(None, tgt)
            L.append(f"}} c.cyc+={not_taken};")
            return L, fall()
        if m in ("DSJ", "DSJEQ", "DSJNE", "DSJS"):
            d = R(regs[0])
            tgt = ins.target
            pre = {"DSJ": "true", "DSJEQ": "Z(c)", "DSJNE": "!Z(c)", "DSJS": "true"}[m]
            if m == "DSJS":
                L.append(f"if (--{d}) {{ c.cyc+=2;")
                chk_then(None, tgt)
                L.append("} c.cyc+=3;")
            else:
                L.append(f"if ({pre} && --{d}) {{ c.cyc+=3;")
                chk_then(None, tgt)
                L.append("} c.cyc+=2;")
            return L, fall()

        # ---------------- graphics (src/gsp/gfx.cpp)
        if m == "CVXYL":
            L.append(f"gsp_cvxyl(m,{R(regs[1])},{R(regs[0])});")
            return L, fall()
        if m == "DRAV":
            L.append(f"gsp_drav(m,{R(regs[0])},{R(regs[1])});")
            return L, fall()
        if m == "PIXT":
            k = tuple(o.kind for o in ops)
            if k == ("R", "IND"):
                L.append(f"gsp_pixt_ri(m,{R(ops[0].reg)},{R(ops[1].reg)});")
            elif k == ("R", "IND", "LIT"):
                L.append(f"gsp_pixt_rixy(m,{R(ops[0].reg)},{R(ops[1].reg)});")
            elif k == ("IND", "R"):
                L.append(f"gsp_pixt_ir(m,{R(ops[0].reg)},{R(ops[1].reg)});")
            elif k == ("IND", "IND"):
                L.append(f"gsp_pixt_ii(m,{R(ops[0].reg)},{R(ops[1].reg)});")
            elif k == ("IND", "LIT", "R"):
                L.append(f"gsp_pixt_ixyr(m,{R(ops[0].reg)},{R(ops[2].reg)});")
            elif k == ("IND", "LIT", "IND", "LIT"):
                L.append(f"gsp_pixt_ixyixy(m,{R(ops[0].reg)},{R(ops[2].reg)});")
            else:
                raise Unsupported(t)
            return L, fall()
        if m in ("FILL", "PIXBLT"):
            lits = [o.reg for o in ops if o.kind == "LIT"]
            if m == "FILL" and lits in (["XY"], ["L"]):
                L.append(f"return gsp_fill(m,{'true' if lits == ['L'] else 'false'},{h(pc)},{h(nxt)});")
                return L, "end"
            if m == "PIXBLT" and lits in (["B", "XY"], ["B", "L"]):
                L.append(f"return gsp_pixblt_b(m,{'true' if lits[1] == 'L' else 'false'},{h(pc)},{h(nxt)});")
                return L, "end"
            raise Unsupported(t)

        raise Unsupported(t)

    def emit_move(self, ins, L, cy, fall, nxt):
        m, ops = ins.mnem, ins.ops
        byte = m == "MOVB"
        F = None
        if not byte and ops and ops[-1].kind == "K":
            F = ops[-1].value
            ops = ops[:-1]

        def rd(addr):
            return f"rb(m,{addr})" if byte else f"rf(m,{addr},{F})"

        def wr(addr, val):
            return f"wb(m,{addr},{val});" if byte else f"wf(m,{addr},{val},{F});"

        inc = "8u" if byte else f"fw_inc(c,{F})"
        s, d = ops[0], ops[1]
        kinds = (s.kind, d.kind)

        def to_reg(dst, expr, n):
            v = f"sext({expr},8)" if byte else expr
            L.append(f"{{ u32 v={v}; clr(c,ST_N|ST_Z|ST_V); {R(dst.reg)}=v; set_nz(c,v); }}")
            cy(n)

        if kinds == ("R", "IND"):
            L.append(wr(R(d.reg), R(s.reg))); cy(1)
        elif kinds == ("R", "DEC"):
            L.append(f"{R(d.reg)}-={inc}; " + wr(R(d.reg), R(s.reg))); cy(2)
        elif kinds == ("R", "INC"):
            L.append(wr(R(d.reg), R(s.reg)) + f" {R(d.reg)}+={inc};"); cy(1)
        elif kinds == ("IND", "R"):
            to_reg(d, rd(R(s.reg)), 3)
        elif kinds == ("DEC", "R"):
            L.append(f"{R(s.reg)}-={inc};")
            to_reg(d, rd(R(s.reg)), 4)
        elif kinds == ("INC", "R"):
            v = f"sext({rd(R(s.reg))},8)" if byte else rd(R(s.reg))
            L.append(f"{{ u32 v={v}; clr(c,ST_N|ST_Z|ST_V); {R(s.reg)}+={inc}; {R(d.reg)}=v; set_nz(c,v); }}")
            cy(3)
        elif kinds == ("IND", "IND"):
            L.append(wr(R(d.reg), rd(R(s.reg)))); cy(3)
        elif kinds == ("DEC", "DEC"):
            L.append(f"{{ {R(s.reg)}-={inc}; u32 v={rd(R(s.reg))}; {R(d.reg)}-={inc}; " + wr(R(d.reg), "v") + " }"); cy(4)
        elif kinds == ("INC", "INC"):
            L.append(f"{{ u32 v={rd(R(s.reg))}; {R(s.reg)}+={inc}; " + wr(R(d.reg), "v") + f" {R(d.reg)}+={inc}; }}"); cy(4)
        elif kinds == ("R", "DISP"):
            L.append(wr(f"{R(d.reg)}+{h(self.sx16(d.value))}", R(s.reg))); cy(3)
        elif kinds == ("DISP", "R"):
            to_reg(d, rd(f"{R(s.reg)}+{h(self.sx16(s.value))}"), 5)
        elif kinds == ("DISP", "INC"):
            L.append(f"{{ u32 v={rd(f'{R(s.reg)}+{h(self.sx16(s.value))}')}; " + wr(R(d.reg), "v") + f" {R(d.reg)}+={inc}; }}"); cy(5)
        elif kinds == ("DISP", "DISP"):
            L.append(f"{{ u32 v={rd(f'{R(s.reg)}+{h(self.sx16(s.value))}')}; " +
                     wr(f"{R(d.reg)}+{h(self.sx16(d.value))}", "v") + " }"); cy(5)
        elif kinds == ("R", "ABS"):
            L.append(wr(h(d.value), R(s.reg))); cy(1 if byte else 3)
        elif kinds == ("ABS", "R"):
            to_reg(d, rd(h(s.value)), 5)
        elif kinds == ("ABS", "INC"):
            L.append(f"{{ u32 v={rd(h(s.value))}; " + wr(R(d.reg), "v") + f" {R(d.reg)}+={inc}; }}"); cy(5)
        elif kinds == ("ABS", "ABS"):
            L.append(f"{{ u32 v={rd(h(s.value))}; " + wr(h(d.value), "v") + " }"); cy(6 if byte else 7)
        else:
            raise Unsupported(ins.text)
        if byte and kinds in (("IND", "IND"), ("DISP", "DISP"), ("ABS", "ABS")):
            pass
        return L, fall()

    @staticmethod
    def sx16(v):
        return ((v & 0xFFFF) ^ 0x8000) - 0x8000 & 0xFFFFFFFF


# Register-only fast path (bit-exact). An instruction whose body touches only
# the Cpu (no Machine access, memory, control transfer or cycle-dependent work)
# cannot move m.next_event_cycle. For a straight run of such instructions, the
# per-instruction checks "c.cyc += n; if (c.cyc >= next_event) boundary" all
# pass exactly when the run's last cumulative cycle count is below the event,
# so one check at the run head selects a block with no per-instruction exits.
# Without exits, the C++ compiler can keep CPU state in registers and drop the
# dead status-flag stores. Every original label and slow path is kept, so
# resumption at any instruction and every boundary are unchanged.
_FAST_CYC = re.compile(r"^c\.cyc \+= (\d+);$")
_FAST_CYC_CROWD = re.compile(r"^c\.cyc \+= enhanced_crowd\(m\) \? (0|1) : (\d+);$")
_FAST_CHK = re.compile(r"^if \(c\.cyc >= m\.next_event_cycle\) return m\.boundary\((0x[0-9a-f]{8}u)\);$")
_FAST_BAD = re.compile(r"\bm\b|return|goto|boundary|\bcyc\b|c\.pc\b|l8_cov|STV_L8_COV|enhanced|\b(?:rf|wf|wb|rb|rl|wl|push|pop|rlong|wlong|rfield|wfield)\b")
_GOTO = re.compile(r"goto L_([0-9a-f]{8});")


def fast_core(body, nxt):
    """(statements, normal_cycles, crowd_cycles) when the instruction is register-only, else None."""
    if len(body) < 2:
        return None
    mk = _FAST_CHK.match(body[-1])
    if not mk or mk.group(1) != h(nxt):
        return None
    mc = _FAST_CYC.match(body[-2])
    if mc:
        r_cyc = c_cyc = int(mc.group(1))
    else:
        mc2 = _FAST_CYC_CROWD.match(body[-2])
        if not mc2:
            return None
        c_cyc, r_cyc = int(mc2.group(1)), int(mc2.group(2))
    core = body[:-2]
    if any(_FAST_BAD.search(b) for b in core):
        return None
    return core, r_cyc, c_cyc


def emit_chunk_instructions(lines, recs, chunk_pcs, min_run=2):
    """recs: (pc, label_line, cov_line, body, nxt). Returns fast-path run count."""
    targets = {int(t, 16) for r in recs for b in r[3] for t in _GOTO.findall(b)}
    cores = [fast_core(r[3], r[4]) for r in recs]
    # Runs of register-only instructions; a goto target starts a new run.
    heads = {}
    k = 0
    while k < len(recs):
        if cores[k] is None:
            k += 1
            continue
        j = k + 1
        while j < len(recs) and cores[j] is not None and recs[j][0] not in targets:
            j += 1
        if j - k >= min_run:
            heads[k] = j
        k = j
    for k, (pc, label, cov, body, nxt) in enumerate(recs):
        lines.append(label)
        lines.append(cov)
        if k in heads:
            end = heads[k]
            r_sum = sum(cores[x][1] for x in range(k, end))
            c_sum = sum(cores[x][2] for x in range(k, end))
            after = recs[end - 1][4]
            if c_sum == r_sum:
                lines.append(f"  if (c.cyc + {r_sum}u < m.next_event_cycle) {{   // register-only run of {end - k}")
            else:
                lines.append(f"  if (const u64 run_cyc = enhanced_crowd(m) ? {c_sum}ull : {r_sum}ull; c.cyc + run_cyc < m.next_event_cycle) {{   // register-only run of {end - k}")
            for x in range(k + 1, end):
                lines.append("  " + recs[x][2].strip())
            for x in range(k, end):
                lines.append("    { " + " ".join(cores[x][0]) + " }")
            lines.append(f"    c.cyc += {r_sum};" if c_sum == r_sum else "    c.cyc += run_cyc;")
            lines.append(f"    goto L_{after:08x};" if after in chunk_pcs else f"    return {h(after)};")
            lines.append("  }")
        lines.extend("  " + b for b in body)
    return len(heads)


def matches_reference(row, field, value):
    """Public manifests retain hashes of the instruction witnesses."""
    if field in row:
        return value == row[field]
    encoded = json.dumps(value, separators=(",", ":")).encode()
    return hashlib.sha256(encoded).hexdigest() == row[field + "_sha256"]


def load_scene_write_sites(path, instructions):
    """Bind enhancement cache refreshes to the complete retail GAMSTATE writers."""
    manifest = json.load(open(path))
    target = int(manifest["destination"], 16)
    if manifest.get("schema") != 1 or target != 0x010865A0:
        raise SystemExit("unsupported enhancement scene-write manifest")
    sites = {}
    for site in manifest["sites"]:
        pc = int(site["pc"], 16)
        if pc in sites:
            raise SystemExit(f"duplicate enhancement scene-write site {pc:08x}")
        sites[pc] = site
    observed = {pc: i for pc, i in instructions.items()
                if i.mnem in ("MOVE", "MOVB") and len(i.ops) >= 2
                and i.ops[1].kind == "ABS" and i.ops[1].value == target}
    if set(observed) != set(sites):
        missing = sorted(set(sites) - set(observed))
        extra = sorted(set(observed) - set(sites))
        raise SystemExit(f"enhancement scene-write coverage changed: missing={missing}, extra={extra}")
    for pc, site in sites.items():
        i = observed[pc]
        if (not matches_reference(site, "instruction", i.text) or len(i.ops) != 3
                or i.ops[0].kind != "R" or i.ops[2].kind != "K" or i.ops[2].value != 0):
            raise SystemExit(f"scene-write at {pc:08x}: instruction changed")
        producer = instructions.get(int(site["value_pc"], 16))
        if (producer is None or producer.mnem != "MOVI" or len(producer.ops) != 2
                or producer.ops[0].kind != "IMM"
                or producer.ops[0].value != int(site["value"], 16)
                or producer.ops[1].kind != "R" or producer.ops[1].reg != i.ops[0].reg
                or producer.pc + producer.words * 16 != pc):
            raise SystemExit(f"scene-write at {pc:08x}: state producer changed")
        site["store_cpp"] = f"wf(m,{h(target)},{R(i.ops[0].reg)},0);"
    return sites


def main():
    global OUT
    ap = argparse.ArgumentParser()
    ap.add_argument("--chunk", type=int, default=192)
    ap.add_argument("--codemap", default=os.path.join(ROOT, "generated", "private", "l8_codemap.json"))
    ap.add_argument("--out", default=OUT, help="isolated private output directory")
    ap.add_argument("--rom", help="verified, normalized user-selected L8 ZIP")
    a = ap.parse_args()
    if a.rom:
        compare.ZIP = a.rom
    OUT = os.path.abspath(a.out)
    rom = compare.retail("l8")
    W = [rom[k] | (rom[k + 1] << 8) for k in range(0, len(rom), 2)]
    cm = json.load(open(a.codemap))
    starts = sorted(int(k, 16) for k in cm["instructions"])
    src = {int(k, 16): (v[2] if len(v) > 2 else "") for k, v in cm["instructions"].items()}
    em = Emitter(W, cm, src)
    # chunks: contiguous instruction runs, split every N instructions
    chunks, cur, prev_end = [], [], None
    for pc in starts:
        ins = em.dec.decode(W, (pc - ROM_LO) // 16, pc)
        if cur and (pc != prev_end or len(cur) >= a.chunk):
            chunks.append(cur)
            cur = []
        cur.append(ins)
        prev_end = pc + ins.words * 16
    if cur:
        chunks.append(cur)
    scene_sites = load_scene_write_sites(
        os.path.join(ROOT, "data", "enhanced_scene_writes.json"),
        {i.pc: i for ch in chunks for i in ch})
    scene_patched = set()
    os.makedirs(OUT, exist_ok=True)
    # Keep derived retail population constants private, like translated code.
    stages = json.load(open(os.path.join(ROOT, "data", "enhanced_stage_balance.json")))["stages"]
    required = {(c,w) for c,last in ((0,10),(1,18),(2,22)) for w in range(1,last+1) if c==0 or w!=10}
    if len(stages)!=48 or {(s["circuit"],s["wave"]) for s in stages}!=required:
        raise SystemExit("stage balance requires all 48 retail rooms")
    population = ["// Generated from data/enhanced_stage_balance.json; private retail data.",
                  "struct StagePopulation { u32 address; std::array<u16,6> original; u16 budget; u16 release; u16 onscreen; u16 delay; };",
                  "constexpr StagePopulation stage_population[] = {"]
    for stage in stages:
        for row in stage["rows"]:
            if a.rom:
                start = (int(row["address"], 16) - ROM_LO) // 16
                row["original"] = W[start:start + 6]
            if row.get("budget") is None:
                row["budget"] = row["original"][1]
            # Optional authored release sleep, wave-start on-screen count, and initial
            # countdown delay (tools/balance/widescreen_balance_model.py); default to retail.
            release = row.get("release", row["original"][3])
            onscreen = row.get("onscreen", row["original"][4])
            delay = row.get("delay", row["original"][5])
            if len(row["original"])!=6 or any(not 0<=v<=65535 for v in row["original"]+[row["budget"],release,onscreen,delay]):
                raise SystemExit("invalid stage balance row")
            if (release<1 and release!=row["original"][3]) or ("onscreen" in row and onscreen!=row["budget"]) or (delay<1 and delay!=row["original"][5]):
                raise SystemExit("invalid stage balance release/on-screen/delay value")
            population.append("    {%su, {%s}, %d, %d, %d, %d}," % (row["address"], ",".join(map(str,row["original"])),row["budget"],release,onscreen,delay))
    population += ["};", ""]
    # Only locations, widths and strides ship. Read comparison tables from the selected image.
    from retail_tables import table_initializers
    population.extend(table_initializers(W, ROM_LO))
    with open(os.path.join(OUT,"enhanced_stage_balance.inc"),"w",newline="\n") as f:
        f.write("\n".join(population))
    for f in os.listdir(OUT):
        if f.startswith("l8_") and f.endswith(".cpp"):
            os.remove(os.path.join(OUT, f))
    index_rows, unsupported, per_file = [], {}, 24
    # Geometry is selected by semantic scene state, not by the global profile.
    # Boot/operator/title/attract retain original constants and original data.
    pp = json.load(open(os.path.join(ROOT, "data", "enhanced_patchpoints.json")))["points"]
    patches = {p["src"]: p for p in pp if "enhanced_imm" in p and "pc" not in p}
    patches_pc = {int(p["pc"], 16): p for p in pp if "enhanced_imm" in p and "pc" in p}
    explicit_patched = set()
    patched = []
    data_manifest = json.load(open(os.path.join(ROOT, "data", "enhanced_data_roots.json")))
    data_sites = {}
    for root in data_manifest["roots"]:
        for site in root["sites"]:
            pc = int(site["pc"], 16)
            if pc in data_sites:
                raise SystemExit(f"duplicate enhancement data-root site {pc:08x}")
            data_sites[pc] = dict(site, root_name=root["name"], reference=root["reference"], root_policy=root.get("policy"))
    balance_hooks = {int(p["pc"],16):p for p in json.load(open(os.path.join(ROOT,"data","enhanced_balance.json")))["hooks"]}
    em.exact_cost = set(patches_pc) | set(data_sites) | set(balance_hooks) | {pc for pc, note in src.items() if note in patches} | {0xffe7dfc0}
    # SHOTS.ASM launch and grenade displacement owners in retail L8.
    aim_sites = {
        0xffe35f40: (1389, "m.bind_shot_compass()"),
        0xffe346f0: (1102, "m.aim_launch(true)"),
        0xffe36510: (1480, "m.aim_launch(false)"),
        0xffe373d0: (1674, "m.aim_launch(c.a[5] == 0x4201)"),
        0xffe35160: (1250, "m.aim_launch(false)"),
        0xffe354e0: (1284, "m.aim_grenade_step(false)"),
        0xffe356c0: (1305, "m.aim_grenade_step(true)"),
    }
    # WAVES.ASM BTOF entry (before its BGND_UD1): the enhanced player frees the plain
    # transferred room tiles that have scrolled off screen (see enhanced.cpp).
    btof_sites = {0xffe8e9a0: 3577}
    # SHOTS.ASM reward flights (KOFFC cash/keys/extra life, KOFFC2 floor items,
    # KOFF prizes): the enhanced player drops the flight to the TV monitor. The
    # score is already paid; a nonzero result is the retail continuation.
    flight_sites = {
        0xffe2d580: ("MOVE @{L1},A0,1", "SHOTS.ASM:168"),               # KOFFC entry
        0xffe2d780: ("MOVE @{L1},A0,1", "SHOTS.ASM:188"),               # KOFFC2 after KILL
        0xffe2e040: ("MOVI {W1},A0", "SHOTS.ASM:288>SLEEP:258"),        # KOFF SLP
    }
    flight_emitted = set()
    # WAVES.ASM CTP (MOVB @CANT2,A0): Widescreen-only player-initiated skip of the
    # end-of-circuit bonus results tally. Guarded by m.enhanced && m.bonus_skip_enabled.
    bonus_skip_sites = {
        0xffe7dfc0: ("MOVB @{L1},A0", 0x010eb608),
    }
    bonus_skip_emitted = set()
    # SOUNDS.ASM SNDLD observation for the host's extended sound channels: the
    # sound passed suppression (A0 = sound table), was accepted, and the exit.
    # Observe-only; profile independent; nothing in the machine changes.
    sound_sites = {
        0xffe60aa0: (172, 0),   # MOVE *A0,A5   (not suppressed by SOUNDSUP)
        0xffe60c40: (194, 1),   # SNDLD1        (accepted by channel priority)
        0xffe60cc0: (201, 2),   # SNDLDX        (exit: accepted or dropped)
    }
    sound_emitted = set()
    # Weapon/power-up variants (src/gsp/variants.cpp, docs/WEAPON_VARIANTS.md).
    # Every hook is guarded by m.variants_active() (enhanced profile and an
    # enabled variant mode); the retail instruction is the default path. A
    # nonzero result redirects to another retail PC. "after" hooks run after
    # the named statement of a register load (orbit and saw-count overrides).
    variant_sites = {
        0xffe0a440: ("CLR A0", None),                          # PRCDSP after L_TIMER: once per dispatch pass
        0xffe0ac50: ("MOVE A0,*A13,1", "MPROC.ASM:219"),        # GETPRC: tag the new process
        0xffed6690: ("CMPI {~L1},A14", None),                  # SEND_ICON before CMPI XTRAX: equal-rate pickup type
        0xffed6990: ("MOVE A0,A8", None),                      # SEND_ICON after DO_ALL_STUFF: roll the icon
        0xffed6e10: ("MOVE A8,A0", None),                      # SEND_ICON HH: missed icon about to DELOBJ (vanish fx)
        0xffed7d30: ("MOVE A8,A0", None),                      # prize icon HHZ: missed icon about to DELOBJ (vanish fx)
        0xffed25d0: ("MMTM SP,A1,A7,A10,A14,SP", "POW1.ASM:64"),   # POW1ON  (blades)
        0xffed3ba0: ("MOVE A0,A9", "POW2.ASM:76"),                 # POW2ON  (helper / default gun)
        0xffe31a80: ("MMTM SP,A1,A7,A10,A14,SP", "SHOTS.ASM:791"), # SPRAYON
        0xffe31cc0: ("MMTM SP,A1,A7,A10,A14,SP", "SHOTS.ASM:810"), # PODON
        0xffe27880: ("MMTM SP,A1,A7,A10,A14,SP", "SCORE.ASM:81"),  # EXTRA
        0xffe31700: ("MMTM SP,A1,A7,A10,A14,SP", "SHOTS.ASM:765"), # GRENON
        0xffe2fd40: ("MMTM SP,A1,A7,A10,A14,SP", "SHOTS.ASM:536"), # RINGON
        0xffe314c0: ("MMTM SP,A1,A7,A10,A14,SP", "SHOTS.ASM:748"), # NSTPON  (rockets)
        0xffe30230: ("MMTM SP,A1,A7,A10,A14,SP", "SHOTS.ASM:577"), # SHOEON
        0xffe30450: ("MMTM SP,A1,A7,A10,A14,SP", "SHOTS.ASM:597"), # SMRTON
        0xffe27920: ("CALLR {REL}", "SCORE.ASM:88"),           # EXTRA: CALLR DO_EXTRA
        0xffe287e0: ("MOVE A0,*A10({W1}),0", None),            # GETCNT: store SHOTCNT (all 6 meter segments)
        0xffe337a0: ("MOVB *A13({W1}),A11", "SHOTS.ASM:953"),  # STRT_WPN
        0xffe33c10: ("MOVE *A13({W1}),A0,1", "SHOTS.ASM:985"), # spray: after the third CREATE WPN2
        0xffe34320: ("RETS", "SHOTS.ASM:1054"),                # grenade: after CREATE WPN4
        0xffe34450: ("MOVE *A13({W1}),A0,1", "SHOTS.ASM:1067"),# rockets: after CREATE WPN5
        0xffe36c60: ("MOVI {L1},A2", "SHOTS.ASM:1558"),        # NEED: spray velocity loaded
        0xffe373d0: ("CALLA {L1}", "SHOTS.ASM:1674"),          # DO_IT BEGINOBJ2 (after analog aim)
        0xffe37400: ("MOVI {L1},A2", "SHOTS.ASM:1678"),        # LP_TP bullet loop
        0xffe374a0: ("MOVE A0,A10", "SHOTS.ASM:1685"),         # LP_TP wall
        0xffe36510: ("CALLA {L1}", "SHOTS.ASM:1480"),          # DOME BEGINOBJ2 (after analog aim)
        0xffe36540: ("MOVI {L1},A9", "SHOTS.ASM:1483"),        # DOME: pod object created
        0xffe365d0: ("MOVE A0,*A8({W1}),1", "SHOTS.ASM:1489"), # W3_TP: pod fuse expired
        0xffe35160: ("CALLA {L1}", "SHOTS.ASM:1250"),          # WPN4 BEGINOBJ2 (after analog aim)
        0xffe35c10: ("CLR A0", "SHOTS.ASM:1364"),              # BLW2 grenade impact
        0xffe346f0: ("CALLA {L1}", "SHOTS.ASM:1102"),          # DO_MISS BEGINOBJ2 (after analog aim)
        0xffe34720: ("MOVI {L1},A2", "SHOTS.ASM:1106"),        # LPZ_TP rocket loop
        0xffe347c0: ("MOVE A0,A10", "SHOTS.ASM:1113"),         # LPZ_TP wall
        0xffe557c0: ("MOVE B1,B1", "COLL2.ASM:371"),           # ColLists: both collision routines chosen
        0xfff2bb40: ("MOVI {L1},A2", "ROBOTS.ASM:202"),        # RBT_EXP: killer process in A10
        0xffe19560: ("MOVE @{L1},A10,0", "ROBO.ASM:1391"),     # KILL_PLYR: confirmed kill
        0xffe10af0: ("MOVB A9,*A13({W1})", "ROBO.ASM:378"),    # RINGS entry
        0xffe30360: ("MOVE A1,*A0({W1}),0", "SHOTS.ASM:587"),  # SHOEON: SHOECNT store
        0xffe1ff50: ("MOVE A1,*A8({W1}),1", None),             # STUFF_VEL (after analog velocity)
        0xffed2890: ("MOVK 5h,A11", "POW1.ASM:88", "c.a[11]=5u;"),      # DOSAWS saw count (after)
        0xffed2b90: ("MOVK 5h,A0", "POW1.ASM:124", "? 7u : 5u;"),       # ENCIRCLE orbit X (after)
        0xffed2c20: ("MOVK 5h,A0", "POW1.ASM:130", "? 7u : 5u;"),       # ENCIRCLE orbit Y (after)
        0xffed3920: ("CMPI {~W1},A1", "POW1.ASM:267"),         # CHAINHIT before CMPI MAXHITS
        0xffed2cf0: ("MOVI {W1},A0", "POW1.ASM:139>SLOOP:280"),# ENCIRCLE: saw position stored
        0xffed4090: ("MOVI {W1},A0", "POW2.ASM:131>SLOOP:280"),# helper ENCIRCLE: position stored
    }
    variant_after_aim = {0xffe373d0, 0xffe36510, 0xffe35160, 0xffe346f0, 0xffe1ff50}
    variant_emitted = set()
    variant_victims = 0
    balance_patched = set()
    data_patched = set()
    files = [chunks[i:i + per_file] for i in range(0, len(chunks), per_file)]
    fast_runs = 0
    fn_names = []
    for fi, group in enumerate(files):
        lines = ['// GENERATED by tools/gsp2cpp/emit.py from the user\'s L8 program ROM. Private: do not redistribute.',
                 '#include "stv/gsp/ops.hpp"', '#include "stv/gsp/scene.hpp"', "namespace stv::gsp {", "#if defined(__GNUC__)",
                 '#pragma GCC diagnostic ignored "-Wunused-label"', "#endif"]
        for ch in group:
            name = f"l8c_{ch[0].pc:08x}"
            fn_names.append((ch[0].pc, ch[-1].pc + ch[-1].words * 16, name))
            pcs = {i.pc for i in ch}
            lines.append(f"u32 {name}(Machine& m, u32 pc) {{")
            lines.append("  Cpu& c = m.c;")
            lines.append("  switch (pc) {")
            for i in ch:
                lines.append(f"  case {h(i.pc)}: goto L_{i.pc:08x};")
            lines.append("  default: m.fault(\"entry is not an instruction start\", pc); return pc; }")
            chunk_recs = []
            for i in ch:
                note = src.get(i.pc, "")
                label_line = f"L_{i.pc:08x}: // {i.text}" + (f"  [{note}]" if note else "")
                cov_line = f"  l8_cov[{len(index_rows)}] = 1;"   # executed-instruction coverage (P5)
                try:
                    body, kind = em.emit(i, pcs)
                    status = "translated"
                except Unsupported as e:
                    unsupported[i.mnem + " " + i.text] = unsupported.get(i.mnem + " " + i.text, 0) + 1
                    body = [f'm.fault("untranslated instruction: {i.text}", {h(i.pc)}); return {h(i.pc)};']
                    kind = "end"
                    status = "blocked"
                if i.pc in data_sites:
                    root = data_sites[i.pc]
                    if not matches_reference(root, "instruction", i.text):
                        raise SystemExit(f"data-root {root['root_name']} at {i.pc:08x}: instruction changed")
                    old = root["reference"].lower() + "u"
                    occurrences = sum(b.count(old) for b in body)
                    if occurrences != 1:
                        raise SystemExit(f"data-root {root['root_name']} at {i.pc:08x}: expected one {old}, got {occurrences}")
                    policy = "enhanced_world_root" if root["root_name"] == "GAMEMODS" else "enhanced_scene"
                    if root["root_name"] in ("player_x widescreen movement", "player_y widescreen movement",
                                             "shoes_x widescreen movement", "shoes_y widescreen movement"):
                        policy = "enhanced_player_motion"
                    if root.get("root_policy") == "studio":
                        policy = "enhanced_studio"
                    new = f"({policy}(m) ? enhanced_data_address({old}) : {old})"
                    body = [b.replace(old, new, 1) if old in b else b for b in body]
                    data_patched.add(i.pc)
                pt = patches_pc.get(i.pc) or patches.get(note)
                if pt is not None:
                    if i.pc in patches_pc:
                        if not matches_reference(pt, "instruction", i.text):
                            raise SystemExit(f"patch point {pt['name']} at {i.pc:08x}: instruction changed")
                        explicit_patched.add(i.pc)
                    old = pt["reference_imm"].lower() + "u"
                    # "studio" points belong to the widened TV studio even when the
                    # writer runs on a native page (contestants for circuits 2 and 3
                    # are placed and scripted during the bonus tally).
                    guards = {
                        "scene": "enhanced_scene(m)",
                        "studio": "enhanced_studio(m)",
                        # Match SCRIPTPLAY's SNAKELST selector (ROBOATT.ASM:1180-1186).
                        "cobra_entrance": "enhanced_scene(m) && m.rw(0x010eb610u) == 2 && m.rw(0x010eb630u) == 7",
                    }
                    if pt.get("condition", "scene") not in guards:
                        raise SystemExit(f"patch point {pt['name']}: unknown condition")
                    guard = guards[pt.get("condition", "scene")]
                    new = f"({guard} ? {pt['enhanced_imm'].lower()}u : {old})"
                    k = next((j for j, b in enumerate(body) if old in b), None)
                    if k is None:
                        # 16-bit immediates are emitted as s16(decimal)
                        old = f"s16({int(pt['reference_imm'], 16)})"
                        new = f"s16({guard} ? {int(pt['enhanced_imm'], 16)} : {int(pt['reference_imm'], 16)})"
                        k = next((j for j, b in enumerate(body) if old in b), None)
                    if k is None and i.text.startswith("MOVK "):
                        # 5-bit MOVK constants are emitted as a plain decimal store.
                        old = f"={int(pt['reference_imm'], 16)}u;"
                        new = f"=({guard} ? {int(pt['enhanced_imm'], 16)}u : {int(pt['reference_imm'], 16)}u);"
                        k = next((j for j, b in enumerate(body) if old in b), None)
                    if k is None:
                        raise SystemExit(f"patch point {pt['name']} at {i.pc:08x}: {old} not in emitted code")
                    body = list(body)
                    body[k] = body[k].replace(old, new, 1)
                    patched.append(pt["name"])
                if i.pc in (0xffe03030, 0xffe03380, 0xffe035e0):
                    # INSOBJ and both successful OFREE returns (DELOBJ / KILOBJ).
                    line, event, reg = {0xffe03030: (1035, "Insert", 0),
                                        0xffe03380: (1107, "Retire", 0),
                                        0xffe035e0: (1153, "Retire", 2)}[i.pc]
                    if note != f"NDSP1.ASM:{line}":
                        raise SystemExit("Changed retail foreground object lifecycle")
                    body.insert(0, f"if (m.on_object) m.on_object(ObjectEvent::{event}, c.a[{reg}], 0);")
                    if event == "Insert":
                        # Presentation-only spawn anchor; no machine state changes.
                        body.insert(0, "m.object_inserted(c.a[0]);")
                        body.insert(0, "if (m.variants_active()) m.variant_object_inserted(c.a[0]);")
                if note in ("COLL2.ASM:375", "COLL2.ASM:382"):
                    if i.pc not in (0xffe55800, 0xffe55850):
                        raise SystemExit("Changed accepted collision dispatch")
                    body.insert(0, "if (m.on_object) m.on_object(ObjectEvent::Contact, c.a[8], c.a[0]);")
                if i.pc == 0xffe30980 and note == "SHOTS.ASM:628":
                    body.insert(0, "if (m.on_object) m.on_object(ObjectEvent::SmartBombStart, c.a[9], 0);")
                    body.insert(0, "if (m.enhanced) enhanced_chaser_smart_bomb(m, (c.a[9] >= 0x010003a0u && m.rw(c.a[9] + 0x150u) == 0x4102u) ? 1u : 0u);")
                if note in ("SHOTS.ASM:644", "SHOTS.ASM:654", "SHOTS.ASM:664", "SHOTS.ASM:674",
                            "SHOTS.ASM:683", "SHOTS.ASM:693", "SHOTS.ASM:703", "SHOTS.ASM:712", "SHOTS.ASM:722"):
                    body.insert(0, "if (m.on_object) m.on_object(ObjectEvent::SmartBombVictim, c.a[8], c.a[9]);")
                    body.insert(0, "if (m.variants_active()) m.variant_hook(1u);")   # GoldRushBomb cash
                    variant_victims += 1
                # One notification at the confirmed arm separation or eye blowout.
                wound_sites = {0xffef53f0: ("MUTOID.ASM:679>CREATE:301", 10),
                               0xffef5830: ("MUTOID.ASM:699>CREATE:301", 10),
                               0xfff252b0: ("RBOSS.ASM:1549", 8)}
                if i.pc in wound_sites:
                    owner, reg = wound_sites[i.pc]
                    if note != owner:
                        raise SystemExit("Changed retail machine wound owner")
                    body.insert(0, f"if (m.on_object) m.on_object(ObjectEvent::MachineWound, c.a[{reg}], 0);")
                if note in ("FATMAN.ASM:261", "FATMAN.ASM:388", "HULKS.ASM:1408"):
                    body.insert(0, "if (m.on_object) m.on_object(ObjectEvent::Blast, c.a[8], 0);")
                if i.pc == 0xffe0a440:  # PRCDSP after L_TIMER: once per dispatch pass
                    body.insert(0, "if (enhanced_combat(m)) enhanced_robot_wobble_tick(m);")
                if i.pc == 0xffe0ac50:  # GETPRC links the child, before its first wake.
                    if note != "MPROC.ASM:219":
                        raise SystemExit("Changed retail process allocation owner")
                    body.insert(0, "if (m.enhanced && c.a[1]==286) m.latch_shot_aim();")
                    body.insert(0, "if (m.enhanced && c.a[1]==276 && c.a[0]>=0x01086790u && c.a[0]<0x010dad90u) wb(m,c.a[0]+0x208u,0u);")
                if i.pc == 0xffe3f8d0:  # SETUP_DIR, the hunted player's position loaded, before GETXY
                    if i.text != "CALLA {L1}" or note != "HULKS.ASM:880":
                        raise SystemExit("Changed retail enemy seek owner")
                    body.insert(0, "if (m.enhanced && !m.xplayers.empty()) extra_players_seek(m);")
                if i.pc == 0xffe1f640:  # UPDATE_PLYRXY TSTDN, after both X-boundary checks
                    if i.text != "BTST 1h,A2":
                        raise SystemExit("Changed retail vertical walk test")
                    body.insert(0, "if (m.enhanced) m.side_doorway_lock();")
                if i.pc == 0xffe1f840:  # UPDATE_PLYRXY after both axis-boundary checks
                    if i.text != "MOVE A3,A5": raise SystemExit("Changed retail walk direction")
                    body.insert(0, "if (m.enhanced) m.analog_walk_facing();")
                if i.pc == 0xffe1ff50:  # STUFF_VEL, common normal/shoes write to both objects
                    if i.text != "MOVE A1,*A8({W1}),1":
                        raise SystemExit("Changed retail player velocity write")
                    body.insert(0, "if (m.enhanced) m.analog_velocity();")
                if i.pc == 0xffe00230:  # DCLIPL, before clipping and beam splitting
                    body.insert(0, "if (m.enhanced) m.queue_aimed_sprite();")
                if i.pc in (0xffed2b90, 0xffed2c20):
                    # POW1 ENCIRCLE uses the same orbit multiplier on both axes.
                    # A blade's first registered CHAINHIT opens its sweep until it flies off.
                    if i.text != "MOVK 5h,A0" or body.count("c.a[0]=5u;") != 1:
                        raise SystemExit(f"Changed blade orbit owner at {i.pc:08x}")
                    body = list(body)
                    body[body.index("c.a[0]=5u;")] = (
                        "c.a[0]=(enhanced_scene(m) && rb(m,c.a[13]+0x1a0u)) ? 7u : 5u;")
                if i.pc in sound_sites:
                    line, probe = sound_sites[i.pc]
                    if note != f"SOUNDS.ASM:{line}":
                        raise SystemExit(f"Changed sound loader at {i.pc:08x}: {note}")
                    body.insert(0, f"if (m.on_sound_probe) m.on_sound_probe({probe});")
                    sound_emitted.add(i.pc)
                if i.pc in aim_sites:
                    line, hook = aim_sites[i.pc]
                    if note != f"SHOTS.ASM:{line}":
                        raise SystemExit(f"Changed analog weapon owner at {i.pc:08x}: {note}")
                    body.insert(0, f"if (m.enhanced) {hook};")
                if i.pc in btof_sites:
                    if note != f"WAVES.ASM:{btof_sites[i.pc]}":
                        raise SystemExit(f"Changed BTOF owner at {i.pc:08x}: {note}")
                    body.insert(0, "if (m.enhanced) enhanced_release_offscreen_tiles(m);")
                if i.pc in flight_sites:
                    if (i.text, note) != flight_sites[i.pc]:
                        raise SystemExit(f"Changed reward flight owner at {i.pc:08x}: {i.text} [{note}]")
                    body = list(body)
                    body.insert(0, f"if (m.enhanced) {{ if (const u32 fr = enhanced_skip_reward_flight(m, {h(i.pc)})) "
                                "{ c.cyc += 1; return m.boundary(fr); } }")
                    flight_emitted.add(i.pc)
                if i.pc in bonus_skip_sites:
                    exp_text, exp_addr = bonus_skip_sites[i.pc]
                    if (i.text != exp_text or len(i.ops) != 2 or i.ops[0].kind != "ABS" or
                            i.ops[0].value != exp_addr or i.ops[1].reg != "A0"):
                        raise SystemExit(f"Changed bonus results skip owner at {i.pc:08x}: {i.text}")
                    body = list(body)
                    body.insert(0, "if (m.enhanced && m.bonus_skip_enabled) { if (const u32 sr = enhanced_bonus_results_skip(m)) "
                                "{ c.cyc += 5; return m.boundary(sr); } }")
                    bonus_skip_emitted.add(i.pc)
                if i.pc in variant_sites:
                    site = variant_sites[i.pc]
                    if i.text != site[0] or (site[1] is not None and note != site[1]):
                        raise SystemExit(f"Changed retail variant owner at {i.pc:08x}: {i.text} [{note}]")
                    body = list(body)
                    if len(site) > 2:
                        k = [j for j, b in enumerate(body) if site[2] in b]
                        if len(k) != 1:
                            raise SystemExit(f"variant site {i.pc:08x}: expected one '{site[2]}'")
                        body.insert(k[0] + 1, f"if (m.variants_active()) m.variant_hook({h(i.pc)});")
                    else:
                        vcond = "(m.variants_active() || m.enhanced)" if i.pc == 0xffe36510 else "m.variants_active()"
                        hook = (f"if ({vcond}) {{ if (const u32 vr = m.variant_hook({h(i.pc)})) "
                                "{ c.cyc += 1; return m.boundary(vr); } }")
                        body.insert(1 if i.pc in variant_after_aim else 0, hook)
                    variant_emitted.add(i.pc)
                if i.pc in balance_hooks:
                    rule = balance_hooks[i.pc]
                    if not matches_reference(rule, "instruction", i.text) or not matches_reference(rule, "operands", [[o.kind,o.reg,o.value] for o in i.ops]):
                        raise SystemExit(f"balance instruction changed at {i.pc:08x}")
                    body = list(body)
                    if rule.get("policy") == "mutoid_lineup_parent":
                        body.insert(0, "if (m.enhanced && !enhanced_mutoid_lineup_parent(m)) { c.cyc += 3; return m.boundary(0xffef8740u); }")
                    elif rule.get("policy") == "mutoid_wall_action":
                        # Before MOVB stores the chosen MACTION; A0 still holds it.
                        if note != "MUTOID.ASM:2109": raise SystemExit("Changed Mutoid action dispatch")
                        body.insert(0, "if (m.enhanced) m.mutoid_wall_action();")
                    elif rule.get("policy") == "mutoid_jerk_replan":
                        # SKPLYR's jerk loop ends by zeroing the tank velocity. If that
                        # lands inside an MDN/MUP timer the tank stands still for the
                        # rest of it. Expire the timer so the AI picks a new action.
                        if note != "MUTOID.ASM:353": raise SystemExit("Changed Mutoid jerk release")
                        body.insert(0, "if (m.enhanced) m.ww(0x010f2e40u, 1);")
                    elif rule.get("policy") == "wall_ding_onto_wall":
                        # REGEXPNO entry: A8 is the stopped projectile, A10 the
                        # SCRTSTG wall. Presentation only: the object is neutral,
                        # M_NOCOLL and motionless for the rest of its life.
                        if note != "SHOTS.ASM:1778": raise SystemExit("Changed wall ding owner")
                        body.insert(0, "if (enhanced_scene(m) && (c.a[10] == 1u || c.a[10] == 2u)) "
                                    "m.ww(c.a[8] + 0x70u, u16(m.rw(c.a[8] + 0x70u) + (c.a[10] == 1u ? -10 : 10)));")
                    elif rule.get("policy") == "grenade_side_wall_detonate":
                        # Z1: A0 is SCRTSTG wall 1 (left) or 2 (right) and the toss is not
                        # vertical. Widescreen detonates at the wall face (BLWUP) instead of
                        # setting SLIDEX, so the blast is not thrown back into the room.
                        if note != "SHOTS.ASM:1348": raise SystemExit("Changed grenade side-wall owner")
                        body.insert(0, "if (m.enhanced && enhanced_scene(m)) { c.cyc += 1; return m.boundary(0xffe35bb0u); }")
                    elif rule.get("policy") == "tank_reaction_parent":
                        body.insert(0, "if (m.enhanced && !enhanced_tank_reaction_parent(m)) { c.cyc += 3; return m.boundary(0xffe0a5f0u); }")
                    elif rule.get("policy") == "coop_cobra_threshold":
                        # Adjust this unique COBRAKIL read before MOVE sets flags.
                        # STATUS3 retains the retail co-op branch and difficulty;
                        # the later head-hit comparison still owns the finish.
                        load = "rf(m,0x010de340u,0)"
                        line = next(j for j,b in enumerate(body) if load in b)
                        body[line] = body[line].replace(load,
                            "(enhanced_scene(m) && m.rw(0x010eb610u) == 2 && "
                            "m.rw(0x010eb630u) == 7 && m.rw(0x010ee600u) == 3 ? "
                            f"u32(u64({load}) * 7 / 8) : {load})")
                    elif rule.get("policy") == "solo_cobra_threshold":
                        # Only the solo path executes SUBI 250. CMP consumes A1
                        # next; keep the original SUBI flags and guest cycles.
                        line = next(j for j,b in enumerate(body) if b.startswith("c.cyc +="))
                        body.insert(line, "if (enhanced_scene(m) && m.rw(0x010eb610u) == 2 && "
                                    "m.rw(0x010eb630u) == 7) c.a[1] = c.a[1] * 4 / 5;")
                    elif rule.get("policy") == "franim_enhanced_script":
                        # FRANIM rejects scripts below ROM. Widescreen shoot scripts
                        # live in the native enhancement copy; compare such a pointer
                        # as its original ROM address so flags and cycles stay retail.
                        if note != "UTIL.ASM:1387": raise SystemExit("Changed FRANIM script guard")
                        old = "u32 a=c.a[9],"
                        line = next(j for j,b in enumerate(body) if old in b)
                        body[line] = body[line].replace(old,
                            "u32 a=(m.enhanced && c.a[9]>=0xff000000u && c.a[9]<0xff800000u) ? "
                            "c.a[9]+0x00800000u : c.a[9],")
                    elif rule.get("policy") == "continue_score_penalty":
                        # P1GAMEDI/P2GAMEDI entry: once per buy-in, after the retail
                        # score retain/clear decision. RAM-only; flags/cycles retail.
                        pdata = int(rule["player_data"], 16)
                        if pdata not in (0x01086220, 0x010863e0):
                            raise SystemExit(f"continue penalty at {i.pc:08x}: unknown player data")
                        body.insert(0, f"if (m.enhanced) enhanced_continue_penalty(m, {h(pdata)});")
                    elif rule.get("policy") == "kill_points_half":
                        # Enemy kill award: A1 holds the BCD amount for CALLA SCRADD2.
                        # Halve it before the call while no boss is active; the call,
                        # flags and cycles stay retail. A8 (the dying enemy object) lets a
                        # Widescreen player 3/4 hit claim the award (extra_players_take_award).
                        # "owner", not "source": the installer kit strips descriptive keys such as "source".
                        if note != rule.get("owner") or i.text != "CALLA {L1}" or i.ops[0].value != 0xffe29aa0:
                            raise SystemExit(f"Changed SCRADD2 kill award at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced) c.a[1] = enhanced_kill_award(m, c.a[1], c.a[2], c.a[8]);")
                    elif rule.get("policy") == "wave_start_skill":
                        # ROBO GOTIT after the wave copy into WAVE_RAM (the MOVI that opens the
                        # on-screen pass): wave scale and room baseline. RAM-only; the MOVI, flags
                        # and cycles stay retail. Checked by address: the code map's ROBO.ASM:1250
                        # note sits on the pre-copy MOVI at ffe187b0, where WAVE_RAM is still clear
                        # (the rule ran there until 8 December 2026 and scaled nothing).
                        if i.pc != 0xffe18830 or i.text != "MOVI {L1},A0" or i.ops[0].value != 0x010ddef0:
                            raise SystemExit(f"Changed GOTIT wave copy at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced) enhanced_wave_start(m);")
                    elif rule.get("policy") == "encore_season":
                        # WAVES circuit advance after INC CIRCUIT: Widescreen loops to
                        # circuit 1 (season 2+) instead of the end-of-game path.
                        if i.text != "CMPI {~W1},A0" or i.ops[0].value != 3:
                            raise SystemExit(f"Changed circuit advance at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced && c.a[0] == 3) { enhanced_encore(m); c.a[0] = 0; }")
                    elif rule.get("policy") == "room_clear_skill":
                        # ENDWAVE DRW_ARW entry: once per cleared room. RAM-only.
                        if note != "ENDWAVE.ASM:127" or i.text != "CLR A0":
                            raise SystemExit(f"Changed DRW_ARW entry at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced) enhanced_room_clear(m);")
                    elif rule.get("policy") == "fair_contact_box":
                        # KILL_PLYR's player re-test (SHORT_PLYR / SHORT2). Widescreen
                        # combat decides the hit natively and leaves through the
                        # retail SETC/CLRC exits; KILL_PLYR saves every clobbered register.
                        kinds = {0: ("COLL2.ASM:254", 0xffe55410, 0xffe55430),
                                 1: ("COLL2.ASM:232", 0xffe55010, 0xffe55430)}
                        kind = rule.get("kind")
                        if kind not in kinds or note != kinds[kind][0] or \
                                int(rule["hit_pc"], 16) != kinds[kind][1] or int(rule["miss_pc"], 16) != kinds[kind][2]:
                            raise SystemExit(f"Changed KILL_PLYR contact re-test at {i.pc:08x}")
                        body.insert(0, f"if (enhanced_combat(m)) {{ c.cyc += 12; return m.boundary("
                                       f"enhanced_contact_hit(m, {kind}) ? {h(kinds[kind][1])} : {h(kinds[kind][2])}); }}")
                    elif rule.get("policy") == "swarm_gang_boost":
                        kind = rule.get("kind")
                        if kind not in (6, 10, 16) or i.text != "CALLA {L1}" or i.ops[0].value != 0xffe06df0:
                            raise SystemExit(f"Changed swarm RANGRAND site at {i.pc:08x}")
                        body.insert(0, f"if (enhanced_combat(m)) enhanced_swarm_boost(m, {kind});")
                    elif rule.get("policy") == "chaser_rlse_tick":
                        if i.text != "MOVI {L1},A0" or i.ops[0].value != 0x010ddef0:
                            raise SystemExit(f"Changed OVERLORD RLSE site at {i.pc:08x}")
                        body.insert(0, "if (enhanced_combat(m)) enhanced_chaser_rlse_tick(m);")
                    elif rule.get("policy") == "chaser_door_override":
                        if note != "CHASER.ASM:146" or i.text != "MOVE A0,A8":
                            raise SystemExit(f"Changed STRT_CHSR door site at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced) enhanced_chaser_door_override(m);")
                    elif rule.get("policy") == "chaser_init_hp":
                        if note != "CHASER.ASM:164" or i.text != "INC A10":
                            raise SystemExit(f"Changed STRT_CHSR post-CREATE site at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced) enhanced_chaser_init_hp(m);")
                    elif rule.get("policy") == "chaser_hit_damage":
                        if note != "CHASER.ASM:75" or i.text != "MOVI {L1},A0":
                            raise SystemExit(f"Changed HIT_CHSR damage site at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced) { if (const u32 cr = enhanced_chaser_hit(m)) { c.cyc += 2; return m.boundary(cr); } }")
                    elif rule.get("policy") == "chaser_skip_again":
                        if note != "CHASER.ASM:111" or i.text != "CLR A1":
                            raise SystemExit(f"Changed KCHS1 AGAIN site at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced && enhanced_chaser_skip_again(m)) { c.cyc += 1; return m.boundary(0xffec1140u); }")
                    elif rule.get("policy") == "chaser_blocks_clear":
                        if i.text != "JREQ {REL}":
                            raise SystemExit(f"Changed ENDWAVE GO1 JREQ site at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced && cond(c,10) && enhanced_chaser_blocks_clear(m)) { c.cyc += 2; return m.boundary(0xffec7340u); }")
                    elif rule.get("policy") == "chaser_disable_post_clear":
                        if note != "ENDWAVE.ASM:537" or i.text != "MOVE @{L1},A0,0" or i.ops[0].value != 0x010eb610:
                            raise SystemExit(f"Changed ENDWAVE DOCHS entry site at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced) { c.cyc += 3; return m.boundary(0xffe0a5f0u); }")
                    elif rule.get("policy") == "chaser_halt_pause":
                        if note != "CHASER.ASM:226" or i.text != "JREQ {REL}":
                            raise SystemExit(f"Changed CHASER LPTP JREQ site at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced && cond(c,10) && m.rw(0x010eb7f0u) != 0) { c.cyc += 1; return m.boundary(0xffec19c0u); }")
                    elif rule.get("policy") == "chaser_post_knockback":
                        if note != "CHASER.ASM:253" or i.text != "MOVB *A13({W1}),A1":
                            raise SystemExit(f"Changed CHASER LPO knockback site at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced) enhanced_chaser_tick(m);")
                    elif rule.get("policy") == "chaser_tune_vel":
                        if note != "CHASER.ASM:268" or i.text != "MOVE A5,*A8({W1}),1":
                            raise SystemExit(f"Changed CHASER PLTLINE velocity site at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced) enhanced_chaser_tune_vel(m);")
                    elif rule.get("policy") == "enemy_speed_scale":
                        if i.text != "MOVE A1,*A13({W1}),1":
                            raise SystemExit(f"Changed DO_DIFF HSPD store at {i.pc:08x}")
                        body.insert(0, "if (enhanced_combat(m)) enhanced_enemy_speed(m);")
                    elif rule.get("policy") == "tank_shot_default_velocity":
                        if note != "TANK.ASM:1563" or i.text != "CLR A5":
                            raise SystemExit(f"Changed TANK CBALL velocity site at {i.pc:08x}")
                        body.insert(0, "if (m.enhanced) enhanced_tank_shot_velocity(m);")
                    elif rule.get("policy") == "snake_spawn_cap":
                        if i.text != "MOVE @{L1},A0,0" or i.ops[0].value != 0x010f4a00:
                            raise SystemExit(f"Changed SPWN_SNK entry site at {i.pc:08x}")
                        body.insert(0, "if (enhanced_combat(m) && enhanced_snake_spawn_blocked(m)) { c.cyc += 7; return m.boundary(0xfff45c20u); }")
                    elif rule.get("policy") == "robot_fold_circl":
                        period = rule.get("period")
                        next_pc = int(rule["next_pc"], 16)
                        if period not in (2, 3) or i.text != "CALLA {L1}" or i.ops[0].value != 0xffe0aba0:
                            raise SystemExit(f"Changed ROBOTS CREATE CIRCL site at {i.pc:08x}")
                        body.insert(0, f"if (enhanced_combat(m)) {{ enhanced_robot_fold_circl(m, {period}u); c.cyc += 4; return m.boundary({h(next_pc)}); }}")
                    else:
                        raise SystemExit(f"Unknown enhanced balance policy at {i.pc:08x}: {rule.get('policy')}")
                    balance_patched.add(i.pc)
                if i.pc in scene_sites:
                    store = scene_sites[i.pc]["store_cpp"]
                    if body.count(store) != 1:
                        raise SystemExit(f"scene-write at {i.pc:08x}: expected one exact store")
                    body = list(body)
                    body.insert(body.index(store) + 1, "sync_scene_bounds(m);")
                    hook = scene_sites[i.pc].get("hook")
                    if hook is not None:
                        # Enhanced-only follow-up owned by scene.hpp (validated name).
                        if hook not in ("close_orphan_buyin_window",):
                            raise SystemExit(f"scene-write at {i.pc:08x}: unknown hook {hook}")
                        body.insert(body.index(store) + 2, f"{hook}(m);")
                    scene_patched.add(i.pc)
                # BAKMODS changes page ownership without a GAMSTATE write.
                # Refresh only after the complete32-bit retail store, preserving
                # custom windows and all reference-profile state/cycle counts.
                if (i.mnem == "MOVE" and len(i.ops) == 3 and
                        i.ops[1].kind == "ABS" and i.ops[1].value == 0x010dd4e0 and
                        i.ops[2].value == 1):
                    stores = [j for j,b in enumerate(body) if b.startswith("wf(m,0x010dd4e0u,")]
                    if len(stores) != 1:
                        raise SystemExit(f"background-write at {i.pc:08x}: expected one full store")
                    body = list(body)
                    body.insert(stores[0]+1, "sync_scene_bounds(m);")
                chunk_recs.append((i.pc, label_line, cov_line, list(body), i.pc + i.words * 16))
                index_rows.append(f"{i.pc:08x},{i.text},{note},{name},{status}")
            fast_runs += emit_chunk_instructions(lines, chunk_recs, pcs)
            last = ch[-1]
            lines.append(f"  return {h(last.pc + last.words * 16)};")
            lines.append("}")
        lines.append("} // namespace stv::gsp")
        with open(os.path.join(OUT, f"l8_chunk_{fi:03d}.cpp"), "w", newline="\n") as f:
            f.write("\n".join(lines) + "\n")
    if explicit_patched != set(patches_pc):
        missing = sorted(set(patches_pc) - explicit_patched)
        raise SystemExit("unresolved explicit geometry patch sites: " + ", ".join(f"{pc:08x}" for pc in missing))
    if data_patched != set(data_sites):
        missing = sorted(set(data_sites) - data_patched)
        raise SystemExit("unresolved enhancement data-root sites: " + ", ".join(f"{pc:08x}" for pc in missing))
    print(f"native enhancement data roots applied: {len(data_patched)}")
    if scene_patched != set(scene_sites):
        raise SystemExit("unresolved enhancement scene-write sites")
    if sound_emitted != set(sound_sites):
        raise SystemExit("unresolved sound loader probe sites")
    if flight_emitted != set(flight_sites):
        raise SystemExit(f"unbound reward flight sites: {sorted(hex(x) for x in set(flight_sites)-flight_emitted)}")
    if bonus_skip_emitted != set(bonus_skip_sites):
        raise SystemExit(f"unbound bonus skip sites: {sorted(hex(x) for x in set(bonus_skip_sites)-bonus_skip_emitted)}")
    if variant_emitted != set(variant_sites) or variant_victims != 9:
        missing = sorted(set(variant_sites) - variant_emitted)
        raise SystemExit("unresolved weapon variant sites: " + ", ".join(f"{pc:08x}" for pc in missing) +
                         f" (smart-bomb victims {variant_victims})")
    print(f"weapon variant sites applied: {len(variant_emitted)} + {variant_victims} smart-bomb victims")
    print(f"native scene-bound refresh sites applied: {len(scene_patched)}")
    # dispatch
    d = ['// GENERATED by tools/gsp2cpp/emit.py. Private: do not redistribute.', '#include "stv/gsp/ops.hpp"',
         "#include <algorithm>", "namespace stv::gsp {"]
    for s, e, n in fn_names:
        d.append(f"u32 {n}(Machine&, u32);")
    d.append(f"u8 l8_cov[{len(index_rows)}];")
    d.append(f"const u32 l8_cov_count = {len(index_rows)};")
    d.append("namespace { struct Range { u32 lo, hi; ChunkFn fn; };")
    d.append("const Range ranges[] = {")
    for s, e, n in fn_names:
        d.append(f"  {{{h(s)}, {h(e)}, &{n}}},")
    d.append("};")
    d.append("struct FlatDispatch { u16 idx[0x20000]{}; FlatDispatch() {")
    d.append("  for (u32 i = 0; i < u32(std::size(ranges)); ++i) {")
    d.append("    if (ranges[i].lo < 0xffe00000u) continue;")
    d.append("    const u64 lo = (u64(ranges[i].lo) - 0xffe00000ull) >> 4;")
    d.append("    const u64 hi_addr = ranges[i].hi ? u64(ranges[i].hi) : 0x100000000ull;")
    d.append("    const u64 hi = (hi_addr - 0xffe00000ull) >> 4;")
    d.append("    for (u64 w = lo; w < hi && w < 0x20000ull; ++w) idx[w] = u16(i + 1);")
    d.append("  }")
    d.append("} };")
    d.append("const FlatDispatch k_flat;")
    d.append("} // namespace")
    d.append("ChunkFn l8_chunk_for(u32 pc) {")
    d.append("  if (pc >= 0xffe00000u && (pc & 0xfu) == 0u) {")
    d.append("    const u16 slot = k_flat.idx[(pc - 0xffe00000u) >> 4];")
    d.append("    return slot ? ranges[slot - 1].fn : nullptr;")
    d.append("  }")
    d.append("  auto it = std::upper_bound(std::begin(ranges), std::end(ranges), pc, [](u32 p, const Range& r) { return p < r.lo; });")
    d.append("  if (it == std::begin(ranges)) return nullptr; --it; return pc < it->hi ? it->fn : nullptr; }")
    d.append("} // namespace stv::gsp")
    with open(os.path.join(OUT, "l8_dispatch.cpp"), "w", newline="\n") as f:
        f.write("\n".join(d) + "\n")
    with open(os.path.join(OUT, "l8_translation_index.csv"), "w", newline="\n") as f:
        f.write("l8_address,instruction,source,chunk,status\n" + "\n".join(index_rows) + "\n")
    print(f"patch points applied: {len(patched)}")
    print(f"register-only fast-path runs: {fast_runs}")
    print(f"{len(starts)} instructions in {len(chunks)} chunks / {len(files)} files; "
          f"{sum(unsupported.values())} blocked in {len(unsupported)} forms")
    if balance_patched != set(balance_hooks):
        raise SystemExit("unexecuted balance hook binding")
    for k, v in sorted(unsupported.items(), key=lambda x: -x[1])[:30]:
        print("  blocked", v, k)


if __name__ == "__main__":
    main()
