#!/usr/bin/env bash
# Regenerate the lifted C from the XBE: disasm -> func_id -> abi -> recomp.
#
#   tools/regen.sh
#
# Environment:
#   XBOXRECOMP_DIR  toolkit            (default: the vendored xboxrecomp/)
#   CLX_XBE       default.xbe        (default: out/work/game/default.xbe)
#   CLX_GEN_DIR   output directory   (default: out/work/gen)
#   LIFT_ONLY=1     skip disasm/func_id/abi (enough after editing
#                   recomp_manual.c; seeds need the full run)
#   TRACE_FUNCS     JSON list of addresses whose entries are logged
#                   ([TRACE] lines; a bring-up probe, regenerate without it)
#
# Seeds (config/seed_functions.json) are entry points the static pass cannot
# see -- thread start routines and indirect-call targets found at runtime.
# Grow them with:  python3 -m tools.seed_from_log run.log default.xbe \
#                    --functions tools/disasm/output/functions.json \
#                    --seeds <this repo>/config/seed_functions.json
# and review every addition: a seed inside a function splits it.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TK="${XBOXRECOMP_DIR:-$HERE/xboxrecomp}"
XBE="${CLX_XBE:-$HERE/out/work/game/default.xbe}"
GEN="${CLX_GEN_DIR:-$HERE/out/work/gen}"

cd "$TK"
if [ "${LIFT_ONLY:-0}" != "1" ]; then
    # disasm reads the section layout from <xbe stem>_analysis.json beside it.
    ANALYSIS="${XBE%.xbe}_analysis.json"
    [ -f "$ANALYSIS" ] || python3 -m tools.xbe_parser "$XBE" --json "$ANALYSIS" --quiet
    python3 -m tools.disasm "$XBE" --seed-functions "$HERE/config/seed_functions.json"
    python3 -m tools.func_id "$XBE"
    python3 -m tools.abi_analysis "$XBE"
fi
mkdir -p "$GEN"
# recomp_types.h is written only when absent, so a stale copy would hide
# register-model changes in the toolkit. Nothing here edits it by hand.
rm -f "$GEN/recomp_types.h"
python3 -m tools.recomp "$XBE" --game-name "Conker: Live & Reloaded" --all --split 250 \
    --gen-dir "$GEN" --exclude-manual "$HERE/src/recomp_manual.c" \
    --mmio-sections DSOUND,XPP,D3D,D3DX,XGRPH,XMV \
    ${TRACE_FUNCS:+--trace-functions "$TRACE_FUNCS"}
# Subtitle box getters (src/recomp_manual.c): the lifter writes the literals.
python3 "$HERE/tools/bubble_patch.py" "$GEN"
# 60 fps hooks inside two functions (src/recomp_manual.c).
python3 "$HERE/tools/fps60_patch.py" "$GEN"
# More mid-function 60 fps hooks (ground drag, air substeps, weapon speed).
python3 "$HERE/tools/fix60_patch.py" "$GEN"
