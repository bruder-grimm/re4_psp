#!/usr/bin/env python3
"""PSP build of the RE4 GameCube decomp (game code only; the SDK comes from the glue layer).

  prep.py -> build/tree (rewritten copy of the decomp + port overrides)
  manifest.py -> build/manifest.json (main units, REL modules)
  compile: build/obj/main/<unit>.o, build/obj/mod/<mod>/<unit>.o (REL_MODULE=<mod>, the module's flags), port/src/psp/*
  module link: build/obj/mod/<mod>.o = ld -r of the module's units, every defined symbol local except its entry points,
               renamed <mod>__prolog / <mod>__epilog / <mod>__unresolved (each REL carries its own copies of shared
               objects like st1.cpp / em_wrap.cpp, so nothing may collide)
  module table: build/gen/rel_table.c (module id -> name, entry points) for the static REL loader (port/src/psp/rel.cpp)
  undefined: build/undefined.txt = what the game still needs from outside (SDK glue, C library)

usage: build.py [-j N] [--clean]"""
import argparse
import concurrent.futures as cf
from fnmatch import fnmatchcase
import json
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TREE = os.path.join(ROOT, "build", "tree")
OBJ = os.path.join(ROOT, "build", "obj_fnprof" if os.environ.get("RE4_FNPROF") else "obj")   # RE4_FNPROF=1: fnprof.c build
GEN = os.path.join(ROOT, "build", "gen")
PSPDEV = os.environ.get("PSPDEV", os.path.expanduser("~/pspdev"))
BIN = os.path.join(PSPDEV, "bin")
ENTRY = ("_prolog", "_epilog", "_unresolved")
# sources compiled into several modules whose copies are identical: only the first module (sorted) links one, the
# others use its symbols. em10.cpp is the Ganado code of the 16 modules em10..em20 (~300 KB each); its one per-module
# variable, Em10SetFunc, is kept per module slot and per enemy (prep.py read.cpp / em.cpp / em10.cpp patches).
SHARED_UNITS = {"em10/em10.cpp"}

COMMON = ["-c", "-O2", "-G0", "-fno-asynchronous-unwind-tables", "-fno-exceptions", "-fno-math-errno", "-ffunction-sections", "-fdata-sections",   # sections: link.py --gc-sections
          # the game has loops that run past their arrays; GCC took that as "never happens" and dropped the exit test
          "-mno-check-zero-division",   # the GameCube does not trap on x / 0, its code relies on it (r50e crashed, 2026-12-25)
          "-fno-aggressive-loop-optimizations",
           "-nostdinc", "-include", "psp_prelude.h", "-I", "include", "-I", "src", "-I", "include/libc",
          "-DVERSION_G4BE08", "-DBUILD_VERSION=0", "-DNDEBUG=1", "-DRE4_PSP=1", "-w"]
CXX = ["-std=gnu++98", "-fpermissive", "-fno-access-control"]
C = ["-std=gnu99", "-fpermissive", "-fgnu89-inline"]


def tool(name):
    return os.path.join(BIN, "psp-" + name)


def newer(out, deps):
    if not os.path.exists(out):
        return True
    t = os.path.getmtime(out)
    return any(os.path.getmtime(d) > t for d in deps if os.path.exists(d))


def mod_opt(mod):
    """REL modules: -Os unless named in RE4_MOD_O2 (comma list of prefixes; default the Ganado modules em10-em20 and the
    stage modules: -0.23 ms on the device, docs/devlog.md P3; RE4_MOD_O2=none for all -Os); env RE4_MOD_OPT
    overrides the default."""
    hot = [p for p in os.environ.get("RE4_MOD_O2", "em1,em20,st").split(",") if p and p != "none"]
    return [] if any(mod.startswith(p) for p in hot) else [os.environ.get("RE4_MOD_OPT", "-Os")]


def compile_one(job):
    src, out, extra = job
    path = os.path.join(TREE, "src", src)
    deps = [path, os.path.join(TREE, "include", "psp_prelude.h")]
    dfile = out[:-2] + ".d"
    if os.path.exists(dfile):                          # the headers it included last time (gcc -MMD)
        txt = open(dfile).read().replace("\\\n", " ")
        deps += [d if os.path.isabs(d) else os.path.join(TREE, d) for d in txt.split(":", 1)[-1].split()]
    elif os.path.exists(out):
        deps.append(out + ".nodeps")                   # never built with dependency tracking: rebuild once
        os.remove(out)
    cc = tool("gcc") if src.endswith(".c") else tool("g++")
    fnp = []
    if os.environ.get("RE4_FNPROF"):
        fnp = ["-DRE4_FNPROF=1"]
        patterns = [p.strip() for p in os.environ.get("RE4_FNPROF_FILES", "").split(",") if p.strip()]
        if "-DRE4_ME_POSE=1" not in extra and (not patterns or any(fnmatchcase(src, p) for p in patterns)):   # the ME copy calls nothing outside itself
            fnp.append("-finstrument-functions")
    cmd = [cc] + COMMON + fnp + (C if src.endswith(".c") else CXX) + extra + ["-MMD", "-MF", out[:-2] + ".d", os.path.join("src", src), "-o", out]
    # the command beside the object: a flag change (RE4_MOD_O2 / RE4_MOD_OPT / RE4_FNPROF) rebuilds it even when no file is newer
    stamp, line = out[:-2] + ".cmd", " ".join(cmd)
    same = os.path.exists(stamp) and open(stamp).read() == line
    if same and not newer(out, deps):
        return None
    os.makedirs(os.path.dirname(out), exist_ok=True)
    r = subprocess.run(cmd, cwd=TREE, capture_output=True, text=True)
    if r.returncode:
        if os.path.exists(stamp):
            os.remove(stamp)
        return "%s: %s" % (src, "\n".join(l for l in r.stderr.splitlines() if "rror" in l)[:2000])
    open(stamp, "w").write(line)
    return None


def run(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if r.returncode:
        sys.exit("failed: %s\n%s" % (" ".join(cmd), r.stderr[-3000:]))
    return r.stdout


# The enemy pose code a second time, for the Media Engine (motion.cpp MotionPoseBatch, glue ME_JOB_POSE). The ME has no
# VFPU, no syscalls and no cache in common with the CPU, so it gets its own copy: these units compiled with
# RE4_ME_POSE, cut down to what the entry reaches, every function renamed me_X. Data symbols keep their names (the copy
# reads the game's own variables; its duplicate definitions are weak and lose). A call the copy makes to a function
# outside it becomes me_X too and must be written for the ME (src/psp/me_pose_math.cpp, part of the copy), or the build stops.
ME_POSE_UNITS = ["game/motion.cpp", "game/model.cpp", "game/ik.cpp", "game/math_sub.cpp", "psp/me_pose_math.cpp"]
ME_POSE_ENTRY = "MotionPoseBatch"
VFPU_RE = re.compile(r"\t(lv|sv|ulv|usv|mtv|mfv|mtvc|mfvc|vpfx[std]|v[a-z0-9]+\.[sptq])\b")


def me_pose():
    d = os.path.join(OBJ, "me")
    objs = []
    for u in ME_POSE_UNITS:
        o = os.path.join(d, u.replace("/", "__").rsplit(".", 1)[0] + ".o")
        e = compile_one((u, o, ["-DRE4_ME_POSE=1", "-fno-jump-tables", "-fno-tree-loop-distribute-patterns"]))
        if e:
            sys.exit("build: me_pose: " + e)
        s = o[:-2] + ".s.o"     # no static constructors: the copy must not construct the game's globals again
        run([tool("objcopy"), "-R", ".ctors", "-R", ".init_array", "-R", ".eh_frame", "-R", ".rel.ctors", "-R", ".rel.init_array",
             "-R", ".rel.eh_frame", o, s])
        objs.append(s)
    raw, out = os.path.join(d, "me_raw.o"), os.path.join(d, "me_pose.o")
    run([tool("ld"), "-r", "--gc-sections", "--force-group-allocation", "-u", ME_POSE_ENTRY, "-o", raw] + objs)
    rel = run([tool("objdump"), "-r", raw])
    calls = set(re.findall(r"R_MIPS_26\s+(\S+)", rel))
    used = set(re.findall(r"R_MIPS_\w+\s+(\S+)", rel))     # ld -r leaves the symbols of dropped sections behind
    funcs, data, local_data, und_data = set(), set(), set(), set()
    for l in run([tool("objdump"), "-t", raw]).splitlines():
        if not re.match(r"[0-9a-f]{8} ", l):
            continue
        flags, rest = l[9:16], l[17:].split()
        sec, name, glob = rest[0], rest[-1], flags[0] == "g" or flags[1] == "w"
        if name.startswith(".") or "d" in flags or "f" in flags:      # section and file symbols
            continue
        if sec == "*UND*":
            (funcs if name in calls else und_data).add(name)
        elif sec.startswith(".text"):
            if glob:
                funcs.add(name)
        elif glob:
            data.add(name)
        elif sec.startswith((".data", ".bss", ".sdata", ".sbss")):
            local_data.add(name)
    with open(os.path.join(d, "rename.txt"), "w") as f:
        f.write("".join("%s me_%s\n" % (n, n) for n in sorted(funcs)))
    with open(os.path.join(d, "weak.txt"), "w") as f:
        f.write("".join(n + "\n" for n in sorted(data)))
    run([tool("objcopy"), "--redefine-syms=" + os.path.join(d, "rename.txt")] +
        (["--weaken-symbols=" + os.path.join(d, "weak.txt")] if data else []) + [raw, out])    # objcopy rejects an empty list
    dis = run([tool("objdump"), "-d", out])
    bad = sorted({m.group(1) for m in VFPU_RE.finditer(dis)} | ({"syscall"} if re.search(r"\tsyscall", dis) else set()))
    defined = {l.split()[-1] for l in run([tool("nm"), "--defined-only", out]).splitlines() if l.strip()}
    need = sorted("me_" + n for n in funcs if "me_" + n not in defined)
    with open(os.path.join(ROOT, "build", "me_pose.txt"), "w") as f:
        f.write("functions the ME copy calls from outside (must be written for the ME: src/psp/me_pose_math.cpp):\n  %s\n" % "\n  ".join(need))
        f.write("game variables it reads / writes (the CPU's own):\n  %s\n" % "\n  ".join(sorted((und_data | data) & used)))
        f.write("its own static variables (separate from the CPU's copies):\n  %s\n" % "\n  ".join(sorted(local_data)))
        f.write("indirect calls (jalr): %d\n" % len(re.findall(r"\tjalr\t", dis)))
    if bad:
        sys.exit("build: me_pose: instructions the ME cannot run: %s (psp-objdump -d %s)" % (" ".join(bad), out))
    return out, need


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-j", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--clean", action="store_true")
    a = ap.parse_args()
    if a.clean:
        shutil.rmtree(os.path.join(ROOT, "build", "obj"), ignore_errors=True)
    tools = os.path.join(ROOT, "port", "tools")
    subprocess.run([sys.executable, os.path.join(tools, "prep.py")], check=True)
    subprocess.run([sys.executable, os.path.join(tools, "manifest.py")], check=True)
    man = json.load(open(os.path.join(ROOT, "build", "manifest.json")))
    jobs = []
    for u in man["main"]:
        jobs.append((u, os.path.join(OBJ, "main", u.rsplit(".", 1)[0] + ".o"), []))
    for f in sorted(os.listdir(os.path.join(TREE, "src", "psp"))):
        if f.endswith((".c", ".cpp")):
            jobs.append(("psp/" + f, os.path.join(OBJ, "psp", f.rsplit(".", 1)[0] + ".o"), []))
    for mod, m in man["modules"].items():
        for x in m["units"]:
            jobs.append((x["src"], os.path.join(OBJ, "mod", mod, x["unit"].replace("/", "__").rsplit(".", 1)[0] + ".o"),
                         x["cflags"] + mod_opt(mod)))
    errs = []
    with cf.ThreadPoolExecutor(a.j) as ex:
        for e in ex.map(compile_one, jobs):
            if e:
                errs.append(e)
    if errs:
        sys.exit("build: %d units failed:\n%s" % (len(errs), "\n".join(errs[:20])))
    print("build: %d units compiled / up to date" % len(jobs))
    # module links: pass 1 = one relocatable per module
    os.makedirs(GEN, exist_ok=True)
    mods = sorted(man["modules"])
    relo = {}
    shared = {}                                   # SHARED_UNITS source -> the one module that links it
    for mod in mods:
        m = man["modules"][mod]
        objs = [os.path.join(OBJ, "mod", mod, x["unit"].replace("/", "__").rsplit(".", 1)[0] + ".o") for x in m["units"]
                if shared.setdefault(x["src"], mod) == mod or x["src"] not in SHARED_UNITS]
        relo[mod] = os.path.join(OBJ, "mod", mod + ".r.o")
        if newer(relo[mod], objs):
            run([tool("ld"), "-r", "--allow-multiple-definition", "--force-group-allocation", "-o", relo[mod]] + objs)

    def nm(path, flag):
        return {l.split()[-1] for l in run([tool("nm"), flag, path]).splitlines() if l.strip()}
    main_objs = [os.path.join(OBJ, "main", u.rsplit(".", 1)[0] + ".o") for u in man["main"]]
    main_objs += [os.path.join(OBJ, "psp", f) for f in sorted(os.listdir(os.path.join(OBJ, "psp"))) if f.endswith(".o")]
    main_def, need = set(), set()
    for o in main_objs:
        out = run([tool("nm"), "-g", o])
        for l in out.splitlines():
            p = l.split()
            if len(p) >= 2 and p[-2] == "U":
                need.add(p[-1])
            elif len(p) == 3 and p[1] not in "Uw":
                main_def.add(p[2])
    defs = {}
    for mod in mods:
        defs[mod] = nm(relo[mod], "--defined-only")
        need |= nm(relo[mod], "-u")
    # pass 2: a symbol another module or the program needs stays global in the first module defining it
    owner = {}
    for mod in mods:
        for s_ in sorted(defs[mod] & need):
            if s_ not in main_def and s_ not in ENTRY:
                owner.setdefault(s_, mod)
    rows = []
    for mod in mods:
        out = os.path.join(OBJ, "mod", mod + ".o")
        keep = sorted(s_ for s_, o in owner.items() if o == mod)
        ents = ["%s_%s" % (mod, e) if e in defs[mod] else None for e in ENTRY]
        keepf = os.path.join(OBJ, "mod", mod + ".keep")
        with open(keepf, "w") as f:
            f.write("\n".join(keep + [e for e in ents if e]) + "\n")
        cmd = [tool("objcopy")]
        for e in ENTRY:
            if e in defs[mod]:
                cmd += ["--redefine-sym", "%s=%s_%s" % (e, mod, e)]
        run(cmd + ["--keep-global-symbols=" + keepf, relo[mod], out])
        rows.append((man["modules"][mod]["id"], mod, ents))
    print("build: module exports: %d symbols shared between modules / with the program" % len(owner))
    with open(os.path.join(GEN, "rel_table.c"), "w") as f:
        f.write("/* generated by port/tools/build.py: the statically linked REL modules */\n")
        f.write("#include \"rel_table.h\"\n")
        for _id, mod, ents in rows:
            for e in ents:
                if e:
                    f.write("extern void %s(void);\n" % e)
        f.write("const Re4RelEntry re4_rel_table[] = {\n")
        for _id, mod, ents in rows:
            f.write("    {%d, \"%s\", %s},\n" % (_id, mod, ", ".join(e if e else "0" for e in ents)))
        f.write("    {0, 0, 0, 0, 0}\n};\n")
    shutil.copy(os.path.join(ROOT, "port", "src", "psp", "rel_table.h"), os.path.join(GEN, "rel_table.h"))
    r = subprocess.run([tool("gcc"), "-c", "-O2", "-G0", "-I", GEN, os.path.join(GEN, "rel_table.c"), "-o",
                        os.path.join(GEN, "rel_table.o")], capture_output=True, text=True)
    if r.returncode:
        sys.exit(r.stderr)
    # everything the game still needs from outside
    allobj = list(main_objs)
    allobj += [os.path.join(OBJ, "mod", mod + ".o") for mod in mods]
    allobj.append(os.path.join(GEN, "rel_table.o"))
    me_obj, me_need = me_pose()
    allobj.append(me_obj)
    big = os.path.join(OBJ, "game_all.o")
    run([tool("ld"), "-r", "-o", big] + allobj)
    und = sorted({l.split()[-1] for l in run([tool("nm"), "-u", big]).splitlines() if l.strip()})
    missing = sorted(set(me_need) & set(und))
    if missing:                     # link.py would give them a printing stub: a syscall on the ME is a hard freeze
        sys.exit("build: me_pose: %d functions are not written for the ME (build/me_pose.txt):\n  %s" % (len(missing), "\n  ".join(missing)))
    with open(os.path.join(ROOT, "build", "undefined.txt"), "w") as f:
        f.write("\n".join(und) + "\n")
    with open(os.path.join(ROOT, "build", "objects.txt"), "w") as f:
        f.write("\n".join(allobj) + "\n")
    print("build: %d modules linked, game_all.o; %d undefined symbols -> build/undefined.txt" % (len(rows), len(und)))


if __name__ == "__main__":
    main()
