#!/usr/bin/env python3
"""Make the PSP build tree: copy the decomp's src/ and include/ to build/tree/ with mechanical rewrites for the
PSP compiler (the decomp itself stays untouched, so it can follow upstream), then lay port/ overrides on top.

Rewrites (all behaviour-neutral on the PSP):
  * register pins  `register T x asm("r31")` / asm("fr12") - the decomp's register-allocation hints for the original
    compiler - are dropped;
  * the SDK's `asm volatile("fabs %0,%1" ...)` becomes __builtin_fabsf;
  * the `frsqrte` estimate in libc/math.h's sqrtf becomes an exact 1/sqrt (the Newton steps that follow stay).
Overrides: port/include/<path> replaces include/<path>, port/src/<path> replaces src/<path> (hand-ported files, e.g.
PowerPC assembly units). Only changed files are rewritten, so make rebuilds what changed.

usage: prep.py [--root RE4_PSP_DIR]"""
import argparse
import os
import re
import shutil
import sys

PIN = re.compile(r'(\b[A-Za-z_][A-Za-z_0-9]*(?:\s*\[[^\]]*\])?)\s*(?:asm|__asm__)\s*\(\s*"(?:r|fr|f)\d+"\s*\)')
FABS = re.compile(r'asm\s+volatile\s*\(\s*"fabs\s+%0\s*,\s*%1"\s*:\s*"=f"\s*\(\s*(\w+)\s*\)\s*:\s*"f"\s*\(\s*(\w+)\s*\)\s*\)\s*;')
FRSQRTE = re.compile(r'asm\s*\(\s*"frsqrte\s+%0\s*,\s*%1"\s*:\s*"=f"\s*\(\s*(\w+)\s*\)\s*:\s*"f"\s*\(\s*(\w+)\s*\)\s*\)\s*;')
EMPTY_ASM = re.compile(r'(?:asm|__asm__)[ \t]*(?:volatile[ \t]*|__volatile__[ \t]*)?\([ \t]*""[ \t]*(?::[^;\n]*)?\)')
def _asm_operands(part):
    """'"=r"(x), "0"(a + b)' -> [('=r', 'x'), ('0', 'a + b')] (balanced parentheses)"""
    ops, i = [], 0
    while True:
        m = re.compile(r'\s*"([^"]*)"\s*\(').match(part, i)
        if not m:
            return ops
        depth, j = 1, m.end()
        while depth and j < len(part):
            depth += {"(": 1, ")": -1}.get(part[j], 0)
            j += 1
        ops.append((m.group(1), part[m.end():j - 1].strip()))
        i = j
        while i < len(part) and part[i] in " \t,":
            i += 1


UNTIED_ASM = []                                   # empty asms whose outputs are not tied to an input (reported)


def empty_asm(m):
    """The decomp's empty asm statements are register-allocation hints for matching. Most do nothing (memory "=m",
    read-modify "+r", inputs only); an output tied to an input ("=r"(x) : "0"(y)) is the assignment x = y, which the
    original code relies on (motion.cpp MotionHokan: pm = p->prevMat)."""
    body = m.group(0)
    i = body.index('""') + 2
    rest = body[i:body.rindex(")")]
    parts = [p for p in _split_colons(rest)]
    outs = _asm_operands(parts[1]) if len(parts) > 1 else []
    ins = _asm_operands(parts[2]) if len(parts) > 2 else []
    stmts = []
    for k, (con, expr) in enumerate(outs):
        if "=" not in con or "m" in con:
            continue
        tie = [e for c, e in ins if c == str(k)]
        if tie:
            stmts.append("%s = %s" % (expr, tie[0]))
        else:
            UNTIED_ASM.append(body)
    return "(" + ", ".join(stmts) + ")" if stmts else "(void)0"


def _split_colons(s):
    """split asm operand sections at top-level ':'"""
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        if ch == ":" and depth == 0:
            out.append(cur)
            cur = ""
        else:
            cur += ch
    out.append(cur)
    return out


SECTION_ASM = re.compile(r'^\s*asm\s*\(\s*"\s*\.section[^"]*"\s*\)\s*;', re.M)
# GQR setup (main.cpp / scheduler.cpp): li 3,N; oris 3,3,N; mtspr 912+N,3 ... for the paired-single loads
GQR_ASM = re.compile(r'asm\s*(?:volatile\s*)?\(\s*"li 3, \d+\\n"(?:\s*"[^"]*")*\s*:\s*:\s*:\s*"r3"\s*\)\s*;')
# paired-single quantized load / store of one value: qr2 = u8, qr3 = u16, qr4 = s8, qr5 = s16 (GQR setup), scale 0
QT = {"2": "u8", "3": "u16", "4": "s8", "5": "s16"}
PSQ_L_EXPR = re.compile(r'\(\{\s*f32 (\w+);\s*asm volatile\("psq_l %0,0\(%1\),1,(\d)"\s*:\s*"=f"\(\1\)\s*:\s*"b"\((\w+)\)(?:\s*:\s*"memory")?\);\s*\1;\s*\}\)')
PSQ_L_TO = re.compile(r'asm volatile\("psq_l %0,0\(%1\),1,(\d)"\s*:\s*"=f"\((\w+)\)\s*:\s*"b"\((\w+)\)(?:\s*:\s*"memory")?\)')
PSQ_ST = re.compile(r'asm volatile\("psq_st %0,0\(%1\),1,(\d)"\s*:\s*:\s*"f"\((\w+)\),\s*"b"\((\w+)\)(?:\s*:\s*"memory")?\)')
EXTS = (".c", ".cpp", ".h", ".hpp", ".inc")


def _st(m):
    t = QT[m.group(1)]
    lim = {"u8": (0, 255), "u16": (0, 65535), "s8": (-128, 127), "s16": (-32768, 32767)}[t]
    v = m.group(2)
    return ('(*(%s *)(%s) = (%s)((%s) < %d.0f ? %d : (%s) > %d.0f ? %d : (int)(%s)))'
            % (t, m.group(3), t, v, lim[0], lim[0], v, lim[1], lim[1], v))


# GX write-gather pipe stores -> re4_wg (psp_prelude.h: appends big-endian bytes to the GX glue's vertex capture)
WGFIFO = re.compile(r'\bGXWGFifo\s*->\s*')


# big-endian byte views: union { u16 / u32 word; struct { u8 a; u8 b; ... }; } -> the byte members in reverse order, so
# each name still means the same byte of the word on the little-endian PSP (G_ROOM_ID = stage << 8 | room, ...)
BYTE_VIEW = re.compile(r'(union\s*\{\s*(?:u16|s16|u32|s32)\s+\w+;[^{}]*?struct\s*\{)([^{}]*)(\})')
BYTE_MEMBER = re.compile(r'^\s*(?:u8|s8)\s+\w+;.*$', re.M)


def _byte_view(m):
    word = 2 if re.search(r'union\s*\{\s*[us]16', m.group(1)) else 4
    lines = [l for l in m.group(2).split('\n') if l.strip()]
    if len(lines) != word or not all(BYTE_MEMBER.match(l) for l in lines):
        return m.group(0)
    return m.group(1) + '\n' + '\n'.join(reversed(lines)) + '   // PSP port: little-endian byte order\n' + \
        re.match(r'\n*([ \t]*)', m.group(2).rsplit('\n', 1)[-1] or '').group(1) + m.group(3)


# `(u32) p - 0x80000000 <= 0x02FFFFFF` (local VALID_PTR copies): the GameCube RAM window -> PSP RAM (psp_prelude.h)
GC_RANGE = re.compile(r'\(u32\) ?(\([\w>.-]+\)|[\w>.-]+) - 0x80000000 (<=|>) 0x02FFFFFF')


# `new (p) T()`: C++98 (the GameCube compilers) only runs T's constructor; GCC value-initialises, zero-filling a T
# without a user-provided constructor first (cEm10: wipes the subArc em.cpp sets before EmInitFunc). `new (p) T`
PLACEMENT_NEW = re.compile(r'(new \([^()]*(?:\([^()]*\))?[^()]*\) *[A-Za-z_]\w*)\(\)')


# u32 variables holding "a pointer (bit31 set on the GameCube) or an offset": the sign test becomes "a PSP RAM
# address?" (re4_s32p, psp_prelude.h): the motion key table's relocated flag. (Ordering-table tags are not this:
# libgpu.cpp's AddPrim sets their bit 31 explicitly, see below.)
S32P = {"src/game/motion.cpp": ["tbl[0]"], "src/game/cam_motion.cpp": ["tbl[0]"]}


# files whose byte unions read little-endian data streams (port/tools/conv.py output): no byte-order flip
BYTE_VIEW_NATIVE = {"src/game/motion.cpp"}


def rewrite(text, rel=""):
    n = 0
    text, k = PIN.subn(r'\1', text); n += k
    text, k = FABS.subn(r'\1 = __builtin_fabsf(\2);', text); n += k
    text, k = FRSQRTE.subn(r'\1 = 1.0 / __builtin_sqrt((double)(\2));', text); n += k
    text, k = EMPTY_ASM.subn(empty_asm, text); n += k
    text, k = SECTION_ASM.subn('', text); n += k
    text, k = GQR_ASM.subn('/* PSP: no GQR setup (paired-single loads are plain casts) */', text); n += k
    text, k = PSQ_L_EXPR.subn(lambda m: '((f32)*(const %s *)(%s))' % (QT[m.group(2)], m.group(3)), text); n += k
    text, k = PSQ_L_TO.subn(lambda m: '(%s = (f32)*(const %s *)(%s))' % (m.group(2), QT[m.group(1)], m.group(3)), text); n += k
    text, k = PSQ_ST.subn(_st, text); n += k
    text, k = WGFIFO.subn('re4_wg.', text); n += k
    text, k = PLACEMENT_NEW.subn(r'\1', text); n += k
    text, k = GC_RANGE.subn(lambda m: '(u32) %s - RE4_PTR_LO %s RE4_PTR_HI - RE4_PTR_LO' % (m.group(1), m.group(2)), text); n += k
    if rel.replace(os.sep, "/") not in BYTE_VIEW_NATIVE:
        text, k = BYTE_VIEW.subn(_byte_view, text); n += k
    return text, n


# GameCube fixed addresses (port/src/psp/gcram.cpp): the memory-map constants -> RE4_GC(...) in these files only
GC_WINDOW = ["0x80350000", "0x80360000", "0x80370000", "0x803F0000", "0x80460000", "0x80578000", "0x807AC000",
             "0x807EC000", "0x80904000", "0x80974000", "0x817F4000", "0x816D3100", "0x817D3EE0", "0x80400000"]
GC_WINDOW_FILES = {"src/game/" + f for f in ("dvd.cpp", "game.cpp", "main_mem.cpp", "main_sub.cpp", "player.cpp",
                                              "read.cpp", "snd.cpp", "exception.cpp")}
GC_ADDR = re.compile(r'\b(%s)\b' % "|".join(GC_WINDOW), re.I)
LOWMEM = re.compile(r'\(OSLowMem\s*\*\)\s*0x80000000\b')
# `(s32) x < 0` / `>= 0` ...: re4_s32 (psp_prelude.h) keeps the meaning for numbers and asks "a real address?" for pointers
SIGN = re.compile(r'\((?:s32|int|long|signed int)\)\s*(\((?:[^()]|\([^()]*\))*\)|[A-Za-z_]\w*(?:(?:->|\.)\w+|\[[^\]]*\])*)\s*(<|>=|<=|>)\s*0\b(?![.xX\d])')


# Sound off (RE4 Lite cut): the 58 sound entry points the rest of the game calls (port/tools/sound_api.txt) return
# at once while re4_sound_off is set, with the "done / nothing" answer their callers wait for; the archive reader
# skips every sound block. Internal sound code then never runs (the audio interrupt never fires with the glue).
SOUND_API = [l.strip() for l in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "sound_api.txt")) if l.strip()]
SOUND_RET = {"SndEndCheck": "1", "SndStrStatusCk": "((status) & 2) ? 1 : 0", "SndEmDataReadCheck": "-1",
             "SndBgmDataReadCheck": "-1", "SndStatDisp": "1"}   # SndStatDisp: gameDoordemo waits for 1 (room change)
SOUND_DEF = re.compile(r'^([A-Za-z_][\w \*]*?)\b(%s)\s*\(([^;{}]*)\)\s*\n\{' % "|".join(map(re.escape, SOUND_API)), re.M)


# Sound on (sound.txt next to the EBOOT: re4_sound_off = 0): the sampled-SE entry points run the game's own code on the
# AX/MIX shim (port/glue/snd.c, sceSasCore). Music, streams and the door-SE file are not converted for the PSP yet: those
# entry points stay stubbed (re4_snd_nomus = 1) with the same "done / nothing" answers.
SOUND_NOMUS = {"SndBgmDataReadCheck", "SndRoomBgmLoad", "SndRoomBgmMuteAll", "SndRoomBgmStart", "SndRoomBgmStartCheck",
               "SndRoomBgmStop", "SndRoomBgmVolReset", "SndRoomBgmVolSet", "SndDoorSeLoad", "SndStatDisp"}   # sequenced BGM (bio4midi), door SE
# Streamed music (bgm/bio4bgm + bio4evt: ATRAC3 files, port/glue/snd.c music player): these run the game's own code only
# when re4_snd_str is set (sound.txt and the ATRAC3 module loaded); the stream state machine (snd_str1.cpp) stays, only its
# DVD / ARAM / AX voice plumbing is replaced (PATCHES snd_str*.cpp).
SOUND_STR = {"SndBgmTblInit", "SndBgmTblSet", "SndBgmTblSetDisable", "SndBgmTblSetEnable", "SndRoomStrStart",
             "SndRoomStrStartCheck", "SndRoomStrStop", "SndRoomStrVolReset", "SndRoomStrVolSet", "SndStrReq",
             "SndStrStatusCk", "SndStrVolReset", "SndStrVolSet", "SndEventStrStop"}
SND_SE_INIT = ("u32 adr; int i, r, len; pSnd = &Snd; ARInit(aram_buf, 3); ARAlloc(0x6FC000); ARQInit(); memclr_asm(pSnd, sizeof(SND_WORK)); "
               "adr = SND_DATA_TOP; ARAM_FREE_BASE = 0x800000; "
               "if (re4_snd_str) { r = DvdRead(0, (void*) adr, 0, 0, 0, 0x11, __FILE__, __LINE__); str_flag = Dvd.ReadCheck(r, &len, 0, 0) > 0; "
               "for (i = 0; i < 2; i++) { SndMem.str_file[i] = (SndStrFile*) (SND_DATA_TOP + ((u32*) SND_DATA_TOP)[i]); Snd_str_blk_init(i, SndMem.str_file[i]); } "
               "adr += ALIGN32(len); SndMem.bgm_tbl = (SndBgmTbl*) adr; r = DvdRead(0x6A, (void*) adr, 0, 0, 0, 0x11, __FILE__, __LINE__); "
               "Dvd.ReadCheck(r, &len, 0, 0); adr += ALIGN32(len); } "
               "SndMem.blk_mram[0] = (u8*) adr; SndMem.blk_mram[1] = SndMem.blk_mram[0] + 0x4000; "
               "SndMem.blk_mram[2] = SndMem.blk_mram[1] + 0x4000; SndMem.blk_mram[7] = SndMem.blk_mram[2] + 0x4000; "
               "SndMem.mram_end = SndMem.blk_mram[7] + 0x4000; adr = (u32) SndMem.mram_end; "
               "for (i = 3; i >= 0; i--) { SndMem.str_buf[i] = adr + 0x10000 + i * 0x8000; } "
               "SndMem.sub_adr = SndMem.str_buf[3] + 0x8000; "
               "r = DvdRead(0x59, (void*) SndMem.sub_adr, 0, 0, 0, 0x8001, __FILE__, __LINE__); "
               "Dvd.ReadCheck(r, &len, 0, 0); SndMem.sub_end = SndMem.sub_adr + len; "
               "SndDriverInit(); pSys->SndMode = Snd_get_sound_mode(); return;")


def sound_off(rel, text):
    r = rel.replace(os.sep, "/")
    if not re.match(r"src/game/snd[^/]*\.cpp$", r):
        return text, 0

    def ins(m):
        ret, name = m.group(1).strip(), m.group(2)
        c = "re4_sound_off || re4_snd_nomus" if name in SOUND_NOMUS else "re4_sound_off || !re4_snd_str" if name in SOUND_STR else "re4_sound_off"
        if name == "SndInit":
            # the memory card screen's data (etc/memcard.das, file 0x59) rides on the sound memory: still loaded
            g = ("if (re4_sound_off) { pSnd = &Snd; u32 len_; ARAM_FREE_BASE = 0x800000; "
                 "SndMem.sub_adr = (u32) re4_snd_sub_buf; "
                 "Dvd.ReadCheck(DvdRead(0x59, (void*) SndMem.sub_adr, 0, 0, 0, 0x8001, __FILE__, __LINE__), &len_, 0, 0); "
                 "SndMem.sub_end = SndMem.sub_adr + len_; return; }\n    "
                 "if (re4_snd_nomus) { " + SND_SE_INIT + " }")
        elif ret == "void" or ret.endswith(" void"):
            g = "if (%s) return;" % c
        elif name == "SndStrReq" and "blk" in m.group(3):
            # a voice / music stream request: a nonzero id, so callers that wait for the stream see it ready (status 2)
            # and already finished (0x10) instead of asking again every frame (the codec, ss_term.cpp OpeMesMove)
            g = "if (%s) return 0x7F000000u | (no & 0xFFFF);" % c
        else:
            g = "if (%s) return %s;" % (c, SOUND_RET.get(name, "0"))
        return m.group(0) + "\n    " + g + "   // PSP port: sound off (RE4 Lite)"
    return SOUND_DEF.subn(ins, text)


def gc_memmap(rel, text):
    r = rel.replace(os.sep, "/")
    if r.startswith(("src/lib", "include/dolphin", "include/libc")) or not r.endswith((".cpp", ".h")):
        return text, 0
    n = 0
    if r in GC_WINDOW_FILES:
        text, k = GC_ADDR.subn(lambda m: "RE4_GC(%s)" % m.group(1), text); n += k
    text, k = re.subn(r'\b0x82FFFFFF\b', 'RE4_PTR_HI', text); n += k
    text, k = LOWMEM.subn('(OSLowMem*) re4_gc_lowmem', text); n += k
    # pointer range tests: every comparison against 0x80000000 in the game code is "is this a RAM address"
    text, k = re.subn(r'(<=|>=|<|>)(\s*)0x80000000\b', r'\1\2RE4_PTR_LO', text); n += k
    text, k = SIGN.subn(lambda m: "re4_s32(%s) %s 0" % (m.group(1), m.group(2)), text); n += k
    for var in S32P.get(r, ()):
        text = text.replace("re4_s32(%s)" % var, "re4_s32p(%s)" % var)
    # every room module has its own setTexRender() (water render target); some are not static in the decomp, so
    # the shared link bound r406's call to another room's copy (its own r406_work, a NULL ppMgr: crash)
    if r.startswith("src/st"):
        text, k = re.subn(r'^void setTexRender\(\)', 'static void setTexRender()', text, flags=re.M); n += k
    return text, n


# file-specific literal replacements (path relative to the decomp root): (old, new, expected count)
# Also: symbols the modules use that the program has as static / .cpp-inline (the original REL link bound to local
# symbols through its symbol map): made global here. ("$APPEND$", text, 0) appends to the file.
PATCHES = {
    # rooms ship decompressed and converted (conv.py: "RAW\t<size>\n" then the body at +0x20): copied, not decoded
    "src/game/yz2code.cpp": [
        ("u32 Yz2DecodeSet(char* str, void* buf)\n{\n    char* p = str;\n    u32 size;\n",
         "extern \"C\" void OSReport(const char*, ...);\nstatic int re4_yz2_raw;   // PSP port\nu32 Yz2DecodeSet(char* str, void* buf)\n{\n    char* p = str;\n    u32 size;\n\n"
         "    re4_yz2_raw = str[0] == 'R' && str[1] == 'A' && str[2] == 'W';\n"
         "    if (re4_yz2_raw) {\n        p += 4;\n        in_ev.size1 = strtoul(p, &p, 16);\n"
         "        in_ev.src = (u8*) str + 0x20;\n        return in_ev.size1;\n    }\n", 1),
        ("    Yz2Ctx ctx;\n    Yz2Ctx* c = &ctx;\n    Yz2Dec* d = &c->d;\n    int i;\n    u32 one = 1;\n",
         "    Yz2Ctx ctx;\n    Yz2Ctx* c = &ctx;\n    Yz2Dec* d = &c->d;\n    int i;\n    u32 one = 1;\n\n"
         "    if (re4_yz2_raw) {\n        OSReport(\"room copy %08x <- %08x size %08x\\n\", (u32) dst, (u32) in_ev.src, in_ev.size1);   // PSP port: the rare console freeze at a room change happens near here (2026-12-19)\n"
         "        memcpy(dst, in_ev.src, in_ev.size1);\n        OSReport(\"room copy done\\n\");\n        return;\n    }\n", 1)],
    # TaskKill of a running task assumes the caller is that task (one core: nobody else runs). On the PSP a task thread can
    # be running-but-blocked while another thread kills it: cancel that thread instead of exiting the caller.
    "src/game/scheduler.cpp": [("        t = TaskExec(TASK_ISR, func, 0);\n        t->Priority = flg;", "        t = TaskExec(TASK_ISR, func, 0);\n        if (t) {   // PSP port: the slot can still be busy; the GameCube wrote to address 5 and went on (RAM there), the PSP traps\n            t->Priority = flg;\n        } else {   // PSP port: busy = the last iTask is between iTaskExit and TaskExit on its own thread; a flag left at 1 blocked every later load (r21a / r300 / r318 hangs, 2026-12-17)\n            iTask_exec_flg = 0;\n            static int n; if (n++ < 4) OSReport(\"re4: iTaskExec busy: status %x thread state %d suspend %d\\n\", Task[TASK_ISR].Status, Task[TASK_ISR].Thread.state, Task[TASK_ISR].Thread.suspend);   // PSP port: test log\n        }", 1), ("        if (t->Status & TASK_SUSPEND) {\n            OSCancelThread(&t->Thread);\n        } else {\n            TaskExit();\n        }",
                                "        if ((t->Status & TASK_SUSPEND) || (void*) OSGetCurrentThread() != (void*) &t->Thread) {   // PSP port\n            OSCancelThread(&t->Thread);\n        } else {\n            TaskExit();\n        }", 1),
                               ("void TaskSleep(int ctr)\n{\n", "void TaskSleep(int ctr)\n{\n"
         "    if (pCTask == CTASK_MAIN) OSReport(\"re4: TaskSleep with pCTask MAIN from %p on thread %p (parent %p)\\n\", __builtin_return_address(0), OSGetCurrentThread(), pParentThread);   // PSP port: test log\n", 1),
        ("        TaskSchedulerMain(t);\n        pCTask = CTASK_MAIN;\n    }\n    OSRestoreInterrupts(lv);\n}",
         "        TaskSchedulerMain(t);\n"
         "        glue_itask_wait(&Task[TASK_ISR].Thread);   // PSP port: until the iTask is suspended / asleep / done\n"
         "        pCTask = CTASK_MAIN;\n    }\n    OSRestoreInterrupts(lv);\n}", 1), ("void TaskExit()\n{\n    TASK* t = pCTask;\n\n    t->Status = TASK_NONE;\n    t->suspend_cnt = 0;\n    if (pParentThread != NULL) {\n        OSResumeThread(pParentThread);\n    }\n    if (pCTask->Priority > 0xF) {\n        OSSignalSemaphore(&Sema);\n    }\n    OSExitThread(&pCTask->Thread);\n}", 'extern "C" void glue_itask_wait(void*);   // PSP port: port/glue/thread.c\n\nstatic TASK* re4_ctask(const char* who)   // PSP port: the task running on this thread\n{\n    void* me = OSGetCurrentThread();\n    if (pCTask != CTASK_MAIN && (void*) &pCTask->Thread == me) {\n        return pCTask;\n    }\n    for (u32 i = 0; i < TASK_NUM; i++) {\n        if ((void*) &Task[i].Thread == me) {\n            OSReport("re4: %s on task %d while pCTask = %p\\n", who, i, pCTask);\n            return &Task[i];\n        }\n    }\n    return pCTask;\n}\n\nvoid TaskExit()\n{\n    TASK* t = re4_ctask("TaskExit");   // PSP port: never stored in pCTask: an iTask can exit while the main thread schedules (pCTask MAIN); a stale pCTask = &Task[4] made the next TaskSleep mark slot 4 asleep for good (r21a / r300 / r318 hangs, 2026-12-17)\n\n    t->Status = TASK_NONE;\n    t->suspend_cnt = 0;\n    if (pParentThread != NULL) {\n        OSResumeThread(pParentThread);\n    }\n    if (t->Priority > 0xF) {\n        OSSignalSemaphore(&Sema);\n    }\n    OSExitThread(&t->Thread);\n}', 1)],
    "include/global.h": [("#define G_ROOM_ID (*(u16*) &pG->stage_no)", "#define G_ROOM_ID (pG->room_id)   // PSP port", 1)],
    # the inline sqrtf / sqrt(float): the Newton steps run in double, all soft-float on the PSP (~35% of r100's CPU
    # with cloth, 2026-11-27); the Allegrex FPU has sqrt.s. x <= 0 still returns x, as the original does.
    "include/libc/math.h": [("        guess = _half*guess*(_three - guess*guess*x);  // now have 12 sig bits\n"
                             "        guess = _half*guess*(_three - guess*guess*x);  // now have 24 sig bits\n"
                             "        guess = _half*guess*(_three - guess*guess*x);  // now have 32 sig bits\n"
                             "        y = (float)(x*guess);\n",
                             "        if (x >= 1.17549435e-38f && x <= 3.40282347e38f) {   // PSP port: hardware sqrt.s for normal finite x\n"
                             "            return __builtin_sqrtf(x);\n"
                             "        }\n"
                             "        guess = _half*guess*(_three - guess*guess*x);  // now have 12 sig bits\n"
                             "        guess = _half*guess*(_three - guess*guess*x);  // now have 24 sig bits\n"
                             "        guess = _half*guess*(_three - guess*guess*x);  // now have 32 sig bits\n"
                             "        y = (float)(x*guess);   // denormal (the FPU flushes them) / inf: the original result\n", 2)],
    # start in the village (the port's scope): the title's exit state runs the debug room jump (debug/roomInfo.dat)
    # at stage 1, room 1 (MURA)
    "src/game/title.cpp": [("#define G_ROOM_ID_PREV (*(u16*) &pG->stage_prev)", "#define G_ROOM_ID_PREV (pG->room_id_prev)   // PSP port", 1), ("    w = (TITLE_WORK*) MEM_CALLOC(sizeof(TITLE_WORK), 1, 13);\n",
                            "    w = (TITLE_WORK*) MEM_CALLOC(sizeof(TITLE_WORK), 1, 13);\n"
                            "    if (!glue_title_flag()) { w->Rno0 = 7; pG->stage_no = 1; pG->room_no = 1; }   // PSP port: no title.txt = straight to the room menu\n"
                            "    re4_test_unlock();\n", 1),
                            ("void Title_task()\n", "extern \"C\" int glue_title_flag(void);   // PSP port: title.txt next to the EBOOT\nextern \"C\" void re4_test_unlock();\n\nvoid Title_task()\n", 1),
                            # title flow: New Game (no debug room menu) starts stage 1 room 0 (r100)
                            ("                pRj = new cRoomJmp(roomInfoAddr);\n",
                             "                if (glue_title_flag()) { pG->stage_no = 1; pG->room_no = 0x20; OSReport(\"re4: title: New Game, r120\\n\"); }   // PSP port: New Game = r120 (opening movie, then r100), the retail start\n"
                             "                pRj = new cRoomJmp(roomInfoAddr);\n", 1),
                            ("                while (!(Joy[0].trg & 0x1100)) {\n                    titleDebugMenu(w);",
                             "                while (!glue_title_flag() && !(Joy[0].trg & 0x1100)) {   // PSP port\n                    titleDebugMenu(w);", 1)],
    # the boot card check takes its "already done" exit (no system file is made: options are not saved, CUTS.md);
    # save / load run on the virtual card in port/glue/card.c
    "src/game/card.cpp": [("if (pRK->reset_flag != 0 && pRK->MemcardCheckDone == 1) {",
                           "if (1 || (pRK->reset_flag != 0 && pRK->MemcardCheckDone == 1)) {   // PSP port", 1)],
    # free(NULL) read the cell header at 0xFFFFFFE4 (boot ROM, harmless) on the GameCube; it faults on the PSP
    "src/lib/OSAlloc.c": [("void OSFreeToHeap(int heap, void* ptr) {",
                           "void OSFreeToHeap(int heap, void* ptr) {\n    if (ptr == 0) return;   // PSP port", 1)],
    # the frame-pacing spin loops poll vsync_cnt, which the VI callback (another thread here) counts: volatile
    "include/main.h": [("extern int vsync_cnt;", "extern volatile int vsync_cnt;", 1)],
    # core.das and the room read buffer get their own buffers (port/src/psp/gcram.c) instead of fixed GC addresses
    "src/game/read.cpp": [("        iTaskExec(decodeData);\n", "        while (iTaskExec(decodeData) == 0) {   // PSP port: the slot can still be ending the last iTask (scheduler.cpp)\n            TaskSleep(1);\n        }\n", 1), ("            pArc = MEM_ALLOC(newSize, 1, 0xD);\n            if (pArc != old) {\n                return 0;",
         "            pArc = MEM_ALLOC(newSize, 1, 0xD);\n            if (pArc != old) {\n"
         "                OSReport(\"re4: readEmData %s: grown block moved %p -> %p (len %x size %x)\\n\", name, old, pArc, len, size);   // PSP port: test log\n                return 0;", 1),
        ("#define CORE_DATA_ADDR ((void*) 0x80578000)\n#define CORE_DATA_MAX 0x234000",
                           "extern \"C\" unsigned char *re4_core_buf;   // PSP port: port/src/psp/gcram.c\n"
                           "extern \"C\" void glue_fatal(const char*, ...);\n#include <dolphin/dvd.h>\n#define CORE_DATA_ADDR ((void*) re4_core_buf)\n#define CORE_DATA_MAX RE4_CORE_BYTES", 1),
        # the Ganado modules (em10..em20) share one linked copy of em10.cpp (build.py SHARED_UNITS), so its
        # Em10SetFunc is one variable: each module slot keeps the value its prolog set (port/src/psp/compat.cpp)
        ("        m->EmInitFunc = EmInitFunc;\n", "        m->EmInitFunc = EmInitFunc;\n        re4_em10_slot_save(m - EmReadModule);   // PSP port\n", 1),
        ("        EmInitFunc = m->EmInitFunc;\n", "        EmInitFunc = m->EmInitFunc;\n        re4_em10_slot_load(m - EmReadModule);   // PSP port\n", 1),
        ("void setEmModule(MODULE_DAT* m, int id)\n", "extern \"C\" void re4_em10_slot_save(int);\nextern \"C\" void re4_em10_slot_load(int);\nvoid setEmModule(MODULE_DAT* m, int id)\n", 1)],
    # ... and each enemy remembers the set function of the module it was created from (em10.cpp em10_R0_Init)
    # the game's debug text (timers, positions, effect errors) shows whenever etc/moji8.tpl loads: only with gxdbg.txt 0x100
    "src/game/eprintf.cpp": [("        eprintf_init = 1;\n    }\n}", "        eprintf_init = (glue_dbg_flags() & 0x100) != 0;   // PSP port\n    }\n}", 1),
                             ("void EprintfInit()\n{", "extern \"C\" int glue_dbg_flags(void);\nvoid EprintfInit()\n{", 1)],
    # the font sheets are 1024 wide, the GE takes 512: conv.py fnt_split lays them out as 512 x 2h (right half under
    # the left one) and says so in the header; the font keeps the original 1024 x h cell grid, the glyph quad samples
    # the moved cell
    "src/game/mes.cpp": [("    m_tex_w = t->pTex->width;\n    m_tex_h = t->pTex->height;\n",
                          "    m_tex_w = t->pTex->width;\n    m_tex_h = t->pTex->height;\n"
                          "    if (m_tex_w == 512) {   // PSP port: a split sheet (conv.py fnt_split)\n        m_tex_w = 1024;\n        m_tex_h /= 2;\n    }\n", 1),
                         ("    setAttribute(t);\n    // PSP: GE quad",
                          "    if (t->pTex->width == 512 && font->m_tex_w == 1024) {   // PSP port: the split sheet (conv.py fnt_split)\n"
                          "        if (u >= 512) {\n            u -= 512;\n            v += font->m_tex_h;\n        }\n"
                          "        texW = 512.0f;\n        texH = (f32) (font->m_tex_h * 2);\n    }\n"
                          "    setAttribute(t);\n    // PSP: GE quad", 1)],
    "src/game/em.cpp": [("        EmInitFunc(pEm);\n", "        EmInitFunc(pEm);\n        re4_em10_set_reg(pEm);   // PSP port\n", 2),
                        ("void (*EmInitFunc)(cEm* em);\n", "void (*EmInitFunc)(cEm* em);\nextern \"C\" void re4_em10_set_reg(void*);\n", 1)],
    "src/em10/em10.cpp": [("    if (Em10SetFunc == 0) {\n        em->r_no_0 = 0xFF;\n        return;\n    }\n    Em10SetFunc(em);\n",
                           "    Em10Func set_ = (Em10Func) re4_em10_set_get(em, (void*) Em10SetFunc);   // PSP port: the creating module's\n"
                           "    if (set_ == 0) {\n        em->r_no_0 = 0xFF;\n        return;\n    }\n    set_(em);\n", 1),
                          ("static void em10_R0_Init(cEm10* em)\n{", "extern \"C\" void* re4_em10_set_get(void*, void*);\nstatic void em10_R0_Init(cEm10* em)\n{", 1)],
    "src/game/math_sub.cpp": [("fprintf(stderr, ", "printf(", 2)],
    # the motion's kind words start at byte 3 (odd): the PSP faults on unaligned halfword loads
    # cCtrl::work starts at 0x13 (odd): the per-type work structs (s16 timers, floats) cast onto it. 4-aligned here
    # RE4 Lite: radio calls and cutscenes cut (the opening call needs the voice stream)
    "src/st1/r100.cpp": [("        if (W->evt[no] == 0) {\n            goto fail;", "        extern cDataUnit re4_dc_spare_unit;   // PSP port: datactrl.cpp's stand-in for NULL\n        if (W->evt[no] == 0 || W->evt[no] == &re4_dc_spare_unit) {\n            W->evt[no] = 0;\n            goto fail;", 1), ("    if (skip == 0 && !ScfFlagChk(pG, SCF_R120_EVENT_CANCEL)) {\n        OpeSetOpenTerm(0,",
                          "    if (0 && skip == 0 && !ScfFlagChk(pG, SCF_R120_EVENT_CANCEL)) {   // PSP port: radio cut\n        OpeSetOpenTerm(0,", 1)],
    "src/game/datactrl.cpp": [("    if (Dvd.FileExistCheck(name, &len) < 0) {\n        pLog->err(0, 0, \"cDataCtrl::setData(\\\"%s\\\") not found\", name);",
                               "    if (Dvd.FileExistCheck(name, &len) < 0) {   // PSP port: a missing file returns the spare unit\n        pLog->err(0, 0, \"cDataCtrl::setData(\\\"%s\\\") not found\", name);", 1),
                              # a NULL unit was written through (r101.cpp evt00->setCommand): PPSSPP drops writes to address 4, a PSP
                              # raises a bus error (2026-11-11). A zeroed spare reads as PPSSPP's NULL did.
                              ("cDataUnit* cDataCtrl::setData(char* name)\n{", "cDataUnit re4_dc_spare_unit;   // PSP port: what setData returns for a missing file (callers that test for NULL compare it too)\ncDataUnit* re4_dc_spare() { return &re4_dc_spare_unit; }\ncDataUnit* cDataCtrl::setData(char* name)\n{", 1),
                              ("        return NULL;\n    }\n    u = getNewUnit();", "        memset(&re4_dc_spare_unit, 0, sizeof re4_dc_spare_unit);   // PSP port\n        return &re4_dc_spare_unit;\n    }\n    u = getNewUnit();", 1)],
    # SMX colours are GXColor bytes read through a u32: "rgb == 0" is the low three bytes on the PSP
    "src/game/scroll.cpp": [("if ((col & ~0xFF) == 0) {", "if ((col & 0xFFFFFF) == 0) {   // PSP: bytes r g b a", 2)],
    # The shape (morph) data keeps u16 flags at byte 3: unaligned, which the GameCube reads and the PSP does not
    # (Leon took damage -> face morph -> address error). Byte loads; the first data block is logged (test log).
    "src/game/shape.cpp": [("    w->flags = (u16*) ((u8*) w->data + 3);",
                            "    w->flags = (u16*) ((u8*) w->data + 3);\n"
                            "    {   // PSP port: test log\n        static int logged;\n        const u8* b = (const u8*) data;\n"
                            "        if (logged++ < 4) OSReport(\"re4: shape data %p: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\\n\", data, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11]);\n    }", 1),
                           ("            if (w->flags[i] & 4) {", "            u32 fl_i = ((u8*) w->flags)[2 * i] | ((u8*) w->flags)[2 * i + 1] << 8;   // PSP: unaligned u16\n            if (fl_i & 4) {", 1),
                           ("                pp->Data_fmt = w->flags[i] >> 12;", "                pp->Data_fmt = fl_i >> 12;", 1),
                           # r229: the shape data names shape table entries 9, 10 of a model that has 9 (the delta list read then
                           # ran into the neighbouring memory, an unaligned u16 read): skip entries past the table's count
                           ("                if (v != 0.0f) {\n                    ShapeEntry* e", "                if (v != 0.0f && w->idx[i] < ((u32*) tbl)[-1]) {   // PSP port: entry inside the table\n                    ShapeEntry* e", 1),
                           # relocated once: a GameCube pointer (0x80...) is negative, a PSP one (0x08...-0x0B...) is not
                           ("    if (*++p >= 0) {", "    if ((u32) *++p < 0x08000000u) {   // PSP: still an offset (else relocated before)", 1),
                           # PSQ_ST_S16(PSQ_L_S16(src++) * v, tmp): the psq_st rewrite (clamp) repeats its value, so src++ ran up to
                           # three times per component: the delta list was read out of step (face morph spikes, the codec streaks)
                           ("PSQ_ST_S16(PSQ_L_S16(src++) * v, tmp);", "PSQ_ST_S16(PSQ_L_S16(src) * v, tmp);\n                        src++;", 3)],
    # debug/roominfo.dat counts are u32 (conv.py roominfo, little-endian): the count's low byte is the first one
    "src/game/room_jmp.cpp": [("    return *((s8*) p + ofs + 3);", "    return *((s8*) p + ofs);   // PSP: little-endian u32 count", 1)],
    # PSP port: the frame phases also go to the glue's profiler (glue_prof_mark: averages in the log)
    "src/game/debug.cpp": [("void ProcessTickGet(int no, const char* pProc_name)\n{\n",
                            "extern \"C\" void glue_prof_mark(int no, const char* name);\nvoid ProcessTickGet(int no, const char* pProc_name)\n{\n    glue_prof_mark(no, pProc_name);\n", 1),
                           ("void ProcessTickInit()\n{\n", "void ProcessTickInit()\n{\n    glue_prof_mark(-1, 0);\n", 1),
                           # the frame time / heap bars and the pad monitor: only with gxdbg.txt 0x100 (the room menu
                           # boot leaves debug_mode on)
                           ("void DebugControl()\n{\n    if (DbgFlagChk(pG, DBG_PROC_BAR) && pG->debug_mode) {",
                            "extern \"C\" int glue_dbg_flags(void);\nvoid DebugControl()\n{\n    if (DbgFlagChk(pG, DBG_PROC_BAR) && pG->debug_mode && (glue_dbg_flags() & 0x100)) {   // PSP port", 1),
                           ("    if (DbgFlagChk(pG, DBG_PAD_INFO) && pG->debug_mode) {",
                            "    if (DbgFlagChk(pG, DBG_PAD_INFO) && pG->debug_mode && (glue_dbg_flags() & 0x100)) {   // PSP port", 1)],
    # PSP port: model parts tell the GX glue whether their positions are the model's own (static on the GE) or the
    # per-frame skinning buffers, and which model (its GE sidecar keys, gx.c dl_draw)
    # PSP port: the game's own frustum cull (View._box) behind a debug probe. gxdbg 0x8000000 logs culls (and culls the
    # game makes although the sphere's centre is inside the real projection) in the paint-log frame window;
    # 0x4000000 never culls (A/B proof)
    # PSP port: the game culls whole models beyond View's far plane = fog end * (1 - far_play_ratio) + 1 (castle 40947, forest
    # 70013) although the fog there is only 34-42 % opaque, so large visible models pop out. The far plane is kept at the
    # port's draw distance (gx.c dl_far, 60000) instead; the per-part distance cut stays in gx.c. gxdbg 0x80000000 = the game's own
    "src/game/light.cpp": [('#include "trans.h"\n', '#include "trans.h"\nextern "C" int glue_dbg_flags(void);\nstatic inline f32 re4_far(f32 f)\n{\n    return (f < 60000.0f && !(glue_dbg_flags() & 0x80000000)) ? 60000.0f : f;\n}\n', 1),
                           ("View.setFarPlane(fog->End * (1.0f - LightEnv.far_play_ratio) + 1.0f);", "View.setFarPlane(re4_far(fog->End * (1.0f - LightEnv.far_play_ratio) + 1.0f));", 2)],
    # PSP port: d-pad UP/DOWN is the C stick (scope / binocular zoom, io.c PADRead); the game also tilted these cameras on
    # d-pad UP/DOWN, so zooming moved the view. Tilt stays on the analog stick; d-pad LEFT/RIGHT still turn.
    "src/st1/r10b.cpp": [("        if (r10b_work->evt[no] == 0) {\n            goto fail;", "        extern cDataUnit re4_dc_spare_unit;   // PSP port: datactrl.cpp's stand-in for NULL\n        if (r10b_work->evt[no] == 0 || r10b_work->evt[no] == &re4_dc_spare_unit) {\n            r10b_work->evt[no] = 0;\n            goto fail;", 1)],
    "src/game/event.cpp": [("        unit = DC.setData(p);\n        if (unit == 0) {", "        unit = DC.setData(p);\n        extern cDataUnit re4_dc_spare_unit;   // PSP port: datactrl.cpp's stand-in for NULL\n        if (unit == 0 || unit == &re4_dc_spare_unit) {", 1)],
    "src/game/cam_extra.cpp": [("(Joy[0].on & 0xC)", "0", 2), ("if (Joy[0].on & 8)", "if (0)", 2), ("if (Joy[0].on & 4)", "if (0)", 2),
                               ("(Joy[0].on & 3)", "0", 2), ("if (Joy[0].on & 1)", "if (0)", 2), ("if (Joy[0].on & 2)", "if (0)", 2)],   # the d-pad zooms, it does not aim too
    "src/game/cam_qfps.cpp": [("void CameraQuasiFPS::calcDepressionRatio()\n{\n", "extern \"C\" void glue_log(const char*, ...);   // PSP port: look log\nvoid CameraQuasiFPS::calcDepressionRatio()\n{\n", 1), ("        t = -(f32) Key.substickX / C_RANGE;\n", "        t = -(f32) Key.substickX / C_RANGE;\n        { static int n; if ((n++ & 15) == 0) glue_log(\"look: C stick %d %d yaw %.2f pitch %.2f\\n\", (int) Key.substickX, (int) Key.substickY, t, m_depression_ratio); }   // PSP port: look log\n", 1)],
    "src/game/trans_ot.cpp": [('#include "trans.h"\n', '#include "trans.h"\n#define private public\n#include "light.h"\n#undef private\nextern "C" int glue_dbg_flags(void);\nextern "C" unsigned glue_gx_frame(void);\nextern "C" unsigned glue_dbg_frame(void);\nextern "C" void glue_log(const char* fmt, ...);\nextern "C" float glue_dl_far;\nstatic int re4_cull(GEOM_SPHERE* s, GEOM_HEXAHEDRON* h, void* data)   // PSP port: test log\n{\n    {   // PSP port (RE4 Lite draw distance): a whole model past the glue draw distance is not added (its parts would all be culled late)\n        const Vec* cp = &pG->Camera.param.Campos;\n        float dx = s->pos.x - cp->x, dy = s->pos.y - cp->y, dz = s->pos.z - cp->z, r = glue_dl_far * 1.35f + s->radius;   /* fog is by view depth: at the screen corners depth = distance x ~0.75 */\n        if (dx * dx + dy * dy + dz * dz > r * r) {\n            return 0;\n        }\n    }\n    int ok = collision_sphere_hexahedron(s, h);\n    int f = glue_dbg_flags();\n    if (!(f & 0x0C000000)) {\n        return ok;\n    }\n    if (f & 0x8000000) {\n        static unsigned last = 0, calls = 0, culls = 0, falses = 0, shown = 0;\n        unsigned fr = glue_gx_frame();\n        unsigned f0 = glue_dbg_frame();\n        if (fr >= f0 && (fr % 60 < 2 || (f & 0x2000000))) {\n            CAMERA* cam = &pG->Camera;\n            if (fr != last) {\n                if (last) {\n                    glue_log("cull: frame %u calls %u culled %u falsecull %u\\n", last, calls, culls, falses);\n                }\n                last = fr; calls = culls = falses = shown = 0;\n                glue_log("cull: cam pos %.0f %.0f %.0f tgt %.0f %.0f %.0f fovy %.2f znear %.0f zfar %.0f matT %.0f %.0f %.0f\\n",\n                         cam->param.Campos.x, cam->param.Campos.y, cam->param.Campos.z, cam->param.Target.x, cam->param.Target.y,\n                         cam->param.Target.z, cam->param.Fovy, ZNEAR, ZFAR, cam->mat[0][3], cam->mat[1][3], cam->mat[2][3]);\n                glue_log("cull: fog type %d start %.0f end %.0f ratio %.4f\\n", (int) LightMgr.LightEnv.Fog.Type, LightMgr.LightEnv.Fog.Start, LightMgr.LightEnv.Fog.End, LightMgr.LightEnv.far_play_ratio);\n                glue_log("cull: box v0 %.0f %.0f %.0f v6 %.0f %.0f %.0f n0 %.3f %.3f %.3f n1 %.3f %.3f %.3f n2 %.3f %.3f %.3f\\n",\n                         h->vertex[0].x, h->vertex[0].y, h->vertex[0].z, h->vertex[6].x, h->vertex[6].y, h->vertex[6].z,\n                         h->normal[0].x, h->normal[0].y, h->normal[0].z, h->normal[1].x, h->normal[1].y, h->normal[1].z,\n                         h->normal[2].x, h->normal[2].y, h->normal[2].z);\n            }\n            calls++;\n            if (!ok) {\n                Vec v;\n                float tn, zd;\n                int inside;\n                culls++;\n                PSMTXMultVec(cam->v_mat, &s->pos, &v);\n                tn = tanf(cam->param.Fovy * 0.5f * 3.1415927f / 180.0f);\n                zd = -v.z;\n                inside = zd > ZNEAR && zd < ZFAR && v.y < zd * tn && v.y > -zd * tn && v.x < zd * tn * 1.3333334f && v.x > -zd * tn * 1.3333334f;\n                { float dx = s->pos.x - cam->param.Target.x, dy = s->pos.y - cam->param.Target.y, dz = s->pos.z - cam->param.Target.z; if (dx * dx + dy * dy + dz * dz < 2500.0f * 2500.0f && shown < 40) { shown++; glue_log("cull: NEARCULL data %p pos %.0f %.0f %.0f r %.0f view %.0f %.0f %.0f\\n", data, s->pos.x, s->pos.y, s->pos.z, s->radius, v.x, v.y, v.z); } }\n                if (inside) {\n                    falses++;\n                    if (shown++ < 12) {\n                        glue_log("cull: FALSECULL data %p pos %.0f %.0f %.0f r %.0f view %.0f %.0f %.0f\\n", data, s->pos.x, s->pos.y, s->pos.z,\n                                 s->radius, v.x, v.y, v.z);\n                    }\n                }\n            }\n        }\n    }\n    if (f & 0x4000000) {\n        return 1;\n    }\n    return ok;\n}\n', 1),
                              ("    if (!collision_sphere_hexahedron(&sph, h)) {\n        return 0xFFFF;\n    }\n    CameraGetLookVecInverse", "    if (!re4_cull(&sph, h, data)) {\n        return 0xFFFF;\n    }\n    CameraGetLookVecInverse", 2),
                              ("        if (!collision_sphere_hexahedron(&sph, h)) {\n            return 0xFFFF;", "        if (!re4_cull(&sph, h, data)) {\n            return 0xFFFF;", 1)],
    "src/game/trans.cpp": [('#include "shape.h"\n', '#include "shape.h"\nextern "C" void glue_gx_model_arrays(int mode, const void* model);\nextern "C" void glue_gx_view_model(const f32 v[3][4], const f32 m[3][4]);\n', 1),
                           # (2026-11-13: the commonModelTrans patches went with the GX model path; models are native, gx/model_renderer.inl)
                           # GE skinning (2026-11-12): a model flagged by gemodel.py (cModelData flags bit 28, read by nothing else) is skinned by the
                           # GE: the blended matrices (MakeWeightPalette's ROMtx at re4_lc) are copied into the normal buffer (magic + count + n x 0x30)
                           # and no CPU skinning runs (gx.c dl_draw sets them as GE bone matrices). gxdbg 0x4000 keeps the CPU position skinning
                           # for the self check ("skin check" log); the shadow model (pShadowModelInfo) keeps the CPU path.
                           ("int commonScreenMatSub(cModel* m, cModelInfo* info)\n{\n    calcWeightMat(m);\n",
                            "extern \"C\" int glue_dbg_flags(void);\nextern \"C\" void* glue_bone_buf(const void* info, int parity, u32 bytes);\nextern \"C\" void re4_bone_wb(void* p, u32 n);\nint commonScreenMatSub(cModel* m, cModelInfo* info)\n{\n    cModelInfo* ge_info0 = info;\n    int weight_ready = 0;   // Native rigid infos need no skinning matrices.\n", 1),
                           ("        size = d->nVtx * 6;\n        asize = size + 31;\n        asize = asize >> 5 << 5;\n",
                            "        if (!weight_ready) { calcWeightMat(m); weight_ready = 1; }\n"
                            "        int ge_sk = (d->flags & 0x10000000) && !(info->be_flag & 2) && ge_info0 != m->pShadowModelInfo;   // PSP port: GE skinning\n"
                            "        int ge_np = d->weight_ext_num > 0xFF ? d->weight_ext_num : d->weight_palette_num;\n"
                            "        size = d->nVtx * 6;\n        asize = size + 31;\n        asize = asize >> 5 << 5;\n", 1),
                           ("        asm(\"\" : : \"r\"(size));\n        buf = GetPrimBuff(asize);\n",
                            "        asm(\"\" : : \"r\"(size));\n        buf = GetPrimBuff(ge_sk && !(glue_dbg_flags() & 0x4000) ? 32 : asize);   // PSP port: GE skinning needs no CPU positions\n", 1),
                           ("        buf = GetPrimBuff(asize);\n        if (PTR_INVALID2(buf)) {\n            pLog->warn(0, 0, \"commonScreenMatSub() : Nor prim alloc failed.\");",
                            "        buf = ge_sk ? glue_bone_buf(info, pG->DblBufIdx, 16 + 0x40 * ge_np) : 0;   // PSP port: the palette's fixed buffer (gx.c mesh blocks CALL into it)\n        if (!buf) buf = GetPrimBuff(ge_sk ? ((16 + 0x40 * ge_np + 31) >> 5 << 5) : asize);\n        if (PTR_INVALID2(buf)) {\n            pLog->warn(0, 0, \"commonScreenMatSub() : Nor prim alloc failed.\");", 1),
                           ("        setupGQR6(((d->shift << 24) | (d->shift << 8)) | 0x00070007);\n        src = d->vtxOrig;\n",
                            "        if (ge_sk) {   // PSP port: the palette maker wrote this model's GE BONE words into pb (re4_bone_out)\n"
                            "            u32* pb = (u32*) info->pNrmBuf[pG->DblBufIdx];\n"
                            "            pb[0] = 0x4E494B53;   // 'SKIN' (gx.c)\n            pb[1] = ge_np;\n            re4_bone_out = 0;\n"
                            "            re4_bone_wb(pb, 16 + ge_np * 0x40);   // me.c: one writeback for all palettes before the render\n"
                            "            if (!(glue_dbg_flags() & 0x4000)) {\n                continue;\n            }\n        }\n"
                            "        setupGQR6(((d->shift << 24) | (d->shift << 8)) | 0x00070007);\n        src = d->vtxOrig;\n", 1),
                           ("        info->pNrmBuf[pG->DblBufIdx] = buf;\n        if (d->weight_ext_num > 0xFF) {\n",
                            "        info->pNrmBuf[pG->DblBufIdx] = buf;\n"
                            "        re4_bone_out = ge_sk ? (u32*) buf + 4 : 0;   // PSP port: the palette as GE BONE words (MakeWeightPalette)\n"
                            "        re4_bone_kt = (f32) (1 << d->shift) / 32768.0f;\n"
                            "        re4_bone_both = ge_sk && (glue_dbg_flags() & 0x4000);   // self check: the CPU skinning needs the ROMtx too\n"
                            "        if (d->weight_ext_num > 0xFF) {\n", 1),
                           ("        DCStoreRangeNoSync(info->pPosBuf[pG->DblBufIdx], d->nVtx * 6);\n        setupGQR6(0x32073207);\n",
                            "        DCStoreRangeNoSync(info->pPosBuf[pG->DblBufIdx], d->nVtx * 6);\n        if (ge_sk) {\n            continue;   // PSP port: self check mode, positions only\n        }\n        setupGQR6(0x32073207);\n", 1)],
    "src/game/eff_sys.cpp": [
                             # the quad list's vertex count is a big-endian u16 for the GX decoder: a plain u16 store reads back as 1024 vertices (laser dot scattered garbage quads)
                             ("    *(u16*) d = 4;\n", "    *(u16*) d = 0x0400;    // PSP: stored little-endian = bytes 00 04, the list's big-endian count 4\n", 1)],
    # an uninitialised destination kept for instruction matching; the original copies into prevMat
    # (main.dol 8015EE08: addi r4, r31, 0xC4). GCC leaves it NULL: a write to address 0.
    "include/ctrl.h": [("    u8 work[0x214 - 0x13];  // 0x13  per-type work area",
                        "    u8 work[0x214 - 0x13] __attribute__((aligned(4)));  // 0x13 on the GameCube; PSP port: aligned", 1)],
    "include/model.h": [("    u16* pJoint_kind;", "    re4_u16u* pJoint_kind;   // PSP port: odd address", 1)],
    # key blocks follow keys of 3/5/9 bytes: their u16 counts and frame lists can sit at odd addresses
    "src/game/motion.cpp": [("w->pJoint_kind = (u16*) ((u8*) w->pMot + 3);", "w->pJoint_kind = (re4_u16u*) ((u8*) w->pMot + 3);", 1),
        ("    u16* frames;\n", "    re4_u16u* frames;   // PSP port: odd addresses\n", 1),
        ("        n = *(u16*) p;\n        frames = (u16*) (p + 2);", "        n = *(re4_u16u*) p;\n        frames = (re4_u16u*) (p + 2);", 1),
        ("u16* fp = (u16*) (idx * 2 + (u32) frames);", "re4_u16u* fp = (re4_u16u*) (idx * 2 + (u32) frames);", 1),
        ("fp = (u16*) (last * 2 + (u32) frames);", "fp = (re4_u16u*) (last * 2 + (u32) frames);", 1)],
    "src/game/cam_motion.cpp": [("w->pJoint_kind = (u16*) ((u8*) w->pMot + 3);", "w->pJoint_kind = (re4_u16u*) ((u8*) w->pMot + 3);", 1)],
    # test log: a looping parts list (weapon model, G4BE08)
    "src/game/ik.cpp": [("    for (p = pEm->pList; p != 0; p = p->pList) {\n        IK_FLAGS(p) &= ~4;",
        "    static int calls;   // PSP port: test log\n    {\n        if (++calls <= 3 || calls % 2000 == 0) OSReport(\"re4: IKInit #%d model %p joints %d\\n\", calls, pEm, pInfo->Joint_num);\n        int n = 0;\n        for (p = pEm->pList; p != 0 && n < 1000; p = p->pList) n++;\n"
        "        if (n >= 1000) {\n            OSReport(\"re4: IKInit model %p nParts %d be_flag %08x pList %p loops:\\n\", pEm, pEm->nParts, pEm->be_flag, pEm->pList);\n"
        "            p = pEm->pList;\n            for (n = 0; n < 12; n++, p = p->pList) OSReport(\"  %p\\n\", p);\n            return;\n        }\n    }\n"
        "    for (p = pEm->pList; p != 0; p = p->pList) {\n        IK_FLAGS(p) &= ~4;", 1),
        ("        int kind = pInfo->pJoint_kind[i] & 0xFF;\n",
         "        int kind = pInfo->pJoint_kind[i] & 0xFF;\n"
         "        if (calls <= 3) OSReport(\"re4: IK joint %d kind %04x part %d\\n\", i, pInfo->pJoint_kind[i], pInfo->pJoint_no[i]);   // PSP port: test log\n", 1)],
    "src/game/main.cpp": [("\nint vsync_cnt = 0;", "\nvolatile int vsync_cnt = 0;", 1), ("\nint main()\n{", "\nextern \"C\" int re4_game_main()   // PSP port: port/src/psp/psp_main.c calls it\n{", 1), ("if (dbg == 0 && vsync_cnt > 3599) {", "if (0 && dbg == 0 && vsync_cnt > 3599) {   // PSP port: a room load over USB (PSPLink) or a slow stick takes over 60 s", 1)],
    # the room REL's bss lives in the program (re4_rel_link), and bssSize is still the disc's big-endian value here:
    # 0xdc000000 (st2_1) passed the heap's signed size check and wrecked the heap cells (MemCheckHeapEnd looped forever)
    "src/game/roomdata.cpp": [("    if (m_pModule->bssSize == 0) {\n        m_pModule_bss = 0;", "    if (1) {   // PSP port: no bss allocation\n        m_pModule_bss = 0;", 1)],
    "src/game/em_sub.cpp": [("static void EmCatchSubSet(", "void EmCatchSubSet(", 1)],
    "src/game/EtcModel.cpp": [("static int setRoomEtcBreakDisp(", "int setRoomEtcBreakDisp(", 2)],
    "src/game/quake.cpp": [("static void QuakeKill(", "void QuakeKill(", 1)],
    "src/game/model.cpp": [("        if (d->version != 0x20010801 && d->version != 0x20030818) {\n            notBinData();",
                            "        if (d->version != 0x20010801 && d->version != 0x20030818) {\n"
                            "            { u32* a = (u32*) pG->pRoom; int k = -1; if (a) for (u32 i = 0; i < a[0] && i < 0x100; i++) if (a[4 + i] && a[4 + i] + (u32) a == (u32) d) k = i + 4;   // PSP port: test log; k = ROOM_ARC_PTR index\n"
                            "              OSReport(\"re4: not a model: %p version %08x room r%03x ROOM_ARC_PTR %#x (pRoom %p, core %p)\\n\", d, d->version, *(u16*) ((u8*) pG + 0x4F9C), k, pG->pRoom, pG->pCore); }\n"
                            "            notBinData();", 1), ("inline cParts* cModel::getPartsPtr(int idx)", "cParts* cModel::getPartsPtr(int idx)", 1),
                           ("inline int cModel::isTrans()", "int cModel::isTrans()", 1)],
    "src/game/pl_class.cpp": [("inline void cPlayer::subCharLiveCheck()", "void cPlayer::subCharLiveCheck()", 1)],
    # the shadow / mirror model draws set the same arrays as trans.cpp: tell the glue (dl_mode, dl_model) so a GE-skinned model (palette copy in the normal buffer) is drawn by dl_draw's skin path
    "src/game/shadow.cpp": [("extern GXTexObj IndTex[2];\n", "extern GXTexObj IndTex[2];\nextern \"C\" void glue_gx_model_arrays(int mode, const void* model);\n", 1),
                            ("        GXSetArray(9, info->pPosBuf[pG->DblBufIdx], 6);\n", "        GXSetArray(9, info->pPosBuf[pG->DblBufIdx], 6);\n        glue_gx_model_arrays(0, d);\n", 2),
                            ("            GXSetArray(9, d->vtxOrig, 8);\n", "            GXSetArray(9, d->vtxOrig, 8);\n            glue_gx_model_arrays(1, d);\n", 2)],
    "src/game/mirror.cpp": [('#include "trans.h"\n', '#include "trans.h"\nextern "C" void glue_gx_model_arrays(int mode, const void* model);\n', 1),
                            ("        GXSetArray(9, info->pPosBuf[pG->DblBufIdx], 6);\n", "        GXSetArray(9, info->pPosBuf[pG->DblBufIdx], 6);\n        glue_gx_model_arrays(0, d);\n", 1),
                            ("            GXSetArray(9, d->vtxOrig, 8);\n", "            GXSetArray(9, d->vtxOrig, 8);\n            glue_gx_model_arrays(1, d);\n", 1)],
    "src/game/foot_shadow.cpp": [
        ('#include "foot_shadow.h"\n', '#include "foot_shadow.h"\n#include "player.h"\n', 1),
        # The game's own blob shadows (type 4 lights, mode 5) work on the PSP as is. RE4 Lite: characters more than 25 m from
        # Leon get none (12 immediate quads per character; a 1.4 m blob is a few pixels there). Cost: 0.7 fps min in G2.1.
        # 2026-12-07: the limit was 6250000 = 2.5 m squared (units are mm): enemies past 2.5 m had no shadow (user: "shadows
        # under enemies are not drawn unless they're right in front of the camera"). Now 25 m as intended.
        ("void DrawFootShadow(cModel* pMod)\n{\n",
         "void DrawFootShadow(cModel* pMod)\n{\n"
         "    if (pPL != 0) {  // PSP port (RE4 Lite): no shadow beyond 25 m of Leon\n        f32 dx_ = pMod->pos.x - pPL->pos.x;\n        f32 dz_ = pMod->pos.z - pPL->pos.z;\n\n"
         "        if (dx_ * dx_ + dz_ * dz_ > 625000000.0f) {\n            return;\n        }\n    }\n", 1),
    ],
    "src/game/foot_shadow_tbl.cpp": [("static FootShadowTbl Em32_fs_tbl", "FootShadowTbl Em32_fs_tbl", 1)],
    "src/em21/em21.cpp": [("static CAMERA em21_trap_cam = { 0 };", "CAMERA em21_trap_cam = { 0 };", 1)],
    "src/em2a/em2a.cpp": [("static CAMERA em2a_rescue_cam = { 0 };", "CAMERA em2a_rescue_cam = { 0 };", 1)],
    # ordering tables (PS1-style, libgpu.cpp): the GameCube marks an entry by its address' own bit 31 and gets the
    # address back with `| 0x80000000`; on the PSP the mark is set explicitly and cleared with `& 0x7FFFFFFF`
    "src/game/libgpu.cpp": [("    *pOt = (u32) pWk;\n", "    *pOt = (u32) pWk | 0x80000000;   // PSP: the entry mark is explicit\n", 1),
                            ("u32* p = (u32*) *pOt;", "u32* p = (u32*) (*pOt & 0x7FFFFFFF);", 2),
                            ("if ((s32) p < 0) {", "if ((s32) *pOt < 0) {", 1),
                            ("(*pOt | 0x80000000)", "(*pOt & 0x7FFFFFFF)", 2)],
    "src/game/act_btn.cpp": [("(tag | 0x80000000)", "(tag & 0x7FFFFFFF)", 1)],
    "src/game/block.cpp": [("(v | 0x80000000)", "(v & 0x7FFFFFFF)", 1)],
    "src/game/sce_sys.cpp": [("(tag | 0x80000000)", "(tag & 0x7FFFFFFF)", 1), ("(v | 0x80000000)", "(v & 0x7FFFFFFF)", 1)],
    # PSP port: a room change (door demo) drops the display-list cache: the old room's entries (up to 7 MB of the 8 MB C heap)
    # starved the new room's sidecar reads (r100 after r101: 27 lists "no GE sidecar entry", r101 after r100: 517)
    "src/game/game.cpp": [("void gameDoordemo()\n{\n", "extern \"C\" void glue_gx_room_change(void);\n\nvoid gameDoordemo()\n{\n", 1),
                          ("    OSReport(\"--DOORDEMO END!!\\n\");", "    glue_gx_room_change();\n    OSReport(\"--DOORDEMO END!!\\n\");", 1)],
    "src/game/sce_at.cpp": [("(v | 0x80000000)", "(v & 0x7FFFFFFF)", 1),
                            # test log (G3.4): both pick-up tasks (with / without a model) name the item they add
                            ("    itemInfo(it->item_id, &info);\n    switch (info.type) {\n    case 0:\n    case 4:",
                             "    OSReport(\"--ITEM GET %d x%d\\n\", it->item_id, it->item_num);\n"
                             "    itemInfo(it->item_id, &info);\n    switch (info.type) {\n    case 0:\n    case 4:", 2),
                            # test log (G3.4): a created item (enemy drops) is logged and its place kept for the GOITEM pad command
                            ("    cObj* obj;\n\n#line 4005 \"D:/Bio4/Prog/sce_at.cpp\"\n",
                             "    cObj* obj;\n    OSReport(\"--ITEM DROP %d x%d\\n\", (int) id, num);\n"
                             "    re4_last_drop[0] = pos->x; re4_last_drop[1] = pos->y; re4_last_drop[2] = pos->z;\n\n#line 4005 \"D:/Bio4/Prog/sce_at.cpp\"\n", 1),
                            ("void sceAtGetItem(SCE_AT_ITEM* w);", "extern \"C\" float re4_last_drop[3];\nvoid sceAtGetItem(SCE_AT_ITEM* w);", 1)],
    "include/main_mem.h": [("#define VALID_PTR(p) ((u32) (p) >= 0x80000000 && (u32) (p) <= 0x82FFFFFF)",
                            "#define VALID_PTR(p) ((u32) (p) >= RE4_PTR_LO && (u32) (p) <= RE4_PTR_HI)   // PSP RAM", 1)],
    "src/game/main_mem.cpp": [("if (SysMem.Elf_end_addr > 0x8034FFFF) {", "if (0) {   // PSP port: the program does not end below the fixed areas", 1)],
    "src/game/exception.cpp": [("(s32) mod->info.sectionInfoOffset < 0", "re4_s32((void*) mod->info.sectionInfoOffset) < 0", 2),
                               ("0x817FFFEF", "(RE4_PTR_HI - 0x10)", 1),
                               ("(addr & ~0xF) >= 0x80000000 && (addr & ~0xF) <= 0x817FFFF0", "(addr & ~0xF) >= RE4_PTR_LO && (addr & ~0xF) <= (RE4_PTR_HI - 0xF)", 1),
                               ("0x817FFFFF", "RE4_PTR_HI", 3)],
    # functions without a return statement (the original returned whatever r3 held; GCC 15 treats running off
    # the end as unreachable and builds endless loops from it): the values the callers expect
    # PSP port: GCC drops the base-class vptr store at the end of a destructor (lifetime DSE), so a deleted camera
    # (m_Free, ~CameraMotion poisons it with 9s) keeps a poisoned vptr; the next `delete m_pProc` on the stale
    # pointer jumped into 0x09090909 (r222, r229). Clear the pointer after each delete.
    "src/game/cam_ctrl.cpp": [("delete m_pProc;", "delete m_pProc; m_pProc = NULL;   // PSP port: stale pointer", 9)],
    # streamed music (port/glue/snd.c): the stream state machine runs as is; DVD reads, ARAM DMA and the AX voices are replaced
    "src/game/snd_str0.cpp": [
        ("u32 Snd_str_prepare(u16 blk_no, u16 req_no, char* name, s8 no)\n{\n",
         "static int re4_str_blk;   // PSP port: the stream block of the request (Snd_str_init needs it for the music player)\n"
         "u32 Snd_str_prepare(u16 blk_no, u16 req_no, char* name, s8 no)\n{\n    re4_str_blk = blk_no;\n", 1),
        ("    if (Snd_str_ax_voice_init(str, rit->ch, rit->poly) == 1) {",
         "    if (re4_snd_str) re4_mus_prep(idx, re4_str_blk, rit->str_no, shd->rate, shd->flag, shd->samples, shd->lptop_nbl, shd->lpend_nbl);   // PSP port\n"
         "    if (Snd_str_ax_voice_init(str, rit->ch, rit->poly) == 1) {", 1)],
    "src/game/snd_str2.cpp": [
        ("void Snd_str_dvd_read_sub(SND_STR* str)\n{\n    u32 blks;\n    u8* dst;\n",
         "void Snd_str_dvd_read_sub(SND_STR* str)\n{\n    u32 blks;\n    u8* dst;\n\n"
         "    if (re4_snd_str) {   // PSP port: no DVD ring; \"ready\" (status 2) when the music player has its first data\n"
         "        if (!(str->be_flag & 0x2) && re4_mus_ready(str->work_id)) {\n            str->be_flag &= ~0x4;\n            str->be_flag |= 0x2;\n        }\n"
         "        return;\n    }\n", 1),
        ("void Snd_str_aram_dma_sub(SND_STR* str)\n{\n    u8* src;\n    u32 ofs;\n",
         "void Snd_str_aram_dma_sub(SND_STR* str)\n{\n    u8* src;\n    u32 ofs;\n\n    if (re4_snd_str) return;   // PSP port: no ARAM ring\n", 1),
        ("void Snd_str_get_now_play_nbl(SND_STR* str)\n{\n    u32 cur;\n",
         "void Snd_str_get_now_play_nbl(SND_STR* str)\n{\n    u32 cur;\n\n"
         "    if (re4_snd_str) {   // PSP port: the music player ended (voice state 0): end the stream like the one-shot voice would\n"
         "        if (str->now_play_idx != -1 && str->ax_voice_l->pb.state == 0) {\n            str_play_end(str);\n        }\n        return;\n    }\n", 1)],
    "src/game/snd_str3.cpp": [
        ("    str->ax_voice_l = AXAcquireVoice(31, cb_str_voice_drop, 0);",
         "    str->ax_voice_l = re4_snd_str ? (AXVPB*) re4_mus_voice(str->work_id, 0) : AXAcquireVoice(31, cb_str_voice_drop, 0);   // PSP port: music player voice", 1),
        ("    str->ax_voice_r = AXAcquireVoice(31, cb_str_voice_drop, 0);",
         "    str->ax_voice_r = re4_snd_str ? (AXVPB*) re4_mus_voice(str->work_id, 1) : AXAcquireVoice(31, cb_str_voice_drop, 0);", 1)],
    "src/game/snd_str4.cpp": [
        ("    str->file_pos = str->buff_one * pos;\n",
         "    str->file_pos = str->buff_one * pos;\n    if (re4_snd_str) re4_mus_seek(str->work_id, ((str->shd_flag & 0x1) ? 28672u : 57344u) * pos);   // PSP port\n", 1)],
    # PSP port (2026-11-27): movies through port/glue/mov.c (offline GE DXT1 frames + VAG audio, no CRI Sofdec, no firmware
    # codecs). The game heap is not swapped out to ARAM: mov.c's buffers come from the glue heap.
    "src/game/sofdec.cpp": [
        ("int cSofdec::initWork(const char* fname)\n{\n    if (Dvd.FileExistCheck(fname, NULL) == -1) {",
         "extern \"C\" int re4_mov_exists(const char*);   // PSP port: port/glue/mov.c\n"
         "int cSofdec::initWork(const char* fname)\n{\n    if (!re4_mov_exists(fname)) {   // PSP port: the converted NAME.pmf (installed assets have no .sfd)", 1),
        ("void cSofdec::initApp(const char* fname)\n{",
         "extern \"C\" { int re4_mov_open(const char*); int re4_mov_tick(void); int re4_mov_started(void); void re4_mov_draw(void);\n"
         "               void re4_mov_pause(int); void re4_mov_close(void); }   // PSP port: port/glue/mov.c\n"
         "void cSofdec::initApp(const char* fname)\n{", 1),
        ("    strcpy(m_ap_obj.fname, fname);\n",
         "    strcpy(m_ap_obj.fname, fname);\n    m_ap_obj.disp_flag = 0; m_width = 480; m_height = 272; re4_mov_open(fname); return;   // PSP port\n", 1),
        ("int cSofdec::startApp()\n{\n", "int cSofdec::startApp()\n{\n    return 1;   // PSP port: mov.c opened in initApp\n", 1),
        ("    ADXM_ExecMain();\n", "    {   // PSP port: mov.c\n        int r = re4_mov_tick();\n        m_ap_obj.mwstat = re4_mov_started() ? 2 : 1;\n        return r;\n    }\n    ADXM_ExecMain();\n", 1),
        ("        drawTex();\n", "        re4_mov_draw();   // PSP port\n", 1),
        ("    mwPlyDestroy(m_ap_obj.mwply);\n", "    re4_mov_close();   // PSP port\n", 1),
        ("    Mem_free(m_ap_obj.mwsfd_wkadr);\n    if (m_scn_ctrl", "    if (m_ap_obj.mwsfd_wkadr) Mem_free(m_ap_obj.mwsfd_wkadr);   // PSP port: never allocated\n    if (m_scn_ctrl", 1),
        ("    if (Screen.width != 512.0f) {", "    if (0) {   // PSP port: the movie quad covers the screen as it is", 1),
        ("    if (!StaFlagChk(pG, STA_TITLE)) {\n        MemDestroyHeap(11);", "    if (0) {   // PSP port: no heap swap\n        MemDestroyHeap(11);", 1),
        ("    if (!StaFlagChk(pG, STA_TITLE)) {\n        m_save_cur_heap", "    if (0) {   // PSP port: no heap swap (mov.c uses the glue heap)\n        m_save_cur_heap", 1),
        ("    mwPlyPause(m_ap_obj.mwply, sw);", "    re4_mov_pause(sw);   // PSP port", 1)],
    # PSP port: a room without an EAR table = outside every area
    "src/game/esp_app.cpp": [("    ent = sys->Area_addr->ent;\n    for (i = 0; i < sys->Area_addr->num; i++, ent++) {\n        if (AreaHitCheck(&ent->area, pos) == 1) {\n            if (ent->flag & 1) {",
                              "    if (sys->Area_addr == NULL) {   // PSP port: no effect areas\n        return 0;\n    }\n    ent = sys->Area_addr->ent;\n    for (i = 0; i < sys->Area_addr->num; i++, ent++) {\n        if (AreaHitCheck(&ent->area, pos) == 1) {\n            if (ent->flag & 1) {", 1),
                             ("    ent = sys->Area_addr->ent;\n    for (i = 0; i < sys->Area_addr->num; i++, ent++) {\n        if (areaNo == ent->area_no) {",
                              "    if (sys->Area_addr == NULL) {   // PSP port: no effect areas\n        return 0;\n    }\n    ent = sys->Area_addr->ent;\n    for (i = 0; i < sys->Area_addr->num; i++, ent++) {\n        if (areaNo == ent->area_no) {", 1)],
    "src/game/dvd.cpp": [("    DVD_READINFO info;\n\n    if (readCheckMain(id, &info) == 1) {",
                          "    DVD_READINFO info;\n    int r_ = readCheckMain(id, &info);   // PSP port: returned at the end\n\n    if (r_ == 1) {", 1),
                         ("            t = (*ph)->sndType;\n", "            t = (*ph)->sndType;\n            if (re4_sound_off) { *ph += 2; return; }   // PSP port: sound off - skip sound blocks\n", 2),
                         ("            *addr = (void*) info.start_addr[0][0];\n        }\n    }\n}",
                          "            *addr = (void*) info.start_addr[0][0];\n        }\n    }\n    return r_;\n}", 1),
                         # PSP port: a queue step runs with "interrupts off" (the glue's big lock). On the GameCube the
                         # interrupt task is only suspended at vblank; on the PSP it can stop anywhere, also inside a step,
                         # and a blocking read on another thread (blockRead / ReadNblk2Blk) then ran the same step again
                         # (a queue left at readMain step 4: load hang). The vblank thread suspends the task under the same
                         # lock, so no step is cut in two either.
                         ("    (this->*func_tbl[m_Rno0])();\n",
                          "    BOOL lv_ = OSDisableInterrupts();\n    (this->*func_tbl[m_Rno0])();\n    OSRestoreInterrupts(lv_);\n", 1)],
    "src/game/item.cpp": [("    FlagOn(m_pAvailable, id);\n}", "    FlagOn(m_pAvailable, id);\n    return 0;   // PSP port: no return in the original\n}", 1)],
    "src/game/emwindow.cpp": [("    EstSet(0, -1, &p, &r, eff, (u8) id, 0x801, ESP_CORE_KIND_NONE, 0, 0);\n}",
                               "    EstSet(0, -1, &p, &r, eff, (u8) id, 0x801, ESP_CORE_KIND_NONE, 0, 0);\n    return 0;   // PSP port: no return in the original\n}", 1)],
    "src/game/objRocket.cpp": [("$APPEND$", "\n// PSP port: the module copies call this instantiation\n"
                                "template void cManager<cObj>::destroyNow(cObj*);\n", 0)],
}


def _check_patch_keys():
    src = open(os.path.abspath(__file__)).read()
    body = src[src.index("PATCHES = {"):]
    body = body[:body.index("\n}\n")]
    keys = re.findall(r'^    "([^"]+)": \[', body, re.M)
    dup = sorted({k for k in keys if keys.count(k) > 1})
    if dup:
        sys.exit("prep: PATCHES has duplicate keys (the later one wins silently): %s" % ", ".join(dup))


_check_patch_keys()


def patch(rel, text):
    for old, new, cnt in PATCHES.get(rel.replace(os.sep, "/"), ()):
        if old == "$APPEND$":
            text += new
            continue
        if text.count(old) != cnt:
            raise SystemExit("prep: patch for %s expects %d x %r, found %d" % (rel, cnt, old, text.count(old)))
        text = text.replace(old, new)
    return text


sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from func_patches import FUNCS  # noqa: E402

# asm-label aliases to GCC 2.95 mangled names (calls under another signature): the GCC 15 names of the same functions
OLD_LABELS = {
    "Filter09Render__Fv": "_Z14Filter09Renderv",
    "ScreenReSize__FUsUs": "_Z12ScreenReSizett",
    "SetCallBack__7cObjScrPFP4cObj_v": "_ZN7cObjScr11SetCallBackEPFvP4cObjE",
    "SndCall__FUsUsP3VeciiP5cUnit": "_Z7SndCallttP3VeciiP5cUnit",
    "FlgOnStatus__5EventUl": "re4_evt_flg_on_status",      # inline in event.h: port/src/psp/compat.cpp
}
OLD_LABEL = re.compile(r'asm\("(%s)"\)' % "|".join(re.escape(k) for k in OLD_LABELS))
LC_ADDR = re.compile(r'\b0x[eE]0000000\b')


def func_patch(rel, text):
    for sig, body in FUNCS.get(rel.replace(os.sep, "/"), ()):
        i = text.find(sig + "\n{")
        if i < 0 or text.find(sig + "\n{", i + 1) >= 0:
            raise SystemExit("prep: function %r not found once in %s" % (sig, rel))
        j = text.find("\n}\n", i)
        text = text[:i] + body.lstrip("\n").rstrip("\n") + text[j + 2:]
    return text


def libc_wrap(rel, text):
    """the decomp's libc headers as C linkage for C++ units (GCC 2.95 tolerated the mix)"""
    r = rel.replace(os.sep, "/")
    if not r.startswith("include/libc/") or not r.endswith(".h") or 'extern "C"' in text:
        return text
    return '#ifdef __cplusplus\nextern "C" {\n#endif\n' + text + '\n#ifdef __cplusplus\n}\n#endif\n'


def put(dst, data):
    if os.path.exists(dst):
        with open(dst, "rb") as f:
            if f.read() == data:
                return False
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    with open(dst, "wb") as f:
        f.write(data)
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
    a = ap.parse_args()
    dec, port, tree = (os.path.join(a.root, d) for d in ("decomp", "port", "build/tree"))
    changed = rewrites = files = 0
    for top in ("src", "include"):
        for dirpath, dirs, names in os.walk(os.path.join(dec, top)):
            for name in names:
                if not name.endswith(EXTS) and "." in name:
                    continue
                src = os.path.join(dirpath, name)
                rel = os.path.relpath(src, dec)
                over = os.path.join(port, rel)
                if os.path.exists(over):
                    data = open(over, "rb").read()
                else:
                    text = open(src, "rb").read().decode("latin-1")
                    text, n = rewrite(func_patch(rel, patch(rel, text)), rel)
                    text = libc_wrap(rel, text)
                    text, k = sound_off(rel, text)
                    n += k
                    text, k = gc_memmap(rel, text)
                    n += k
                    text, k = OLD_LABEL.subn(lambda m: 'asm("%s")' % OLD_LABELS[m.group(1)], text)
                    n += k
                    if rel.startswith("src"):
                        text, k = LC_ADDR.subn("((u32)re4_lc)", text)
                        n += k
                    rewrites += n
                    data = text.encode("latin-1")
                files += 1
                changed += put(os.path.join(tree, rel), data)
    # overrides that add files (no decomp counterpart)
    for top in ("src", "include"):
        for dirpath, dirs, names in os.walk(os.path.join(port, top)):
            for name in names:
                rel = os.path.relpath(os.path.join(dirpath, name), port)
                if not os.path.exists(os.path.join(dec, rel)):
                    changed += put(os.path.join(tree, rel), open(os.path.join(port, rel), "rb").read())
    # the GE immediate-draw API (port/glue/ge_imm.h) for game code
    changed += put(os.path.join(tree, "include", "ge_imm.h"), open(os.path.join(a.root, "port", "glue", "ge_imm.h"), "rb").read())
    print("prep: %d files, %d rewritten spots, %d changed" % (files, rewrites, changed))
    if UNTIED_ASM:   # outputs of empty asms not tied to an input: undefined values in GCC, check them by hand
        open(os.path.join(a.root, "build", "untied_asm.txt"), "w").write("\n".join(sorted(set(UNTIED_ASM))) + "\n")
        print("prep: %d empty asm outputs not tied to an input -> build/untied_asm.txt" % len(set(UNTIED_ASM)))


if __name__ == "__main__":
    sys.exit(main())
