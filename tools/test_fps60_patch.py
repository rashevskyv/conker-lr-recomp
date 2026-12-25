"""python3 tools/test_fps60_patch.py -- the hooks land once, after their labels,
and the ticks hook reaches a function that keeps its registers in locals."""
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fps60_patch  # noqa: E402

GEN = """#include "recomp_funcs.h"
void sub_002A7B60(void)
{
loc_002A7CBC: ;
    MEM32(0x7FA20C) = ecx;
}
void sub_00000000(void)
{
loc_002D5662: ;
}
void sub_002D5540(void)
{
loc_002D5662: ;
    SET_LO8(eax, MEM8(edi + 0x214));
loc_002D5674: ;
}
"""

# The lifter's shape where the bug was: registers in locals, the hook in
# another file writes the shared ones. The fake hook sets ticks = esp + 1.
LOCALS = r"""#include <stdio.h>
#include <stdint.h>
typedef struct { uint32_t r_ecx, r_esp; } Regs;
static Regs rr, *_rr = &rr;
#define recomp_leaf_ld_ecx() (_rr->r_ecx)
#define recomp_leaf_st_ecx(v) ((void)(_rr->r_ecx = (v)))
#define recomp_leaf_ld_esp() (_rr->r_esp)
#define recomp_leaf_st_esp(v) ((void)(_rr->r_esp = (v)))
static void clx_fps60_ticks(void) { _rr->r_ecx = _rr->r_esp + 1; }
static uint32_t out;
void sub_002A7B60(void)
{
    uint32_t L_ecx = 0x3C, L_esp = 41;
#define g_ecx L_ecx
#define g_esp L_esp
loc_002A7CBC: ;
    out = g_ecx;
#undef g_ecx
#undef g_esp
}
int main(void) { sub_002A7B60(); printf("%u\n", out); return out != 42; }
"""

with tempfile.TemporaryDirectory() as d:
    p = os.path.join(d, "recomp_0001.c")
    open(p, "w").write(GEN)
    assert fps60_patch.main(["x", d]) == 0
    once = open(p).read()
    assert fps60_patch.main(["x", d]) == 0
    assert open(p).read() == once, "second run changed the file"
    assert once.count("clx_fps60_ticks();") == 1
    assert once.count("extern void clx_fps60_ticks(void);") == 1
    assert once.count("if (clx_fps60_script_timer())") == 1   # not in sub_00000000
    assert ("loc_002A7CBC: ;\n    recomp_leaf_st_ecx(g_ecx); recomp_leaf_st_esp(g_esp); clx_fps60_ticks(); "
            "g_ecx = recomp_leaf_ld_ecx();\n    MEM32") in once
    assert "loc_002D5662: ;\n    if (clx_fps60_script_timer()) goto loc_002D5674;\n    SET_LO8" in once

    # a gen patched by the old bare call gets the new line, not a second call
    open(p, "w").write(GEN.replace("loc_002A7CBC: ;\n", "loc_002A7CBC: ;\n    clx_fps60_ticks();\n"))
    assert fps60_patch.main(["x", d]) == 0
    assert open(p).read().count("clx_fps60_ticks();") == 1
    assert "recomp_leaf_st_esp(g_esp); clx_fps60_ticks();" in open(p).read()

    open(p, "w").write(GEN.replace("loc_002A7CBC", "loc_002A7CBD"))
    assert fps60_patch.main(["x", d]) == 1, "a missing site must fail"

    # compiled: the function's local ecx must see the hook's ticks
    open(p, "w").write(LOCALS.replace('#include <stdio.h>', '#include "recomp_funcs.h"\n#include <stdio.h>', 1))
    open(os.path.join(d, "recomp_funcs.h"), "w").write("")
    fps60_patch.SITES = fps60_patch.SITES[:1]
    assert fps60_patch.main(["x", d]) == 0
    src = open(p).read().replace("extern void clx_fps60_ticks(void);", "") \
                        .replace("extern int clx_fps60_script_timer(void);", "")
    open(p, "w").write(src)
    cc = shutil.which("gcc") or shutil.which("cc")
    if cc:
        exe = os.path.join(d, "t")
        subprocess.run([cc, "-I", d, p, "-o", exe], check=True)
        r = subprocess.run([exe], capture_output=True, text=True)
        assert r.returncode == 0, "local ecx is %s, want 42 (hook not synced)" % r.stdout.strip()
    else:
        print("test_fps60_patch: no C compiler, compiled check skipped")
print("test_fps60_patch: ok")
