#!/usr/bin/env python3
"""Put the 60 fps game-logic hooks into the lifted Conker code.

Two of the 60 fps fixes in src/recomp_manual.c act inside a function, at a
label the lifter emits for a jump target:

  sub_002A7B60 loc_002A7CBC  clx_fps60_ticks() reads esp and ecx, writes ecx
  sub_002D5540 loc_002D5662  if (clx_fps60_script_timer()) goto loc_002D5674;
                                                   character script timer +0x214

The lifter may keep a function's registers in locals (#define g_ecx L_ecx);
the hook reads and writes the shared ones (_rr->r_*). So the ticks hook stores
esp and ecx first and loads ecx back. Where g_* are the shared ones, the
store and load are plain self-assignments.

    python3 tools/fps60_patch.py <gen dir>

Run after every regen (tools/regen.sh does it). Every site must be found, or
the script exits 1 and changes nothing. Running it again is a no-op.
"""
import glob
import os
import re
import sys

SITES = (
    ("sub_002A7B60", "loc_002A7CBC", "recomp_leaf_st_ecx(g_ecx); recomp_leaf_st_esp(g_esp); clx_fps60_ticks(); "
                                     "g_ecx = recomp_leaf_ld_ecx();"),
    ("sub_002D5540", "loc_002D5662", "if (clx_fps60_script_timer()) goto loc_002D5674;"),
)
EXTERN = ("/* tools/fps60_patch.py: 60 fps hooks (src/recomp_manual.c) */",
          "extern void clx_fps60_ticks(void);",
          "extern int clx_fps60_script_timer(void);")
FUNC = re.compile(r"^void (sub_[0-9A-F]{8})(?:_gen)?\(void\)$")


def patch_lines(lines):
    """Insert the hooks; return (sites found, sites inserted)."""
    found = inserted = 0
    func = None
    i = 0
    while i < len(lines):
        m = FUNC.match(lines[i])
        if m:
            func = m.group(1)
        for name, label, stmt in SITES:
            if func == name and lines[i] == label + ": ;":
                found += 1
                hook = re.search(r"clx_fps60_\w+", stmt).group(0)
                if i + 1 < len(lines) and hook in lines[i + 1]:
                    if lines[i + 1].strip() != stmt:      # an older form of the hook
                        lines[i + 1] = "    " + stmt
                        inserted += 1
                else:
                    lines.insert(i + 1, "    " + stmt)
                    inserted += 1
        i += 1
    if inserted and EXTERN[1] not in lines:
        at = next(k for k, l in enumerate(lines) if l.startswith("#include ")) + 1
        lines[at:at] = list(EXTERN)
    return found, inserted


def main(argv):
    if len(argv) != 2:
        print("usage: fps60_patch.py <gen dir>", file=sys.stderr)
        return 2
    texts = {}
    found = 0
    for path in sorted(glob.glob(os.path.join(argv[1], "recomp_*.c"))):
        with open(path, encoding="utf-8", newline="") as f:
            text = f.read()
        if not any("void %s" % s[0] in text for s in SITES):
            continue
        nl = "\r\n" if "\r\n" in text else "\n"
        lines = text.split(nl)
        n, ins = patch_lines(lines)
        found += n
        if ins:
            texts[path] = nl.join(lines)
    if found < len(SITES):
        print("fps60_patch: found %d of %d sites (regen changed the code?)" % (found, len(SITES)),
              file=sys.stderr)
        return 1
    for path, text in texts.items():
        with open(path + ".fps60.tmp", "w", encoding="utf-8", newline="") as f:
            f.write(text)
        os.replace(path + ".fps60.tmp", path)
    print("fps60_patch: %d sites, %d files rewritten" % (found, len(texts)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
