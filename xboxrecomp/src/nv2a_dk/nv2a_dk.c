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
#include <switch.h>

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define LOGE(...) fprintf(stderr, "  [DK] " __VA_ARGS__)

#define DK_CODE_BYTES (8u << 20)        /* Conker's 453 DKSH are 1.2 MB in all */

/* Frames in flight, each with its command memory, its data ring (vertices,
 * indices, uniforms, texture uploads) and a fence. */
#define DK_FRAMES     2
#define DK_CMD_CHUNK  (512u << 10)
#define DK_CMD_CHUNKS 16                /* 8 MB of commands per frame */
#define DK_DATA_BYTES (48u << 20)       /* nv2a_vk's RING_BYTES */
#define DK_MAX_IMG    4096              /* image descriptors */
#define DK_MAX_SAMP   512               /* sampler descriptors */
#define DK_SC_W 1280                    /* ponytail: fixed swapchain, no docked 1080p */
#define DK_SC_H 720
#define DK_SC_N 3
#define DK_MAX_SURF  32                 /* as nv2a_vk */
#define DK_MAX_DEPTH 16
#define DK_GARB 512                     /* images freed per frame before a mid-frame flush */

static DkDevice   s_dev;
static DkQueue    s_queue;
static DkMemBlock s_code;
static uint8_t   *s_code_cpu;
static uint32_t   s_code_used;
static int        s_state;              /* 0 not tried, 1 ready, -1 failed */

static uint32_t s_draws, s_ready_draws, s_skipped, s_missing_written, s_flips;
static uint32_t s_clears, s_midflush, s_bar_full, s_bar_frag;

static const char *cache_dir(void)
{
    const char *e = getenv("RECOMP_CACHE_DIR");
    return e && *e ? e : "";
}

static void dksh_upload_all(void);
static int gpu_init(void);

static int ready(void)
{
    DkDeviceMaker dm;
    DkQueueMaker qm;
    DkMemBlockMaker mm;

    if (s_state)
        return s_state > 0;
    s_state = -1;
    dkDeviceMakerDefaults(&dm);         /* depth 0..1, origin upper left (see the viewport swizzle) */
    if (!(s_dev = dkDeviceCreate(&dm))) {
        LOGE("dkDeviceCreate failed\n");
        return 0;
    }
    dkQueueMakerDefaults(&qm, s_dev);
    qm.flags = DkQueueFlags_Graphics;
    if (!(s_queue = dkQueueCreate(&qm))) {
        LOGE("dkQueueCreate failed\n");
        return 0;
    }
    dkMemBlockMakerDefaults(&mm, s_dev, DK_CODE_BYTES);
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    if (!(s_code = dkMemBlockCreate(&mm))) {
        LOGE("code block (%u MB) failed\n", DK_CODE_BYTES >> 20);
        return 0;
    }
    s_code_cpu = (uint8_t *)dkMemBlockGetCpuAddr(s_code);
    if (!gpu_init())
        return 0;
    s_state = 1;
    dksh_upload_all();
    LOGE("device, queue, %u MB code block (%u KB of DKSH from %sdksh/), %ux%u swapchain\n",
         DK_CODE_BYTES >> 20, s_code_used >> 10, cache_dir(), DK_SC_W, DK_SC_H);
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

/* ── Frames, command memory, the data ring ───────────────────────────── */

typedef struct {
    DkCmdBuf   cb;
    DkMemBlock cmd;                     /* DK_CMD_CHUNKS x DK_CMD_CHUNK */
    uint32_t   chunks;                  /* chunks given to cb since its last clear */
    DkMemBlock data;                    /* vertices, indices, uniforms, texture uploads */
    uint8_t   *cpu;
    DkGpuAddr  gpu;
    uint32_t   used;
    DkFence    fence;
    int        pending;                 /* fence signalled by a submitted frame */
    struct { DkMemBlock mem; uint32_t slot; } garb[DK_GARB];
    uint32_t   ngarb;
} DkFrame;

static DkFrame   s_fr[DK_FRAMES];
static DkFrame  *F;                     /* the frame being recorded */
static DkCmdBuf  s_cb;                  /* F->cb */
static uint32_t  s_frame;               /* flips, as nv2a_vk's s_frame (LRU ages) */

/* Image and sampler descriptors: one table each, bound at every list start. */
static DkMemBlock s_descm;
static DkImageDescriptor   *s_imgdesc;
static DkSamplerDescriptor *s_sampdesc;
static DkGpuAddr s_imgdesc_gpu, s_sampdesc_gpu;
static uint32_t  s_free_slot[DK_MAX_IMG], s_nfree;
static int       s_desc_new;            /* a descriptor was written: invalidate before use */

static void cmd_addmem(void *user, DkCmdBuf cb, size_t min)
{
    DkFrame *f = (DkFrame *)user;
    if (f->chunks >= DK_CMD_CHUNKS || min > DK_CMD_CHUNK) {
        /* room() flushes long before this: a single op larger than a chunk */
        LOGE("command memory exhausted (%u chunks, %zu wanted)\n", f->chunks, min);
        abort();
    }
    dkCmdBufAddMemory(cb, f->cmd, f->chunks++ * DK_CMD_CHUNK, DK_CMD_CHUNK);
}

/* What every command list starts with. */
static void list_start(void)
{
    /* Origin upper left with Y negated: clip +Y is the top row, as in Vulkan
     * (deko3d's own Y-axis flag is not in this header). */
    static const DkViewportSwizzle sw = { DkSwizzle_PositiveX, DkSwizzle_NegativeY,
                                          DkSwizzle_PositiveZ, DkSwizzle_PositiveW };
    dkCmdBufBindImageDescriptorSet(s_cb, s_imgdesc_gpu, DK_MAX_IMG);
    dkCmdBufBindSamplerDescriptorSet(s_cb, s_sampdesc_gpu, DK_MAX_SAMP);
    dkCmdBufSetViewportSwizzles(s_cb, 0, &sw, 1);
    dkCmdBufBarrier(s_cb, DkBarrier_None, DkInvalidateFlags_Descriptors);
    s_desc_new = 0;
}

static void garb_free(DkFrame *f)
{
    uint32_t i;
    for (i = 0; i < f->ngarb; i++) {
        dkMemBlockDestroy(f->garb[i].mem);
        if (f->garb[i].slot)
            s_free_slot[s_nfree++] = f->garb[i].slot;
    }
    f->ngarb = 0;
}

static void frame_reset(DkFrame *f)
{
    garb_free(f);
    dkCmdBufClear(f->cb);
    f->chunks = 0;
    dkCmdBufAddMemory(f->cb, f->cmd, f->chunks++ * DK_CMD_CHUNK, DK_CMD_CHUNK);
    f->used = 0;
}

static void rt_forget(void);

/* Submit what F holds, wait for the GPU, start again in the same frame:
 * when its command memory, data ring or garbage list is full. Every binding
 * is made again by the next op. */
static void mid_flush(void)
{
    dkQueueSubmitCommands(s_queue, dkCmdBufFinishList(s_cb));
    dkQueueWaitIdle(s_queue);
    s_midflush++;
    frame_reset(F);
    list_start();
    rt_forget();
}

/* Before an op (draw, clear, upload): room for its commands and data bytes. */
static void room(uint32_t bytes)
{
    if (F->chunks >= DK_CMD_CHUNKS - 1 || F->used + bytes + 4096 > DK_DATA_BYTES ||
        F->ngarb + 8 > DK_GARB)
        mid_flush();
}

/* Data ring bytes; the caller made room() for them. */
static uint32_t ring_alloc(uint32_t size, uint32_t align)
{
    uint32_t off = (F->used + align - 1) & ~(align - 1);
    if (off + size > DK_DATA_BYTES) {   /* room() undercounted: flush anyway */
        mid_flush();
        off = 0;
    }
    F->used = off + size;
    return off;
}

/* ── Images ──────────────────────────────────────────────────────────── */

typedef struct {
    DkImage     img;
    DkImageView view;
    DkMemBlock  mem;                    /* NULL: no image */
    uint32_t    slot;                   /* image descriptor */
} DkImg;

/* renut deko3d-renderer.md: deko3d's tile height for small images is too
 * tall for the hardware; pick it from the rows as nouveau does. */
static void tile_fix(DkImageLayoutMaker *m)
{
    uint32_t rows, gobs, tile, s;
    if (m->flags & (DkImageFlags_PitchLinear | DkImageFlags_CustomTileSize | DkImageFlags_UsageVideo))
        return;
    rows = (m->format >= DkImageFormat_RGBA_BC1 && m->format <= DkImageFormat_RGBA_BC3)
         ? (m->dimensions[1] + 3) / 4 : m->dimensions[1];
    gobs = (rows + rows / 2 + 7) / 8;
    tile = gobs >= 16 ? 4 : gobs >= 8 ? 3 : gobs >= 4 ? 2 : gobs >= 2 ? 1 : 0;
    s = tile;
    while (s && (8u << (s - 1)) >= rows)
        s--;
    if (s == tile)
        return;
    m->flags |= DkImageFlags_CustomTileSize;
    m->tileSize = (DkTileSize)s;
}

/* One image in its own memory block, with an image descriptor. */
static int img_make(DkImg *m, DkImageType type, DkImageFormat fmt, uint32_t flags,
                    uint32_t w, uint32_t h, uint32_t layers, uint32_t levels)
{
    DkImageLayoutMaker lm;
    DkImageLayout lay;
    DkMemBlockMaker mm;
    uint64_t size;

    memset(m, 0, sizeof *m);
    if (!s_nfree) {
        LOGE("image descriptors exhausted (%u)\n", DK_MAX_IMG);
        return 0;
    }
    dkImageLayoutMakerDefaults(&lm, s_dev);
    lm.type = type;
    lm.flags = flags;
    lm.format = fmt;
    lm.dimensions[0] = w;
    lm.dimensions[1] = h;
    lm.dimensions[2] = layers;
    lm.mipLevels = levels;
    tile_fix(&lm);
    dkImageLayoutInitialize(&lay, &lm);
    size = (dkImageLayoutGetSize(&lay) + DK_MEMBLOCK_ALIGNMENT - 1) & ~(uint64_t)(DK_MEMBLOCK_ALIGNMENT - 1);
    if (size > 0xFFFFFFFFull)
        return 0;
    /* ponytail: a memory block per image (nv2a_vk's VkDeviceMemory per image);
     * a heap when the handle count or the allocation time shows up */
    dkMemBlockMakerDefaults(&mm, s_dev, (uint32_t)size);
    mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    if (!(m->mem = dkMemBlockCreate(&mm))) {
        LOGE("image %ux%u fmt %u: %u KB memory block failed\n", w, h, fmt, (uint32_t)(size >> 10));
        return 0;
    }
    dkImageInitialize(&m->img, &lay, m->mem, 0);
    dkImageViewDefaults(&m->view, &m->img);
    m->slot = s_free_slot[--s_nfree];
    dkImageDescriptorInitialize(&s_imgdesc[m->slot], &m->view, false, false);
    s_desc_new = 1;
    return 1;
}

/* Freed once the GPU is past this frame. */
static void img_free(DkImg *m)
{
    if (!m->mem)
        return;
    if (F->ngarb == DK_GARB)
        mid_flush();
    F->garb[F->ngarb].mem = m->mem;
    F->garb[F->ngarb].slot = m->slot;
    F->ngarb++;
    memset(m, 0, sizeof *m);
}

/* ── Surfaces and depth buffers (nv2a_vk's, at render scale 1) ───────── */

typedef struct {
    uint32_t va, w, h, aa_sx, aa_sy, used, gen;
    int      dirty;                     /* rendered since the last barrier */
    int      sampled;                   /* sampled since the last barrier */
    DkImg    im;
} DkSurf;

typedef struct {
    uint32_t va, w, h, used;
    DkImg    im;
} DkDepth;

static DkSurf   s_surf[DK_MAX_SURF];
static DkDepth  s_depth[DK_MAX_DEPTH];
static DkSurf  *s_last;                 /* last surface drawn or cleared */
static DkSurf  *s_rt;                   /* bound render target */
static DkDepth *s_rt_d;
static int      s_rt_bound;
static int      s_drew_any;
static const uint32_t *s_regs;          /* regs of the last draw_raw (clears read them) */

static DkSwapchain s_sc;
static DkImg       s_sc_img[DK_SC_N];

static void rt_forget(void)
{
    s_rt_bound = 0;
}

static void set_scissor(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    DkScissor sc = { x, y, w, h };
    dkCmdBufSetScissors(s_cb, 0, &sc, 1);
}

static void set_viewport(uint32_t w, uint32_t h)
{
    DkViewport vp = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
    dkCmdBufSetViewports(s_cb, 0, &vp, 1);
}

static DkSurf *surf_find(uint32_t va)
{
    int i;
    for (i = 0; i < DK_MAX_SURF; i++)
        if (s_surf[i].im.mem && s_surf[i].va == va)
            return &s_surf[i];
    return NULL;
}

static DkSurf *surf_get(uint32_t va, uint32_t w, uint32_t h, uint32_t aa_sx, uint32_t aa_sy)
{
    DkSurf *s = surf_find(va), *victim = NULL;
    const DkImageView *cv;
    int i;

    /* nv2a_vk: keep the surface while the clip fits, grow it when it does not */
    if (s && s->w == w && s->h >= h) {
        s->used = s_frame;
        return s;
    }
    if (!s) {
        for (i = 0; i < DK_MAX_SURF; i++) {
            if (!s_surf[i].im.mem) { victim = &s_surf[i]; break; }
            if (!victim || s_surf[i].used < victim->used) victim = &s_surf[i];
        }
        s = victim;
    }
    if (s->im.mem) {
        if (s_rt == s) s_rt = NULL, s_rt_bound = 0;
        if (s_last == s) s_last = NULL;
        img_free(&s->im);
    }
    memset(s, 0, sizeof *s);
    if (!img_make(&s->im, DkImageType_2D, DkImageFormat_RGBA8_Unorm,
                  DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine, w, h, 1, 1)) {
        LOGE("surface 0x%08X %ux%u: image creation failed\n", va, w, h);
        return NULL;
    }
    s->va = va; s->w = w; s->h = h; s->used = s_frame;
    s->aa_sx = aa_sx; s->aa_sy = aa_sy;
    /* nv2a_vk clears a new surface to opaque black */
    cv = &s->im.view;
    dkCmdBufBindRenderTargets(s_cb, &cv, 1, NULL);
    set_scissor(0, 0, w, h);
    dkCmdBufClearColorFloat(s_cb, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
    s->dirty = 1;
    s_rt_bound = 0;
    return s;
}

static DkDepth *depth_get(uint32_t va, uint32_t w, uint32_t h)
{
    DkDepth *d, *victim = NULL;
    int i;

    for (i = 0; i < DK_MAX_DEPTH; i++) {
        if (s_depth[i].im.mem && s_depth[i].va == va && s_depth[i].w == w && s_depth[i].h == h) {
            s_depth[i].used = s_frame;
            return &s_depth[i];
        }
        if (!victim || (victim->im.mem && (!s_depth[i].im.mem || s_depth[i].used < victim->used)))
            victim = &s_depth[i];
    }
    d = victim;
    if (d->im.mem) {
        if (s_rt_d == d) s_rt_d = NULL, s_rt_bound = 0;
        img_free(&d->im);
    }
    memset(d, 0, sizeof *d);
    if (!img_make(&d->im, DkImageType_2D, DkImageFormat_Z24S8, DkImageFlags_UsageRender, w, h, 1, 1)) {
        LOGE("depth 0x%08X %ux%u: image creation failed\n", va, w, h);
        return NULL;
    }
    d->va = va; d->w = w; d->h = h; d->used = s_frame;
    /* nv2a_vk: the first pass clears a new depth buffer to 1.0, stencil 0 */
    dkCmdBufBindRenderTargets(s_cb, NULL, 0, &d->im.view);
    set_scissor(0, 0, w, h);
    dkCmdBufClearDepthStencil(s_cb, true, 1.0f, 0xFF, 0);
    s_rt_bound = 0;
    return d;
}

/* nv2a_vk target(): the surface (made on first use) and its depth buffer. */
static DkSurf *target(const Nv2aSurface *sf, uint32_t zeta_va, DkDepth **dout)
{
    uint32_t bpp = sf->bytes_per_pixel ? sf->bytes_per_pixel : 4;
    uint32_t w = sf->pitch ? sf->pitch / bpp : sf->width;
    uint32_t h = sf->clip_y + sf->height;
    DkSurf *s;

    *dout = NULL;
    if (w < sf->clip_x + sf->width) w = sf->clip_x + sf->width;
    if (!w || !h || !sf->color_va || w > 4096 || h > 4096)
        return NULL;
    s = surf_get(sf->color_va, w, h, sf->aa_sx ? sf->aa_sx : 1, sf->aa_sy ? sf->aa_sy : 1);
    if (s && zeta_va)
        *dout = depth_get(zeta_va, s->w, s->h);
    if (s)
        s_last = s;
    return s;
}

/* Bind s (and d) for rendering. A surface sampled since the last barrier
 * must not be overwritten before those reads finish. */
static void rt_bind(DkSurf *s, DkDepth *d)
{
    const DkImageView *cv = &s->im.view;
    if (s->sampled) {
        dkCmdBufBarrier(s_cb, DkBarrier_Fragments, DkInvalidateFlags_Image);
        s_bar_frag++;
        s->sampled = 0;
    }
    if (s_rt_bound && s_rt == s && s_rt_d == d)
        return;
    dkCmdBufBindRenderTargets(s_cb, &cv, 1, d ? &d->im.view : NULL);
    set_viewport(s->w, s->h);
    s_rt = s;
    s_rt_d = d;
    s_rt_bound = 1;
}

static void byte_f4(uint32_t argb, float c[4])
{
    c[0] = (float)((argb >> 16) & 0xFF) / 255.0f;
    c[1] = (float)((argb >> 8) & 0xFF) / 255.0f;
    c[2] = (float)(argb & 0xFF) / 255.0f;
    c[3] = (float)(argb >> 24) / 255.0f;
}

static uint32_t zmax_of(const uint32_t *r)
{
    return ((r[0x208 / 4] >> 4) & 0xF) == 1 ? 0xFFFFu : 0xFFFFFFu;
}

/* ── Setup ───────────────────────────────────────────────────────────── */

static int gpu_init(void)
{
    DkMemBlockMaker mm;
    DkCmdBufMaker cm;
    DkSwapchainMaker sm;
    const DkImage *imgs[DK_SC_N];
    uint32_t i, ib = DK_MAX_IMG * sizeof(DkImageDescriptor), sb = DK_MAX_SAMP * sizeof(DkSamplerDescriptor);

    dkMemBlockMakerDefaults(&mm, s_dev, (ib + sb + DK_MEMBLOCK_ALIGNMENT - 1) & ~(DK_MEMBLOCK_ALIGNMENT - 1));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    if (!(s_descm = dkMemBlockCreate(&mm))) {
        LOGE("descriptor block failed\n");
        return 0;
    }
    s_imgdesc = (DkImageDescriptor *)dkMemBlockGetCpuAddr(s_descm);
    s_sampdesc = (DkSamplerDescriptor *)((uint8_t *)s_imgdesc + ib);
    s_imgdesc_gpu = dkMemBlockGetGpuAddr(s_descm);
    s_sampdesc_gpu = s_imgdesc_gpu + ib;
    for (i = DK_MAX_IMG; i-- > 1;)      /* slot 0 stays unused (0 = none in the garbage list) */
        s_free_slot[s_nfree++] = i;

    for (i = 0; i < DK_FRAMES; i++) {
        DkFrame *f = &s_fr[i];
        dkMemBlockMakerDefaults(&mm, s_dev, DK_CMD_CHUNK * DK_CMD_CHUNKS);
        mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        if (!(f->cmd = dkMemBlockCreate(&mm))) {
            LOGE("command block failed\n");
            return 0;
        }
        dkMemBlockMakerDefaults(&mm, s_dev, DK_DATA_BYTES);
        mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        if (!(f->data = dkMemBlockCreate(&mm))) {
            LOGE("data ring (%u MB) failed\n", DK_DATA_BYTES >> 20);
            return 0;
        }
        f->cpu = (uint8_t *)dkMemBlockGetCpuAddr(f->data);
        f->gpu = dkMemBlockGetGpuAddr(f->data);
        dkCmdBufMakerDefaults(&cm, s_dev);
        cm.userData = f;
        cm.cbAddMem = cmd_addmem;
        if (!(f->cb = dkCmdBufCreate(&cm))) {
            LOGE("command buffer failed\n");
            return 0;
        }
    }

    for (i = 0; i < DK_SC_N; i++) {
        if (!img_make(&s_sc_img[i], DkImageType_2D, DkImageFormat_RGBA8_Unorm,
                      DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_Usage2DEngine,
                      DK_SC_W, DK_SC_H, 1, 1))
            return 0;
        imgs[i] = &s_sc_img[i].img;
    }
    dkSwapchainMakerDefaults(&sm, s_dev, nwindowGetDefault(), imgs, DK_SC_N);
    if (!(s_sc = dkSwapchainCreate(&sm))) {
        LOGE("swapchain failed\n");
        return 0;
    }

    F = &s_fr[0];
    s_cb = F->cb;
    frame_reset(F);
    list_start();
    return 1;
}

/* ── Back end ────────────────────────────────────────────────────────── */

static void dk_draw_raw(const Nv2aRawBatch *b)
{
    const DkProg *p;
    if (!ready())
        return;
    s_regs = b->regs;
    s_draws++;
    p = prog_for(b);
    if (!p->vs || !p->fs) {
        s_skipped++;                    /* K4: no DKSH, no draw */
        return;
    }
    s_ready_draws++;                    /* shaders ready; the draw itself is not written yet */
}

/* nv2a_vk vk_clear: the rect from SET_CLEAR_RECT, the colour in the
 * surface's own format, a masked colour clear in one command. */
static void dk_clear(const Nv2aSurface *sf, const Nv2aRenderState *rs,
                     uint32_t flags, uint32_t argb, uint32_t zstencil)
{
    uint32_t x0 = 0, y0 = 0, x1, y1;
    DkSurf *s;
    DkDepth *d;
    float c[4];

    if (!ready())
        return;
    room(0);
    s = target(sf, rs ? rs->zeta_va : 0, &d);
    if (!s)
        return;
    if (!(flags & 0xF0) && !(d && (flags & 3)))
        return;
    x1 = s->w;
    y1 = s->h;
    if (s_regs) {
        uint32_t hz = s_regs[0x1D98 / 4], vt = s_regs[0x1D9C / 4];
        uint32_t a0 = (hz & 0xFFFF) * s->aa_sx, a1 = ((hz >> 16) + 1) * s->aa_sx;
        uint32_t b0 = (vt & 0xFFFF) * s->aa_sy, b1 = ((vt >> 16) + 1) * s->aa_sy;
        if (a1 > s->w) a1 = s->w;
        if (b1 > s->h) b1 = s->h;
        if (a1 > a0 && b1 > b0)
            x0 = a0, x1 = a1, y0 = b0, y1 = b1;
    }
    if (d && x1 > d->w) x1 = d->w;
    if (d && y1 > d->h) y1 = d->h;
    if (x1 <= x0 || y1 <= y0)
        return;
    if (flags & 0xF0) {
        uint32_t cf = s_regs ? s_regs[0x0208 / 4] & 0xF : 0;
        if (cf == 3) {                                  /* R5G6B5 */
            uint32_t r5 = (argb >> 11) & 0x1F, g6 = (argb >> 5) & 0x3F, b5 = argb & 0x1F;
            argb = 0xFF000000u | ((r5 << 3 | r5 >> 2) << 16) | ((g6 << 2 | g6 >> 4) << 8)
                 | (b5 << 3 | b5 >> 2);
        } else if (cf == 1 || cf == 2) {                /* X1R5G5B5 */
            uint32_t r5 = (argb >> 10) & 0x1F, g5 = (argb >> 5) & 0x1F, b5 = argb & 0x1F;
            argb = 0xFF000000u | ((r5 << 3 | r5 >> 2) << 16) | ((g5 << 3 | g5 >> 2) << 8)
                 | (b5 << 3 | b5 >> 2);
        }
    }
    rt_bind(s, d);
    set_scissor(x0, y0, x1 - x0, y1 - y0);     /* deko3d clears honour the scissor */
    if (flags & 0xF0) {
        /* CLEAR_SURFACE R 0x10, G 0x20, B 0x40, A 0x80 = DkColorMask_R..A << 4 */
        byte_f4(argb, c);
        dkCmdBufClearColorFloat(s_cb, 0, (flags >> 4) & 0xF, c[0], c[1], c[2], c[3]);
    }
    if (d && (flags & 3)) {
        uint32_t zmax = s_regs ? zmax_of(s_regs) : 0xFFFFFFu;
        uint32_t z = zmax == 0xFFFFu ? (zstencil & 0xFFFF) : (zstencil >> 8);
        dkCmdBufClearDepthStencil(s_cb, (flags & 1) != 0, (float)((double)z / (double)zmax),
                                  (flags & 2) ? 0xFF : 0, zstencil & 0xFF);
    }
    s_clears++;
    s->dirty = 1;
    s->gen++;
}

static void dk_draw(const Nv2aSurface *s, const Nv2aBatch *b)
{
    (void)s; (void)b;                   /* draw_raw handles every batch */
}

/* The next frame slot: wait until the GPU is done with it. */
static void frame_next(void)
{
    F = &s_fr[(F - s_fr + 1) % DK_FRAMES];
    s_cb = F->cb;
    if (F->pending) {
        if (dkFenceWait(&F->fence, 2000000000ll) != DkResult_Success)
            LOGE("frame fence: GPU 2 s late\n");
        F->pending = 0;
    }
    frame_reset(F);
    list_start();
    rt_forget();
}

/* nv2a_vk vk_flip: the presented surface (g_nv2a_present_va, else the last
 * drawn), letterboxed at its logical aspect, linear blit, black around. */
static void dk_flip(void)
{
    extern uint32_t g_nv2a_present_va;
    DkSurf *s = s_last, *p;
    int slot;

    if (!ready())
        return;
    p = g_nv2a_present_va ? surf_find(g_nv2a_present_va) : NULL;
    if (p)
        s = p;
    s_frame++;

    /* The frame's work first, so it runs while the image is acquired. */
    dkQueueSubmitCommands(s_queue, dkCmdBufFinishList(s_cb));
    slot = dkQueueAcquireImage(s_queue, s_sc);
    {
        const DkImageView *dv = &s_sc_img[slot].view;
        dkCmdBufBarrier(s_cb, DkBarrier_Full, DkInvalidateFlags_Image);
        dkCmdBufBindRenderTargets(s_cb, &dv, 1, NULL);
        set_scissor(0, 0, DK_SC_W, DK_SC_H);
        dkCmdBufClearColorFloat(s_cb, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
        if (s && s_drew_any) {
            float lw = (float)s->w / (float)s->aa_sx, lh = (float)s->h / (float)s->aa_sy;
            float ww = (float)DK_SC_W, wh = (float)DK_SC_H, scale;
            int dw, dh, dx, dy;
            if (xbox_video_widescreen() && lw < lh * 1.5f)
                lw = lh * 16.0f / 9.0f;
            scale = ww / lw < wh / lh ? ww / lw : wh / lh;
            dw = (int)(lw * scale); dh = (int)(lh * scale);
            dx = ((int)ww - dw) / 2; dy = ((int)wh - dh) / 2;
            if (dw > 0 && dh > 0) {
                DkImageRect sr = { 0, 0, 0, s->w, s->h, 1 };
                DkImageRect dr = { (uint32_t)dx, (uint32_t)dy, 0, (uint32_t)dw, (uint32_t)dh, 1 };
                dkCmdBufBarrier(s_cb, DkBarrier_Full, 0);
                dkCmdBufBlitImage(s_cb, &s->im.view, &sr, dv, &dr, DkBlitFlag_FilterLinear, 0);
            }
        }
        dkCmdBufBarrier(s_cb, DkBarrier_Full, 0);
        dkQueueSubmitCommands(s_queue, dkCmdBufFinishList(s_cb));
    }
    dkQueueSignalFence(s_queue, &F->fence, false);
    F->pending = 1;
    dkQueuePresentImage(s_queue, s_sc, slot);
    if (dkQueueIsInErrorState(s_queue)) {
        static int said;
        if (!said++)
            LOGE("queue in error state after flip %u\n", s_frame);
    }
    for (p = s_surf; p < s_surf + DK_MAX_SURF; p++)
        p->dirty = p->sampled = 0;      /* the Full barrier covered them */
    frame_next();

    if (++s_flips % 60 == 0)
        missing_flush();                /* the only file access after install */
    if (s_flips % 300 == 0)
        LOGE("flip %u: %u draws, %u with DKSH, %u skipped (no DKSH), %u clears, "
             "%u texts in missing/, %u KB shader code, %u mid-frame flushes, barriers %u full %u frag\n",
             s_flips, s_draws, s_ready_draws, s_skipped, s_clears, s_missing_written,
             s_code_used >> 10, s_midflush, s_bar_full, s_bar_frag);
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
    fprintf(stderr, "[BOOT] NV2A deko3d renderer registered (clear and present; no draws yet)\n");
}
