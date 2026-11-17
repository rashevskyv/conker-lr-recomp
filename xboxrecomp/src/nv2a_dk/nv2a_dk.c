/*
 * nv2a_dk.c -- NV2A renderer on deko3d: skeleton (K2-K4 of the deko3d port).
 *
 * Why: the Vulkan renderer (nv2a_vk) compiles GLSL -> SPIR-V -> NAK at draw
 * time on the console (stutter on every new program). deko3d takes shaders
 * precompiled for Maxwell (DKSH), made on the PC by uam.
 *
 * Done:
 *   K2  device, graphics queue, a code block for shader code.
 *   K3  draw_raw: the Vulkan GLSL nv2a_vk would compile for the batch (the
 *       same generators, gl_vsh.c/gl_psh.c in Vulkan mode with depth clamp
 *       on, so the same text and the same hash), its DKSH looked up by
 *       nv2a_vk's text hash: <cache>/dksh/<hash16>.vert.dksh / .frag.dksh,
 *       made by tools/deko3d/k1.py (from vkprog.bin or from missing/).
 *   K4  a batch whose shaders have no DKSH is skipped; each such text is
 *       written once to <cache>/missing/<hash16>.vert / .frag (as generated,
 *       before the uam rewrite) for `k1.py --glsl-dir`.
 * No file access while drawing: nv2a_dk_install reads every DKSH in
 * <cache>/dksh/ into RAM, ready() puts them all in the code block, and a
 * text without DKSH is kept in RAM and written to missing/ by dk_flip
 * (every 300 flips).
 * Not done: vertex, uniform and texture upload, render targets, blend and
 * depth state, the draw itself, clear, present. The screen stays black;
 * nothing here was run on a console or in an emulator.
 *
 * <cache> is RECOMP_CACHE_DIR (main.c: sdmc:/switch/clx/ on the Switch).
 *
 * Binding contract (tools/deko3d/k1.py uam_glsl, the per-stage numbers the
 * uam text uses): vertex UBO 0 = VsU, UBO 1 = VsC (192 x 16 constants);
 * fragment textures 0..3 = t0..t3, UBO 0 = FsU; push constants -> UBO 15.
 */
#include "nv2a_dk.h"
#include "../nv2a_gl/gl_psh.h"
#include "../nv2a_gl/gl_vsh.h"
#include "../kernel/nv2a_backend.h"

#include <deko3d.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define DK_CODE_BYTES (8u << 20)        /* Conker's 453 DKSH are 1.2 MB in all */

static DkDevice   s_dev;
static DkQueue    s_queue;
static DkMemBlock s_code;
static uint8_t   *s_code_cpu;
static uint32_t   s_code_used;
static int        s_state;              /* 0 not tried, 1 ready, -1 failed */

static uint32_t s_draws, s_ready_draws, s_skipped, s_missing_written, s_flips;

static const char *cache_dir(void)
{
    const char *e = getenv("RECOMP_CACHE_DIR");
    return e && *e ? e : "";
}

static void dksh_upload_all(void);

static int ready(void)
{
    DkDeviceMaker dm;
    DkQueueMaker qm;
    DkMemBlockMaker mm;

    if (s_state)
        return s_state > 0;
    s_state = -1;
    dkDeviceMakerDefaults(&dm);         /* depth 0..1, origin upper left: as Vulkan */
    if (!(s_dev = dkDeviceCreate(&dm))) {
        fprintf(stderr, "  [DK] dkDeviceCreate failed\n");
        return 0;
    }
    dkQueueMakerDefaults(&qm, s_dev);
    qm.flags = DkQueueFlags_Graphics;
    if (!(s_queue = dkQueueCreate(&qm))) {
        fprintf(stderr, "  [DK] dkQueueCreate failed\n");
        return 0;
    }
    dkMemBlockMakerDefaults(&mm, s_dev, DK_CODE_BYTES);
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    if (!(s_code = dkMemBlockCreate(&mm))) {
        fprintf(stderr, "  [DK] code block (%u MB) failed\n", DK_CODE_BYTES >> 20);
        return 0;
    }
    s_code_cpu = (uint8_t *)dkMemBlockGetCpuAddr(s_code);
    s_state = 1;
    dksh_upload_all();
    fprintf(stderr, "  [DK] device, queue, %u MB code block (%u KB of DKSH from %sdksh/)\n",
            DK_CODE_BYTES >> 20, s_code_used >> 10, cache_dir());
    return 1;
}

/* ── Shaders ─────────────────────────────────────────────────────────── */

/* nv2a_vk.c text_hash: the key of vkspirv.bin and of the DKSH files.
 * stage: glslang's numbers, 0 vertex, 4 fragment. */
static uint64_t text_hash(const char *t, uint32_t stage)
{
    uint64_t h = 1469598103934665603ull ^ stage;
    while (*t)
        h = (h ^ (uint8_t)*t++) * 1099511628211ull;
    return h;
}

/* One shader text: its DKSH (file bytes until ready(), then a shader), or
 * known to have none. */
typedef struct {
    uint64_t hash;
    uint32_t stage;
    int      state;                     /* 0 empty slot, 1 loaded, 2 file in RAM, -1 no DKSH */
    DkShader sh;
    uint8_t *file;                      /* state 2 */
    uint32_t size;
} DkEnt;

#define SH_SLOTS 4096                   /* ponytail: fixed table; grow when a title passes ~3000 texts */
static DkEnt s_sh[SH_SLOTS];

/* The slot of (hash, stage): its entry, or the empty slot to fill; NULL if full. */
static DkEnt *sh_slot(uint64_t h, uint32_t stage)
{
    uint32_t i = (uint32_t)(h ^ (h >> 32)) & (SH_SLOTS - 1), n;
    for (n = 0; n < SH_SLOTS; n++, i = (i + 1) & (SH_SLOTS - 1)) {
        DkEnt *e = &s_sh[i];
        if (!e->state || (e->hash == h && e->stage == stage))
            return e;
    }
    return NULL;
}

/* DKSH: the control section, then the code (hcu-switch deko3d_backend.cpp LoadDksh). */
static int dksh_init(const uint8_t *d, uint32_t size, DkShader *out)
{
    struct { uint32_t magic, header_sz, control_sz, code_sz, programs_off, num_programs; } hdr;
    DkShaderMaker sm;
    uint32_t off;
    if (size < sizeof hdr)
        return 0;
    memcpy(&hdr, d, sizeof hdr);
    if (hdr.magic != 0x48534B44u /* "DKSH" */ || hdr.control_sz < sizeof hdr ||
        hdr.control_sz > (1u << 20) || hdr.code_sz > (4u << 20) ||
        (uint64_t)hdr.control_sz + hdr.code_sz > size)
        return 0;
    off = (s_code_used + DK_SHADER_CODE_ALIGNMENT - 1) & ~(DK_SHADER_CODE_ALIGNMENT - 1);
    if (off + hdr.code_sz > DK_CODE_BYTES) {
        fprintf(stderr, "  [DK] code block full\n");
        return 0;
    }
    memcpy(s_code_cpu + off, d + hdr.control_sz, hdr.code_sz);
    s_code_used = off + hdr.code_sz;
    dkShaderMakerDefaults(&sm, s_code, off);
    sm.control = d;
    sm.programId = 0;
    dkShaderInitialize(out, &sm);
    return 1;
}

/* Every <cache>/dksh/<hash16>.vert.dksh / .frag.dksh into RAM (install). */
static void dksh_read_all(void)
{
    char path[512];
    struct dirent *de;
    DIR *dir;
    uint32_t n = 0, bytes = 0;
    snprintf(path, sizeof path, "%sdksh", cache_dir());
    if (!(dir = opendir(path))) {
        fprintf(stderr, "  [DK] no %s: every draw is skipped\n", path);
        return;
    }
    while ((de = readdir(dir)) != NULL) {
        const char *nm = de->d_name;
        uint32_t stage;
        uint64_t h;
        char *end;
        DkEnt *e;
        FILE *f;
        long sz;
        if (strlen(nm) != 26)
            continue;
        if (!strcmp(nm + 16, ".vert.dksh")) stage = 0;
        else if (!strcmp(nm + 16, ".frag.dksh")) stage = 4;
        else continue;
        h = strtoull(nm, &end, 16);
        if (end != nm + 16 || !(e = sh_slot(h, stage)) || e->state)
            continue;
        snprintf(path, sizeof path, "%sdksh/%s", cache_dir(), nm);
        if (!(f = fopen(path, "rb")))
            continue;
        if (fseek(f, 0, SEEK_END) == 0 && (sz = ftell(f)) > 0 && sz < (8l << 20) &&
            fseek(f, 0, SEEK_SET) == 0 && (e->file = (uint8_t *)malloc((size_t)sz)) &&
            fread(e->file, 1, (size_t)sz, f) == (size_t)sz) {
            e->hash = h;
            e->stage = stage;
            e->size = (uint32_t)sz;
            e->state = 2;
            n++;
            bytes += (uint32_t)sz;
        } else {
            free(e->file);
            e->file = NULL;
        }
        fclose(f);
    }
    closedir(dir);
    fprintf(stderr, "  [DK] %u DKSH read from %sdksh/ (%u KB)\n", n, cache_dir(), bytes >> 10);
}

/* The files read at install into the code block (ready()). */
static void dksh_upload_all(void)
{
    uint32_t i;
    for (i = 0; i < SH_SLOTS; i++) {
        DkEnt *e = &s_sh[i];
        if (e->state != 2)
            continue;
        e->state = dksh_init(e->file, e->size, &e->sh) ? 1 : -1;
        free(e->file);
        e->file = NULL;
    }
}

/* Texts without DKSH, for missing/: kept here, written by dk_flip. */
#define MISS_MAX 256
static struct { char *src; uint64_t h; uint32_t stage; } s_miss[MISS_MAX];
static uint32_t s_nmiss;

static void missing_flush(void)
{
    char path[512];
    uint32_t i;
    FILE *f;
    if (!s_nmiss)
        return;
    snprintf(path, sizeof path, "%smissing", cache_dir());
    mkdir(path, 0777);
    for (i = 0; i < s_nmiss; i++) {
        snprintf(path, sizeof path, "%smissing/%016llx.%s", cache_dir(),
                 (unsigned long long)s_miss[i].h, s_miss[i].stage ? "frag" : "vert");
        if ((f = fopen(path, "wb"))) {
            fputs(s_miss[i].src, f);
            fclose(f);
            s_missing_written++;
        }
        free(s_miss[i].src);
    }
    s_nmiss = 0;
}

/* The shader for a text, or NULL when it has no DKSH (then kept for
 * missing/ once). Memory only: every DKSH was read at install. */
static const DkShader *shader_for(const char *src, uint32_t stage)
{
    uint64_t h = text_hash(src, stage);
    DkEnt *e = sh_slot(h, stage);

    if (!e)
        return NULL;                    /* table full: draw skipped, nothing dumped */
    if (e->state)
        return e->state == 1 ? &e->sh : NULL;
    e->hash = h;
    e->stage = stage;
    e->state = -1;
    /* ponytail: past MISS_MAX texts per flush the rest are not dumped */
    if (s_nmiss < MISS_MAX && (s_miss[s_nmiss].src = strdup(src))) {
        s_miss[s_nmiss].h = h;
        s_miss[s_nmiss].stage = stage;
        s_nmiss++;
    }
    return NULL;
}

/* nv2a_vk.c psh_key: the combiner registers that change the fragment text. */
static void psh_key(const uint32_t *r, Nv2aPshKey *k)
{
    int i;
    memset(k, 0, sizeof *k);
    for (i = 0; i < 8; i++) {
        k->color_icw[i] = r[0xAC0 / 4 + i];
        k->color_ocw[i] = r[0x1E40 / 4 + i];
        k->alpha_icw[i] = r[0x260 / 4 + i];
        k->alpha_ocw[i] = r[0xAA0 / 4 + i];
    }
    k->control = r[0x1E60 / 4];
    k->final0 = r[0x288 / 4];
    k->final1 = r[0x28C / 4];
    k->shader_program = r[0x1E70 / 4];
    k->other_input = r[0x1E78 / 4];
}

/* nv2a_vk.c prog_cmp_mask: attributes a vertex program reads as CMP normals. */
static uint16_t cmp_mask(const Nv2aRawBatch *b)
{
    uint16_t m = 0;
    uint32_t a;
    if (b->xform != 2)
        return 0;
    for (a = 0; a < NV2A_RAW_ATTRS; a++)
        if ((b->attr_direct & (1u << a)) && b->direct[a].type == 6)
            m |= (uint16_t)(1u << a);
    return m;
}

/* A program: its key (as nv2a_vk's VkProg + PipeKey.nat) and its two shaders. */
typedef struct {
    uint32_t   used, nat;
    uint32_t   vgen;                    /* vp_prog_gen the key was made from */
    uint16_t   cmpm;
    Nv2aPshKey pk;
    const DkShader *vs, *fs;            /* NULL: no DKSH (draw skipped) */
} DkProg;

#define PROG_SLOTS 1024                 /* ponytail: linear search, Conker has ~305 programs; hash it if it shows in a profile */
static DkProg s_prog[PROG_SLOTS];
static uint32_t s_nprog;

static const DkProg *prog_for(const Nv2aRawBatch *b)
{
    static char vsrc[320 * 1024], fsrc[64 * 1024];
    Nv2aPshKey pk;
    uint32_t nat, i;
    uint16_t cmpm = cmp_mask(b);
    const uint32_t *r = b->regs;
    DkProg *p;
    size_t n;

    psh_key(r, &pk);
    /* nv2a_vk: ALPHA_TEST_ENABLE off or ALPHA_FUNC ALWAYS -> the no-discard fragment shader */
    nat = !r[0x300 / 4] || r[0x33C / 4] == 0x207;
    for (i = 0; i < s_nprog; i++) {
        p = &s_prog[i];
        if (p->nat == nat && p->cmpm == cmpm && p->vgen == (b->xform == 2 ? b->vp_prog_gen : 0) &&
            !memcmp(&p->pk, &pk, sizeof pk))
            return p;
    }
    /* ponytail: a full table is cleared, not aged; the texts' DKSH stay loaded */
    if (s_nprog == PROG_SLOTS)
        s_nprog = 0;
    p = &s_prog[s_nprog++];
    memset(p, 0, sizeof *p);
    p->nat = nat;
    p->cmpm = cmpm;
    p->vgen = b->xform == 2 ? b->vp_prog_gen : 0;
    p->pk = pk;

    n = (size_t)snprintf(vsrc, sizeof vsrc, "%s", nv2a_gl_vsh_prelude());
    if (b->xform == 2) {
        int k = nv2a_gl_vsh_program(b->vp_program, b->vp_slots, b->vp_start, vsrc + n, sizeof vsrc - n);
        if (k < 0)
            return p;
        n += (size_t)k;
        snprintf(vsrc + n, sizeof vsrc - n, "%s", nv2a_gl_vsh_main_program());
        if (cmpm)
            nv2a_gl_vsh_cmp(vsrc, sizeof vsrc, cmpm);
    } else {
        snprintf(vsrc + n, sizeof vsrc - n, "%s", nv2a_gl_vsh_fixed());
    }
    if ((nat ? nv2a_gl_psh_no_alpha_test(&pk, fsrc, sizeof fsrc) : nv2a_gl_psh(&pk, fsrc, sizeof fsrc)) < 0)
        return p;
    p->vs = shader_for(vsrc, 0);
    p->fs = shader_for(fsrc, 4);
    return p;
}

/* ── Back end ────────────────────────────────────────────────────────── */

static void dk_draw_raw(const Nv2aRawBatch *b)
{
    const DkProg *p;
    if (!ready())
        return;
    s_draws++;
    p = prog_for(b);
    if (!p->vs || !p->fs) {
        s_skipped++;                    /* K4: no DKSH, no draw */
        return;
    }
    s_ready_draws++;                    /* shaders ready; the draw itself is not written yet */
}

static void dk_clear(const Nv2aSurface *s, const Nv2aRenderState *rs,
                     uint32_t flags, uint32_t argb, uint32_t zstencil)
{
    (void)s; (void)rs; (void)flags; (void)argb; (void)zstencil;
}

static void dk_draw(const Nv2aSurface *s, const Nv2aBatch *b)
{
    (void)s; (void)b;                   /* draw_raw handles every batch */
}

static void dk_flip(void)
{
    if (++s_flips % 300 == 0) {
        missing_flush();                /* the only file access after install */
        fprintf(stderr, "  [DK] flip %u: %u draws, %u with DKSH, %u skipped (no DKSH), "
                "%u texts in missing/, %u KB shader code\n",
                s_flips, s_draws, s_ready_draws, s_skipped, s_missing_written, s_code_used >> 10);
    }
}

static const Nv2aBackend s_backend = {
    dk_clear,
    dk_draw,
    dk_flip,
    dk_draw_raw,
    NV2A_BACKEND_RAW_DIRECT | NV2A_BACKEND_RAW_CMP,
};

void nv2a_dk_install(void)
{
    /* The texts must be nv2a_vk's byte for byte, or no hash matches. */
    nv2a_shader_vk = 1;
    nv2a_shader_depth_clamp = 1;
    dksh_read_all();                    /* RECOMP_CACHE_DIR: main.c sets it before this */
    nv2a_backend_register(&s_backend);
    fprintf(stderr, "[BOOT] NV2A deko3d renderer registered (skeleton: shaders only, no drawing)\n");
}
