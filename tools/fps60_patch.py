#!/usr/bin/env python3
"""Insert the mid-function 60 fps hooks into the lifted Conker code.

These fixes change a value in the middle of a function, so a wrapper in
src/recomp_manual.c cannot reach it. Each site is one line inserted next to an
anchor line that must occur exactly once in its basic block (loc_ label).

    python3 tools/fps60_patch.py <gen dir>

Run after every regen (tools/regen.sh does it). If any anchor is missing the
script exits 1 and changes nothing. Running it again is a no-op.
"""
import os
import re
import sys

# (file, function, block label, anchor line, "before"/"after", call, prototype)
SITES = [
    # 0x2A7CBC: this frame's ticks (ecx), its length in microseconds at esp+0x10
    ("recomp_0036.c", "sub_002A7B60", "loc_002A7CBC",
     "fp_push((double)SMEM64(esp + 0x10)); /* fild */", "before",
     "clx_fps60_ticks(&ecx, SMEM64(esp + 0x10));",
     "extern void clx_fps60_ticks(uint32_t *ticks, int64_t us);"),
    # 0x2ED786: ground drag, between the multiply by 0.9 and the store
    ("recomp_0039.c", "sub_002ED170", "loc_002ED77E",
     "xmm0.f[0] = xmm0.f[0] * MEMF(0x648E40); /* mulss */", "after",
     "clx_fps60_ground_drag(esi, &xmm0.f[0]);",
     "extern void clx_fps60_ground_drag(uint32_t chr, float *speed);"),
    # 0x2A331F: collision result, before the new x is stored (ecx x, edx y, xmm0 z)
    ("recomp_0036.c", "sub_002A3110", "loc_002A32DB",
     "MEM32(ebx + 0x78) = ecx;", "before",
     "clx_fps60_collision_lift(ebx, &ecx, edx, &xmm0.f[0]);",
     "extern void clx_fps60_collision_lift(uint32_t chr, uint32_t *x, uint32_t y, float *z);"),
    # 0x2EBB36: airborne substep count (eax), loss (xmm3), share into y (xmm4)
    ("recomp_0039.c", "sub_002EBAD0", "loc_002EBB0E",
     "eax = RECOMP_CVT_SI(xmm0.f[0], 0); /* cvttss2si */", "after",
     "clx_fps60_air_substeps(esi, &eax, &xmm3.f[0], &xmm4.f[0]);",
     "extern void clx_fps60_air_substeps(uint32_t chr, uint32_t *count, float *loss, float *share);"),
    # 0x312FAB: a weapon mode's measured speed, after the distance x 2
    ("recomp_0042.c", "sub_00312F80", "loc_00312F98",
     "xmm0.f[0] = xmm0.f[0] * MEMF(0x648CE0); /* mulss */", "after",
     "clx_fps60_weapon_speed(&xmm0.f[0]);",
     "extern void clx_fps60_weapon_speed(float *distance_x2);"),
]


class PatchError(Exception):
    pass


def function_range(lines, name):
    head = "void %s(void)" % name
    for i, line in enumerate(lines):
        if line == head:
            for j in range(i + 1, len(lines)):
                if re.match(r"^void sub_[0-9A-F]{8}\(void\)$", lines[j]):
                    return i, j
            return i, len(lines)
    raise PatchError("%s not found" % name)


def block_range(lines, name, label):
    start, end = function_range(lines, name)
    for i in range(start, end):
        if lines[i] == label + ": ;":
            for j in range(i + 1, end):
                if re.match(r"^loc_[0-9A-F]{8}: ;$", lines[j]):
                    return i, j
            return i, end
    raise PatchError("%s: no block %s" % (name, label))


def patch_lines(lines, name, label, anchor, where, call, proto):
    """Insert one hook into lines; return True if it was not there yet."""
    start, end = block_range(lines, name, label)
    if any(l.strip() == call for l in lines[start:end]):
        return False
    hits = [i for i in range(start, end) if lines[i].strip() == anchor]
    if len(hits) != 1:
        raise PatchError("%s %s: anchor '%s' found %d times" % (name, label, anchor, len(hits)))
    lines.insert(hits[0] + (where == "after"), "    " + call)
    if proto not in lines:
        # after the first #include, so uint32_t is already declared
        idx = next(i for i, l in enumerate(lines) if l.startswith("#include ")) + 1
        lines.insert(idx, proto)
    return True


def main(argv):
    if len(argv) != 2:
        print("usage: fps60_patch.py <gen dir>", file=sys.stderr)
        return 2
    files, changed = {}, 0
    try:
        for fname, name, label, anchor, where, call, proto in SITES:
            path = os.path.join(argv[1], fname)
            if path not in files:
                with open(path, "r", encoding="utf-8", newline="") as f:
                    text = f.read()
                nl = "\r\n" if "\r\n" in text else "\n"
                files[path] = [text.split(nl), nl, False]
            if patch_lines(files[path][0], name, label, anchor, where, call, proto):
                files[path][2] = True
                changed += 1
    except (PatchError, OSError) as e:
        print("fps60_patch: %s" % e, file=sys.stderr)
        return 1
    for path, (lines, nl, dirty) in files.items():
        if dirty:
            with open(path, "w", encoding="utf-8", newline="") as f:
                f.write(nl.join(lines))
    print("fps60_patch: %d sites inserted, %d already there" % (changed, len(SITES) - changed))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
