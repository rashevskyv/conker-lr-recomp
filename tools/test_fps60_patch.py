"""python3 tools/test_fps60_patch.py -- the hooks land once, after their labels."""
import os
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
    assert "loc_002A7CBC: ;\n    clx_fps60_ticks();\n" in once
    assert "loc_002D5662: ;\n    if (clx_fps60_script_timer()) goto loc_002D5674;\n    SET_LO8" in once
    open(p, "w").write(GEN.replace("loc_002A7CBC", "loc_002A7CBD"))
    assert fps60_patch.main(["x", d]) == 1, "a missing site must fail"
print("test_fps60_patch: ok")
