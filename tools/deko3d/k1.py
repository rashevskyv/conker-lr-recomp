#!/usr/bin/env python3
"""K1 of the deko3d port: can uam compile the shaders nv2a_vk makes from a warm cache?

    python3 tools/deko3d/k1.py --vkprog vkprog.bin [--spirv vkspirv.bin] --uam <uam> --out <dir>

Chain (all on the PC, nothing from the game itself):
  1. prog2glsl (built here with gcc from tools/deko3d/prog2glsl.c and the toolkit's gl_vsh.c/gl_psh.c):
     each unique vkprog.bin record -> the Vulkan GLSL nv2a_vk compiles (vertex, fragment, fragment without
     the alpha test).
  2. uam_glsl(): the rewrite for uam (rules below), the same text a deko3d back end would hand uam.
  3. uam -> <out>/dksh/<hash>.dksh; a program passes when all three of its stages compile.
Gate: 95 % of the programs. Report: <out>/report.txt (and stdout).

    python3 tools/deko3d/k1.py --glsl-dir <console missing/> --uam <uam> --out <dir>

compiles the texts nv2a_dk wrote to missing/ (<hash>.vert|.frag, Vulkan GLSL as generated) instead; copy
<out>/dksh/*.dksh to sdmc:/switch/clx/dksh/.
"""
import argparse, collections, os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
TK = os.path.join(REPO, 'xboxrecomp', 'src')

LAYOUT_RE = re.compile(r'layout\(([^)]*)\)\s*uniform\s+(\w+)')


def uam_glsl(src):
    """Vulkan GLSL -> GLSL uam takes (renut-nx docs/deko3d-renderer.md section 5):
    - no descriptor sets: `set = N` goes, each binding becomes a number of its own stage and class, in the
      order the text declares them (vertex: VsU 0, VsC 1; fragment: samplers t0..t3 0..3, FsU 0);
    - push-constant blocks become std140 UBOs at binding 15 (uam has no push constants; none in programs);
    - gl_VertexIndex / gl_InstanceIndex become gl_VertexID / gl_InstanceID (base 0 in both APIs here)."""
    nxt = {'ubo': 0, 'tex': 0}

    def bind(m):
        quals = [q.strip() for q in m.group(1).split(',')]
        kind = m.group(2)
        if 'push_constant' in quals:
            return 'layout(std140, binding = 15) uniform ' + kind
        cls = 'tex' if kind.startswith('sampler') else 'ubo'
        keep = [q for q in quals if not q.startswith('set') and not q.startswith('binding')]
        keep.append('binding = %d' % nxt[cls])
        nxt[cls] += 1
        return 'layout(%s) uniform %s' % (', '.join(keep), kind)

    src = LAYOUT_RE.sub(bind, src)
    return src.replace('gl_VertexIndex', 'gl_VertexID').replace('gl_InstanceIndex', 'gl_InstanceID')


def helper_shaders(path):
    """nv2a_vk.c's fixed shaders (depth copy, clear, present/FXAA): each run of C string literals that starts with
    "#version 450". They use push constants and gl_VertexIndex, which the programs do not."""
    lit = re.compile(r'"((?:[^"\\]|\\.)*)"')
    out, cur = [], None
    for line in open(path, encoding='utf-8', errors='replace'):
        parts = lit.findall(line) if line.strip().startswith('"') or '#version 450' in line else []
        if parts and parts[0].startswith('#version 450'):
            if cur:
                out.append(cur)
            cur = ''
        if cur is not None and parts:
            cur += ''.join(parts)
        elif cur is not None:
            out.append(cur)
            cur = None
    texts = [bytes(t, 'utf-8').decode('unicode_escape') for t in out]
    return sorted(set(texts))


def text_hash(text, stage):
    """nv2a_dk.c / nv2a_vk.c text_hash: 64-bit FNV-1a over the bytes, basis xor stage (0 vertex, 4 fragment)."""
    h = 1469598103934665603 ^ stage
    for b in text.encode('utf-8'):
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def reason(err):
    """The first error line without numbers and names, to group failures."""
    lines = [l for l in err.splitlines() if 'error' in l.lower()] or err.splitlines() or ['(no output)']
    r = re.sub(r'\d+', 'N', lines[0])
    return re.sub(r"`[^']*'|\"[^\"]*\"", 'X', r).strip()[:200]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument('--vkprog')
    src.add_argument('--glsl-dir')
    ap.add_argument('--spirv')
    ap.add_argument('--uam', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--jobs', type=int, default=os.cpu_count())
    a = ap.parse_args()
    glsl, uamd, dksh = (os.path.join(a.out, d) for d in ('glsl', 'uam-glsl', 'dksh'))
    for d in (glsl, uamd, dksh):
        os.makedirs(d, exist_ok=True)

    if a.glsl_dir:
        texts = [n for n in os.listdir(a.glsl_dir) if n.endswith(('.vert', '.frag'))]
        for n in texts:
            with open(os.path.join(a.glsl_dir, n), 'rb') as f, open(os.path.join(glsl, n), 'wb') as g:
                g.write(f.read())
        gen, progs = '%d texts from %s' % (len(texts), a.glsl_dir), [[os.path.splitext(n)[0]] for n in texts]
    else:
        exe = os.path.join(a.out, 'prog2glsl')
        subprocess.run(['gcc', '-O1', '-I', TK, os.path.join(HERE, 'prog2glsl.c'),
                        os.path.join(TK, 'nv2a_gl', 'gl_vsh.c'), os.path.join(TK, 'nv2a_gl', 'gl_psh.c'),
                        '-o', exe], check=True)
        gen = subprocess.run([exe, a.vkprog, glsl] + ([a.spirv] if a.spirv else []),
                             check=True, capture_output=True, text=True).stdout
        progs = [l.split()[1:] for l in open(os.path.join(glsl, 'programs.txt'))]

    def one(name):
        stem, ext = os.path.splitext(name)
        with open(os.path.join(glsl, name)) as f:
            text = uam_glsl(f.read())
        p = os.path.join(uamd, name)
        with open(p, 'w') as f:
            f.write(text)
        r = subprocess.run([a.uam, '-s', ext[1:], '-o', os.path.join(dksh, stem + ext + '.dksh'), p],
                           capture_output=True, text=True)
        return stem, r.returncode, (r.stdout + r.stderr).strip()

    # Named by nv2a_dk's text_hash, so nv2a_dk finds the ones it uses too (depth_as_color).
    helpers = []
    for t in helper_shaders(os.path.join(TK, 'nv2a_vk', 'nv2a_vk.c')):
        vert = 'gl_Position' in t
        stem = '%016x' % text_hash(t, 0 if vert else 4)
        helpers.append(stem)
        with open(os.path.join(glsl, stem + ('.vert' if vert else '.frag')), 'w', newline='') as f:
            f.write(t)
    names = sorted(n for n in os.listdir(glsl) if n.endswith(('.vert', '.frag')))
    with ThreadPoolExecutor(a.jobs) as ex:
        res = {stem: (rc, out) for stem, rc, out in ex.map(one, names)}
    bad = {h: out for h, (rc, out) in res.items() if rc != 0}
    warn = {h: out for h, (rc, out) in res.items() if rc == 0 and out}
    ok_progs = sum(1 for p in progs if not any(h in bad for h in p))
    pct = 100.0 * ok_progs / max(1, len(progs))
    size = sum(os.path.getsize(os.path.join(dksh, n)) for n in os.listdir(dksh))

    rep = [gen.strip(),
           'uam: %d texts, %d compiled, %d failed, %d with warnings; DKSH %.1f MB' %
           (len(res), len(res) - len(bad), len(bad), len(warn), size / 1048576),
           'programs (vertex + fragment + fragment without alpha test): %d/%d = %.1f %% -> gate 95 %%: %s' %
           (ok_progs, len(progs), pct, 'PASSED' if pct >= 95.0 else 'FAILED'),
           'nv2a_vk.c fixed shaders (push constants, gl_VertexIndex): %d/%d compiled' %
           (sum(1 for h in helpers if h not in bad), len(helpers))]
    by = collections.defaultdict(list)
    for h, out in bad.items():
        by[reason(out)].append(h)
    if by:
        rep.append('\nfailures by reason:')
        for r, hs in sorted(by.items(), key=lambda kv: -len(kv[1])):
            rep.append('  %4d  %s' % (len(hs), r))
            rep.append('        e.g. %s' % ', '.join(sorted(hs)[:5]))
        rep.append('\nfirst failure in full (%s):\n%s' % (sorted(bad)[0], bad[sorted(bad)[0]][:3000]))
    if warn:
        wby = collections.Counter(reason(o) for o in warn.values())
        rep.append('\nwarnings by text:')
        rep += ['  %4d  %s' % (n, r) for r, n in wby.most_common()]
    text = '\n'.join(rep) + '\n'
    with open(os.path.join(a.out, 'report.txt'), 'w') as f:
        f.write(text)
    sys.stdout.write(text)
    return 0 if pct >= 95.0 else 1


if __name__ == '__main__':
    sys.exit(main())
