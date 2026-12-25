#!/usr/bin/env python3
"""Link the PSP program: build/obj/game_all.o (build.py) + port/pspsys (PSP entry) + the SDK glue (when present) +
generated stubs for whatever is still undefined (temporary: each prints its name on the first call and returns 0),
with the PSP SDK's build.mak -> build/link/re4.prx and EBOOT.PBP (64 MB mode).

usage: link.py [--glue DIR_WITH_.a_OR_.o] [--hot-order FILE]"""
import argparse
import glob
import hashlib
from fnmatch import fnmatchcase
import os
import re
import struct
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
L = os.path.join(ROOT, "build", "link")
PSPDEV = os.environ.get("PSPDEV", os.path.expanduser("~/pspdev"))
THIRD = os.path.join(ROOT, "port", "third_party")      # Media Engine libraries (sources), built into ME
ME = os.path.join(ROOT, "build", "me")                # make gets relative paths: the repository path may hold spaces

MAKEFILE = """TARGET = re4
OBJS = psp_main.o {portglue} stubs.o game_all.o {glue}
BUILD_PRX = 1
PSP_FW_VERSION = 661
PSP_LARGE_MEMORY = 1
INCDIR = {third}
LIBDIR = {me}
CFLAGS = {opt} -G0 -g -Wall -ffunction-sections -fdata-sections{defines}
CXXFLAGS = $(CFLAGS)
PROFILE_OBJECTS = {profile_objects}
ifneq ($(strip $(PROFILE_OBJECTS)),)
$(PROFILE_OBJECTS): CFLAGS += -finstrument-functions
endif
LIBS = -lpspsascore -lpspdmac -lpspmpeg -lpspatrac3 -lpspaudio -lpspgum -lpspgu -lpsppower -lme-mist -lme-core -lme-core-lib -lme-core-mapper -lpspkubridge -lstdc++ -lz -lm
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Resident Evil 4 (PSP port)
PSP_EBOOT_ICON = $(or $(wildcard ../../port/assets/ICON0.png),NULL)
PSP_EBOOT_PIC0 = $(or $(wildcard ../../port/assets/PIC0.png),NULL)
PSP_EBOOT_PIC1 = $(or $(wildcard ../../port/assets/PIC1.png),NULL)
PSP_EBOOT_SND0 = $(or $(wildcard ../../port/assets/SND0.at3),NULL)
PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
# unreferenced functions and data dropped; linkfile_gc.prx = the SDK script with KEEP on the import / export tables
LDFLAGS := $(subst $(PSPSDK)/lib/linkfile.prx,linkfile_gc.prx,$(LDFLAGS)) -Wl,--gc-sections
"""


STUB_MAKEFILE = """TARGET = re4stub
OBJS = stub_main.o
BUILD_PRX = 1
PSP_FW_VERSION = 661
PSP_LARGE_MEMORY = 1
CFLAGS = -O2 -G0 -Wall -fno-asynchronous-unwind-tables
LIBS = -lpsppower
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Resident Evil 4 (PSP port)
PSP_EBOOT_ICON = $(or $(wildcard ../../../port/assets/ICON0.png),NULL)
PSP_EBOOT_PIC0 = $(or $(wildcard ../../../port/assets/PIC0.png),NULL)
PSP_EBOOT_PIC1 = $(or $(wildcard ../../../port/assets/PIC1.png),NULL)
PSP_EBOOT_SND0 = $(or $(wildcard ../../../port/assets/SND0.at3),NULL)
PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
"""
RUNTIME_KB = 3072   # beyond image + heap + main stack: game thread (1 MB), task stacks, ARAM pages; measured need on a device: unknown


def make(env, d=None):
    return subprocess.run(["make", "-j4"], cwd=d or L, env=env, capture_output=True, text=True)


LOADSTORE = {0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x28, 0x29, 0x2A, 0x2B, 0x2E, 0x31, 0x35, 0x39, 0x3D}   # lb..swr, lwc1 ldc1 swc1 sdc1


def stub_data_names(L, und):
    """Undefined names used as variables: a GPREL16 relocation, or a LO16 one on a load / store. A name with a jal
    (R_MIPS_26) is a function; an address taken (addiu: callbacks) passes. Cached by the objects' contents."""
    objs = sorted(o for o in glob.glob(os.path.join(L, "*.o")) if os.path.basename(o) != "stubs.o")
    # contents (link.py rebuilds every object); psp_main.o by size: it carries the build time
    key = repr([(o, os.path.getsize(o) if o.endswith("psp_main.o") else hashlib.sha1(open(o, "rb").read()).hexdigest())
                for o in objs] + und)
    cache = os.path.join(L, ".stubcheck")
    if os.path.exists(cache) and open(cache).read().split("\n", 1)[0] == hashlib.sha1(key.encode()).hexdigest():
        return [n for n in open(cache).read().split("\n")[1:] if n]
    names, refs, calls = set(und), [], set()
    for o in objs:
        out = subprocess.run([os.path.join(PSPDEV, "bin", "psp-readelf"), "-rW", o], capture_output=True, text=True).stdout
        sec = None
        for ln in out.splitlines():
            m = re.match(r"Relocation section '\.rel(\S+)'", ln)
            if m:
                sec = m.group(1)
                continue
            f = ln.split()
            if len(f) >= 5 and f[-1] in names:
                if f[2] == "R_MIPS_26":
                    calls.add(f[-1])
                elif f[2] in ("R_MIPS_LO16", "R_MIPS_GPREL16"):
                    refs.append((o, sec, int(f[0], 16), f[2], f[-1]))
    data, words = set(), {}
    for o, sec, off, typ, n in refs:
        if n in calls or n in data:
            continue
        if typ == "R_MIPS_GPREL16":
            data.add(n)
            continue
        if (o, sec) not in words:
            tmp = os.path.join(L, ".stubcheck.bin")
            subprocess.run([os.path.join(PSPDEV, "bin", "psp-objcopy"), "-O", "binary", "--only-section=" + sec, o, tmp], check=True)
            words[(o, sec)] = open(tmp, "rb").read()
            os.remove(tmp)
        b = words[(o, sec)]
        if off + 4 <= len(b) and struct.unpack_from("<I", b, off)[0] >> 26 in LOADSTORE:
            data.add(n)
    data = sorted(data)
    open(cache, "w").write(hashlib.sha1(key.encode()).hexdigest() + "\n" + "\n".join(data))
    return data


def build_stub(env):
    """build/link/stub/: the device package's boot stub (EBOOT.PBP) + re4.prx (the game). build/link/EBOOT.PBP stays the
    single-file build that run.sh / pprun.sh use."""
    S = os.path.join(L, "stub")
    os.makedirs(S, exist_ok=True)
    out = subprocess.run([os.path.join(PSPDEV, "bin", "psp-size"), os.path.join(L, "re4.elf")], capture_output=True, text=True).stdout.split()
    image_kb = (int(out[9]) + 1023) // 1024                                 # text + data + bss (psp-size "dec")
    heap_kb = int(re.search(r"RE4_HEAP_KB (\d+)", open(os.path.join(ROOT, "port", "pspsys", "heap_kb.h")).read()).group(1))
    late_kb = int(re.search(r"#define RE4_LATE_KB (\d+)", open(os.path.join(ROOT, "port", "glue", "os.c")).read()).group(1))
    if image_kb >= 32 * 1024:
        sys.exit("link: image %d KB: the firmware refuses a PRX image of 32 MB or more (LoadModule 0x80020148); move buffers to runtime blocks (gcram.c re4_bufs_init)" % image_kb)
    need = image_kb + late_kb + heap_kb + 256 + RUNTIME_KB                          # 256 = the game's main-thread stack (crt0 default)
    open(os.path.join(S, "stub_cfg.h"), "w").write("#define IMAGE_KB %d\n#define REQUIRED_KB %d\n" % (image_kb, need))
    shutil.copy(os.path.join(ROOT, "port", "pspsys", "stub_main.c"), S)
    open(os.path.join(S, "Makefile"), "w").write(STUB_MAKEFILE)
    for f in ("re4stub.elf", "re4stub.prx", "EBOOT.PBP", "stub_main.o", "PARAM.SFO"):
        if os.path.exists(os.path.join(S, f)):
            os.remove(os.path.join(S, f))
    r = make(env, S)
    if r.returncode or not os.path.exists(os.path.join(S, "EBOOT.PBP")):
        sys.exit("stub link failed:\n" + "\n".join((r.stdout + r.stderr).splitlines()[-30:]))
    shutil.copy(os.path.join(L, "re4.prx"), S)
    print("stub: need %d KB (image %d + late buffers %d + heap %d + 256 + %d), EBOOT %d KB" % (need, image_kb, late_kb, heap_kb, RUNTIME_KB,
          os.path.getsize(os.path.join(S, "EBOOT.PBP")) // 1024))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--glue", help="directory with the SDK glue objects / libraries")
    ap.add_argument("--hot-order", help="override the hot function order for a layout comparison")
    ap.add_argument("--scratch-concat", action="store_true", help="build the matrix-concat scratchpad experiment")
    a = ap.parse_args()
    hof = a.hot_order or os.path.join(ROOT, "port", "tools", "hot_order.txt")
    hot = []
    if os.path.isfile(hof):
        with open(hof) as order:
            hot = [line.partition("#")[0].strip() for line in order]
        hot = [symbol for symbol in hot if symbol]
        if any(not re.fullmatch(r"[A-Za-z0-9_.$]+", symbol) for symbol in hot):
            ap.error("hot order must contain one linker symbol per line")
    elif a.hot_order:
        ap.error("hot order file does not exist")
    os.makedirs(L, exist_ok=True)
    shutil.copy(os.path.join(ROOT, "port", "pspsys", "psp_main.c"), L)
    shutil.copy(os.path.join(ROOT, "port", "pspsys", "heap_kb.h"), L)
    shutil.copy(os.path.join(ROOT, "port", "include", "psp_bone_words.h"), L)
    shutil.copy(os.path.join(ROOT, "port", "include", "psp_route_batch.h"), L)
    shutil.copy(os.path.join(ROOT, "port", "include", "psp_ot_batch.h"), L)
    shutil.copy(os.path.join(ROOT, "port", "include", "psp_sat_batch.h"), L)
    portglue = []
    if not a.glue:                       # the port's own minimal glue (port/glue) until the real glue layer is given
        for f in sorted(os.listdir(os.path.join(ROOT, "port", "glue"))):
            if f.endswith((".c", ".cpp", ".h")):
                shutil.copy(os.path.join(ROOT, "port", "glue", f), L)
                if f.endswith((".c", ".cpp")):
                    portglue.append(os.path.splitext(f)[0] + ".o")
        shutil.rmtree(os.path.join(L, "gx"), ignore_errors=True)
        shutil.copytree(os.path.join(ROOT, "port", "glue", "gx"), os.path.join(L, "gx"))   # the parts of gx.c
    profiling = bool(os.environ.get("RE4_FNPROF"))
    patterns = [p.strip() for p in os.environ.get("RE4_FNPROF_FILES", "").split(",") if p.strip()]
    mode = "fnprof:" + ",".join(patterns) if profiling else "normal"
    defines = " -DRE4_FNPROF=1" if profiling else ""
    opt = os.environ.get("RE4_GLUE_OPT", "-O2")   # glue optimisation level (code-size / I-cache A/B)
    if opt != "-O2":
        mode += ":" + opt
    if os.environ.get("RE4_SCCOUNT"):     # syscall counter probe (port/glue/sccount.c): wraps its SC_LIST names
        mode += ":sccount"
        defines += " -DRE4_SCCOUNT=1"
    if a.scratch_concat:
        mode += ":scratch-concat"
        defines += " -DRE4_SCRATCH_CONCAT=1"
    profile_objects = []
    if profiling:
        for obj in ["psp_main.o", "stubs.o", *portglue]:
            if obj in ("me.o", "me_task.o", "me_worker.o"):  # The Media Engine must not enter the main CPU's profiler.
                continue
            source = obj[:-2] + ".c"
            if obj == "fnprof.o" or not patterns or any(fnmatchcase(source, p) for p in patterns):
                profile_objects.append(obj)
    mk = os.path.join(L, ".mode")
    if (open(mk).read() if os.path.exists(mk) else "normal") != mode:
        for o in glob.glob(os.path.join(L, "*.o")):
            os.remove(o)
    open(mk, "w").write(mode)
    shutil.copy(os.path.join(ROOT, "build", "obj_fnprof" if os.environ.get("RE4_FNPROF") else "obj", "game_all.o"), L)
    glue = []
    if a.glue:
        glue = sorted(glob.glob(os.path.join(a.glue, "*.o")) + glob.glob(os.path.join(a.glue, "*.a")))
    lf = open(os.path.join(PSPDEV, "psp", "sdk", "lib", "linkfile.prx")).read()
    for sec in (".lib.ent.top", ".lib.ent.btm", ".lib.stub.top", ".lib.stub.btm", ".lib.ent", ".lib.stub",
                ".rodata.sceResident", ".rodata.sceVstub"):
        lf = lf.replace("{ *(%s) " % sec, "{ KEEP(*(%s)) " % sec)
    assert lf.count("KEEP(*(.lib.") == 6 and "KEEP(*(.rodata.sceVstub))" in lf, "linkfile.prx changed"
    # Group cold code first, then place the selected hot sections in order.
    # Check cache set occupancy and device counters after relinking.
    gen = "*(.text .stub .text.* .gnu.linkonce.t.*)"
    assert lf.count(gen) == 1, "linkfile.prx .text changed"
    lf = lf.replace(gen, "*(.text.unlikely .text.unlikely.*)\n    " + "".join("*(.text.%s)\n    " % h for h in hot) + gen)
    open(os.path.join(L, "linkfile_gc.prx"), "w").write(lf)
    mkf = MAKEFILE
    if os.environ.get("RE4_SCCOUNT"):
        src = open(os.path.join(ROOT, "port", "glue", "sccount.c")).read()
        names = re.findall(r"X\((\w+)\)", src.split("#define SC_LIST", 1)[1].split("enum", 1)[0]) + ["sceKernelGetSystemTimeWide"]
        mkf += "LDFLAGS += " + " ".join("-Wl,--wrap=" + n for n in names) + "\n"
    open(os.path.join(L, "Makefile"), "w").write(mkf.format(
        third=os.path.relpath(THIRD, L), me=os.path.relpath(ME, L), glue=" ".join(glue), portglue=" ".join(portglue),
        opt=opt, defines=defines, profile_objects=" ".join(profile_objects)))
    env = dict(os.environ, PSPDEV=PSPDEV, PATH=os.path.join(PSPDEV, "bin") + os.pathsep + os.environ["PATH"])
    r = subprocess.run(["make", "-C", THIRD, "OUT=" + os.path.relpath(ME, THIRD)], env=env, capture_output=True, text=True)
    if r.returncode:
        sys.exit("link: Media Engine libraries failed:\n" + r.stdout + r.stderr)
    open(os.path.join(L, "stubs.c"), "w").write("/* no stubs yet */\n")
    for f in ("re4.elf", "re4.prx", "EBOOT.PBP", "stubs.o"):
        if os.path.exists(os.path.join(L, f)):
            os.remove(os.path.join(L, f))
    r = make(env)
    und = sorted(set(re.findall(r"undefined reference to `([^']+)'", r.stdout + r.stderr)))
    bad = [u for u in und if not re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", u)]
    if bad:
        sys.exit("link: undefined names that are not C identifiers (need a real definition):\n  " + "\n  ".join(bad[:40]))
    data = stub_data_names(L, und)
    if data:
        sys.exit("link: undefined names the code reads or writes as variables (a function stub would hand it code bytes;"
                 " glue_scenelight_ambient, 2026-12-20). Define them:\n  " + "\n  ".join(data))
    with open(os.path.join(L, "stubs.c"), "w") as f:
        f.write("/* generated by port/tools/link.py: TEMPORARY stand-ins for the SDK glue (%d names). Each prints its name\n"
                " * on the first call and returns 0. Replace them with the glue layer. */\n#include <stdio.h>\n" % len(und))
        f.write("static void re4_stub_hit(const char *n, int *seen) { if (!*seen) { *seen = 1; printf(\"re4 stub: %s\\n\", n); } }\n")
        for u in und:
            f.write("int %s(void) { static int seen; re4_stub_hit(\"%s\", &seen); return 0; }\n" % (u, u))
    with open(os.path.join(ROOT, "build", "stubbed.txt"), "w") as f:
        f.write("\n".join(und) + "\n")
    if os.path.exists(os.path.join(L, "stubs.o")):
        os.remove(os.path.join(L, "stubs.o"))
    r = make(env)
    if r.returncode or not os.path.exists(os.path.join(L, "EBOOT.PBP")):
        sys.exit("link failed:\n" + "\n".join((r.stdout + r.stderr).splitlines()[-30:]))
    print("link: %d names stubbed (build/stubbed.txt); %s" % (len(und), ", ".join(
        "%s %.1f MB" % (f, os.path.getsize(os.path.join(L, f)) / 1e6) for f in ("re4.prx", "EBOOT.PBP"))))
    build_stub(env)


if __name__ == "__main__":
    main()
