/* prog2glsl -- K1 of the deko3d port (tools/deko3d/k1.py): the Vulkan GLSL
 * nv2a_vk would compile for each record of a vkprog.bin, written to files.
 *
 *   prog2glsl <vkprog.bin> <outdir> [vkspirv.bin]
 *
 * Uses the toolkit's own generators (gl_vsh.c, gl_psh.c) in their Vulkan mode
 * with depthClamp on (as on NVK), the same steps as nv2a_vk.c prog_get /
 * pipe_get: prelude + program + main (or the fixed-function main), the CMP
 * normal rewrite, the fragment shader and its no-alpha-test variant. Writes
 * <outdir>/<hash>.vert|.frag (hash = nv2a_vk's text_hash, the vkspirv.bin
 * key) and <outdir>/programs.txt: "<rec> <vs> <fs> <fs_nat>" per unique
 * record. With vkspirv.bin it also counts how many of the texts the file
 * holds SPIR-V for (a stale warm cache shows as misses). */
#include "nv2a_gl/gl_vsh.h"
#include "nv2a_gl/gl_psh.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROG_REC_MAGIC 0x4350564Eu              /* "NVPC", nv2a_vk.c ProgRec */
typedef struct {
    uint32_t   magic, xform, vp_start, slots;
    Nv2aPshKey pk;
    uint32_t   prog[136][4];
} ProgRec;

static uint64_t text_hash(const char *t, uint32_t stage)   /* nv2a_vk.c */
{
    uint64_t h = 1469598103934665603ull ^ stage;
    while (*t)
        h = (h ^ (uint8_t)*t++) * 1099511628211ull;
    return h;
}

/* nv2a_vk.c prog_cmp_glsl, copied: it is static there. */
static void prog_cmp_glsl(char *src, size_t cap, uint16_t m)
{
    static const char fn[] =
        "vec4 nv2a_cmp(uint u) {\n"
        "    return vec4(float(int(u << 21) >> 21) / 1023.0, float(int(u << 10) >> 21) / 1023.0,\n"
        "                float(int(u) >> 22) / 511.0, 1.0);\n"
        "}\n";
    char from[64], to[96], init[512];
    size_t ni = 0;
    uint32_t a;
    char *at;
    init[0] = 0;
    for (a = 0; a < 16; a++) {
        size_t lf, lt, len;
        if (!(m & (1u << a)))
            continue;
        snprintf(from, sizeof from, "layout(location = %u) in vec4 v%u;\n", a, a);
        snprintf(to, sizeof to, "layout(location = %u) in uint v%u_cmp;\nvec4 v%u;\n", a, a, a);
        if (!(at = strstr(src, from)))
            continue;
        lf = strlen(from); lt = strlen(to); len = strlen(src);
        if (len + lt - lf + 1 > cap)
            return;
        memmove(at + lt, at + lf, len - (size_t)(at - src) - lf + 1);
        memcpy(at, to, lt);
        ni += (size_t)snprintf(init + ni, sizeof init - ni, "    v%u = nv2a_cmp(v%u_cmp);\n", a, a);
    }
    if (!ni || !(at = strstr(src, "void main() {\n")))
        return;
    {
        size_t len = strlen(src), lfn = sizeof fn - 1, head = (size_t)(at - src);
        size_t lm = strlen("void main() {\n");
        if (len + lfn + ni + 1 > cap)
            return;
        memmove(at + lfn + lm + ni, at + lm, len - head - lm + 1);
        memmove(at + lfn, at, lm);
        memcpy(at, fn, lfn);
        memcpy(at + lfn + lm, init, ni);
    }
}

/* ponytail: linear scans over a few thousand hashes; a hash set if records grow 100x */
static uint64_t *s_seen;
static size_t s_nseen, s_cap;
static int seen(uint64_t h)
{
    size_t i;
    for (i = 0; i < s_nseen; i++)
        if (s_seen[i] == h)
            return 1;
    if (s_nseen == s_cap) {
        s_cap = s_cap ? s_cap * 2 : 1024;
        s_seen = (uint64_t *)realloc(s_seen, s_cap * sizeof *s_seen);
    }
    s_seen[s_nseen++] = h;
    return 0;
}

static uint64_t *s_spv;
static size_t s_nspv;

static int spv_has(uint64_t h)
{
    size_t i;
    for (i = 0; i < s_nspv; i++)
        if (s_spv[i] == h)
            return 1;
    return 0;
}

static void spv_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    uint32_t hdr[4];
    size_t cap = 0;
    if (!f) { fprintf(stderr, "no %s\n", path); return; }
    while (fread(hdr, sizeof hdr, 1, f) == 1) {
        uint64_t h;
        if (hdr[0] != 0x31565053u || hdr[3] > (1u << 22))
            break;
        memcpy(&h, &hdr[1], 8);
        if (s_nspv == cap) {
            cap = cap ? cap * 2 : 1024;
            s_spv = (uint64_t *)realloc(s_spv, cap * sizeof *s_spv);
        }
        s_spv[s_nspv++] = h;
        if (fseek(f, (long)hdr[3] * 4, SEEK_CUR))
            break;
    }
    fclose(f);
}

/* Writes the text once per hash; counts a SPIR-V hit per new text. */
static uint64_t put(const char *dir, const char *src, uint32_t stage, unsigned *nnew, unsigned *nhit)
{
    uint64_t h = text_hash(src, stage);
    if (!seen(h)) {
        char path[1024];
        FILE *f;
        snprintf(path, sizeof path, "%s/%016llx.%s", dir, (unsigned long long)h, stage == 0 ? "vert" : "frag");
        if ((f = fopen(path, "wb"))) { fputs(src, f); fclose(f); }
        (*nnew)++;
        if (spv_has(h))
            (*nhit)++;
    }
    return h;
}

int main(int argc, char **argv)
{
    static char vsrc[320 * 1024], fsrc[64 * 1024];
    ProgRec rec, *uniq = NULL;
    size_t nuniq = 0, cap = 0, i;
    unsigned nrec = 0, bad = 0, failed = 0, nvs = 0, nfs = 0, hvs = 0, hfs = 0;
    char path[1024];
    FILE *f, *list;

    if (argc < 3) {
        fprintf(stderr, "usage: prog2glsl <vkprog.bin> <outdir> [vkspirv.bin]\n");
        return 2;
    }
    if (argc > 3)
        spv_load(argv[3]);
    if (!(f = fopen(argv[1], "rb"))) { perror(argv[1]); return 1; }
    snprintf(path, sizeof path, "%s/programs.txt", argv[2]);
    if (!(list = fopen(path, "w"))) { perror(path); return 1; }

    nv2a_shader_vk = 1;
    nv2a_shader_depth_clamp = 1;

    while (fread(&rec, sizeof rec, 1, f) == 1) {
        int dup = 0;
        if (rec.magic != PROG_REC_MAGIC || rec.slots > 136) { bad++; break; }
        nrec++;
        for (i = 0; i < nuniq && !dup; i++)
            dup = !memcmp(&uniq[i], &rec, sizeof rec);
        if (dup)
            continue;
        if (nuniq == cap) {
            cap = cap ? cap * 2 : 512;
            uniq = (ProgRec *)realloc(uniq, cap * sizeof *uniq);
        }
        uniq[nuniq++] = rec;
    }
    fclose(f);

    for (i = 0; i < nuniq; i++) {
        const ProgRec *r = &uniq[i];
        uint32_t xform = r->xform & 0xFFFFu;
        uint16_t cmpm = (uint16_t)(r->xform >> 16);
        uint64_t hv, hf, hn;
        size_t n = (size_t)snprintf(vsrc, sizeof vsrc, "%s", nv2a_gl_vsh_prelude());
        if (xform == 2) {               /* prog_rec_batch: slots 0 means 136 */
            int k = nv2a_gl_vsh_program((const uint32_t (*)[4])r->prog, r->slots ? r->slots : 136,
                                        r->vp_start, vsrc + n, sizeof vsrc - n);
            if (k < 0) { failed++; continue; }
            n += (size_t)k;
            snprintf(vsrc + n, sizeof vsrc - n, "%s", nv2a_gl_vsh_main_program());
            if (cmpm)
                prog_cmp_glsl(vsrc, sizeof vsrc, cmpm);
        } else {
            snprintf(vsrc + n, sizeof vsrc - n, "%s", nv2a_gl_vsh_fixed());
        }
        hv = put(argv[2], vsrc, 0, &nvs, &hvs);          /* GLSLANG_STAGE_VERTEX = 0 */
        if (nv2a_gl_psh(&r->pk, fsrc, sizeof fsrc) < 0) { failed++; continue; }
        hf = put(argv[2], fsrc, 4, &nfs, &hfs);          /* GLSLANG_STAGE_FRAGMENT = 4 */
        if (nv2a_gl_psh_no_alpha_test(&r->pk, fsrc, sizeof fsrc) < 0) { failed++; continue; }
        hn = put(argv[2], fsrc, 4, &nfs, &hfs);
        fprintf(list, "%zu %016llx %016llx %016llx\n", i, (unsigned long long)hv,
                (unsigned long long)hf, (unsigned long long)hn);
    }
    fclose(list);
    printf("records %u (%u unique, %u bad tail), generator failures %u\n", nrec, (unsigned)nuniq, bad, failed);
    printf("unique texts: %u vertex, %u fragment\n", nvs, nfs);
    if (s_nspv)
        printf("vkspirv.bin: %zu entries; SPIR-V present for %u/%u vertex and %u/%u fragment texts\n",
               s_nspv, hvs, nvs, hfs, nfs);
    return 0;
}
