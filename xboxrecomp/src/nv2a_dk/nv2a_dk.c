/*
 * nv2a_dk.c -- NV2A renderer on deko3d (K2-K6 of the deko3d port).
 *
 * Why: the Vulkan renderer (nv2a_vk) compiles GLSL -> SPIR-V -> NAK at draw
 * time on the console (stutter on every new program). deko3d takes shaders
 * precompiled for Maxwell (DKSH), made on the PC by uam and built into the
 * NRO; a text the set does not have is compiled here by the same uam.
 *
 * Done:
 *   K2  device, graphics queue, a code block for shader code.
 *   K3  draw_raw: the Vulkan GLSL nv2a_vk would compile for the batch (the
 *       same generators, gl_vsh.c/gl_psh.c in Vulkan mode with depth clamp
 *       on, so the same text and the same hash), its DKSH looked up by
 *       nv2a_vk's text hash: <cache>/dksh/<hash16>.vert.dksh / .frag.dksh,
 *       made by tools/deko3d/k1.py (from vkprog.bin or from missing/).
 *   K4  a text without DKSH is compiled on the console (dksh_compile; kept
 *       in <cache>/dksh-uam110p8/); only if that fails is the batch skipped.
 *       Before the first frame, texts left in missing/ are compiled too.
 *       Each text the NRO lacked is written once to <cache>/missing/<hash16>.vert / .frag (as generated,
 *       before the uam rewrite) for `k1.py --glsl-dir`, with one line in
 *       <cache>/missing/missing.log: "<hash16> vert|frag flip <n>".
 * No file access while drawing: nv2a_dk_install reads every DKSH in
 * romfs:/dksh/ (built into the NRO) and <cache>/dksh/ (additions) into RAM,
 * ready() puts them all in the code block, and a
 * text without DKSH is kept in RAM and written to missing/ by dk_flip
 * (every 60 flips).
 *   K6  nv2a_vk's draw path on deko3d: two frames in flight (command
 *       memory, a 48 MB data ring, a fence), surfaces and depth buffers,
 *       clear, the texture cache (DXT as BC, the rest decoded, mips by 2D
 *       blits), samplers, stored vertex formats, VsU/VsC/FsU, blend, depth,
 *       stencil, cull and scissor as nv2a_vk sets them, and the present
 *       (a letterboxed linear blit into a 1280x720 swapchain), the port's
 *       overlay menu (2D blend blit) and the FPS digits (scissored clears).
 * Not done (CLAUDE.md Findings, deko3d K6): instancing (speed only).
 * The overlay and the FPS digits were not run
 * on a console.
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
#include "../platform/overlay.h"

#include <deko3d.h>
#include <switch.h>

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define LOGE(...) fprintf(stderr, "  [DK] " __VA_ARGS__)

#define DK_CODE_BYTES (16u << 20)       /* every DKSH is loaded at boot; with packed-normal variants 8 MB is tight */

/* Frames in flight, each with its command memory, its data ring (vertices,
 * indices, uniforms, texture uploads) and a fence. */
#define DK_FRAMES     2
#define DK_CMD_CHUNK  (512u << 10)
#define DK_CMD_CHUNKS 16                /* 8 MB of commands per frame */
/* Unused tail of each chunk: deko3d 0.5.0 dkCmdBufBindVtxBuffers reserves 5
 * words per buffer and writes 6, so near a chunk end it writes up to 15 words
 * past the end; without this tail they land on the next chunk's first
 * commands (CLAUDE.md, Eden crash, chunk overrun). */
#define DK_CMD_SLACK  4096
#define DK_CMD_USE    (DK_CMD_CHUNK - DK_CMD_SLACK)
#define DK_DATA_BYTES (48u << 20)       /* nv2a_vk's RING_BYTES */
#define DK_MAX_IMG    4096              /* image descriptors */
#define DK_MAX_SAMP   512               /* sampler descriptors */
#define DK_SC_W 1280                    /* ponytail: fixed swapchain, no docked 1080p */
#define DK_SC_H 720
#define DK_SC_N 3
#define DK_MAX_SURF  128                /* as nv2a_vk */
#define DK_MAX_DEPTH 16
#define DK_GARB 512                     /* images freed per frame before a mid-frame flush */

static DkDevice   s_dev;
static DkQueue    s_queue;
static DkMemBlock s_code;
static uint8_t   *s_code_cpu;
static uint32_t   s_code_used;
static int        s_state;              /* 0 not tried, 1 ready, -1 failed */

static uint32_t s_draws, s_ready_draws, s_skipped, s_missing_written, s_flips, s_compiled;

/* [ft] meter: ns summed over the flips since the last line (one line per 60 flips). */
static struct { u64 fence, submit, flush, acquire, present, total; uint32_t imgs, mk, rm; } s_ft;
static uint32_t s_clears, s_midflush, s_bar_full, s_bar_frag;
static uint32_t s_prim_runs[11];        /* executed draws per NV2A prim */
static uint32_t s_kick_max;             /* most gpfifo entries in one kickoff */

/* dk6 died in dkQueuePresentImage: deko3d's Queue::flush aborts when the
 * gpfifo kickoff fails and the channel has no error notification, and the
 * log said nothing. --wrap=nvGpuChannelKickoff (CMakeLists.txt) logs every
 * failed kickoff (deko3d's own; libnx's auto-kick inside AppendEntry is not
 * wrapped) with its result and entry count. */
Result __real_nvGpuChannelKickoff(NvGpuChannel *c);
Result __wrap_nvGpuChannelKickoff(NvGpuChannel *c)
{
    uint32_t n = c->num_entries, tries = 0;
    Result rc = __real_nvGpuChannelKickoff(c);
    /* Console, save load: rc 0xD5C (nvdrv "insufficient memory"), 302 entries.
     * A failed kickoff keeps its entries, so ask again for up to 2 s while the
     * GPU drains. A dead channel fails every time; deko3d then aborts as before. */
    while (R_FAILED(rc) && tries < 200) {
        if (!tries) {
            NvError ne = { 0 };
            NvNotification nn = { 0 };
            nvGpuChannelGetErrorInfo(c, &ne);
            nvGpuChannelGetErrorNotification(c, &nn);
            LOGE("gpfifo kickoff failed: rc 0x%X (module %u, desc %u), %u entries, flip %u; "
                 "channel error type %u info %u, notification %u; retrying\n",
                 rc, R_MODULE(rc), R_DESCRIPTION(rc), n, s_flips + 1, ne.type, ne.info[0], nn.info32);
            fflush(stderr);
        }
        svcSleepThread(10000000);
        tries++;
        rc = __real_nvGpuChannelKickoff(c);
    }
    if (n > s_kick_max)
        s_kick_max = n;
    if (tries)
        LOGE("gpfifo kickoff %s after %u retries (rc 0x%X)\n",
             R_FAILED(rc) ? "still failing" : "ok", tries, rc);
    return rc;
}

static const char *cache_dir(void)
{
    const char *e = getenv("RECOMP_CACHE_DIR");
    return e && *e ? e : "";
}

static void dksh_upload_all(void);
static void compile_missing(void);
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
    compile_missing();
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

/* Every <root>dksh/<hash16>.vert.dksh / .frag.dksh into RAM. A hash already
 * loaded is left alone. */
/* Shaders compiled on this console go here, apart from the release's own
 * dksh/: the folder's name is the compiler's (uam version and patch level). */
#define LOCAL_DKSH "dksh-uam110p8"

static void dksh_read_dir(const char *root, const char *sub)
{
    char path[512];
    struct dirent *de;
    DIR *dir;
    uint32_t n = 0, bytes = 0;
    snprintf(path, sizeof path, "%s%s", root, sub);
    if (!(dir = opendir(path))) {
        fprintf(stderr, "  [DK] no %s\n", path);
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
        snprintf(path, sizeof path, "%s%s/%s", root, sub, nm);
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
    fprintf(stderr, "  [DK] %u DKSH read from %s%s/ (%u KB)\n", n, root, sub, bytes >> 10);
}

/* The set built into the NRO (romfs, when the build has one), then the SD
 * folder for hashes the NRO does not have: a new shader needs no rebuild. */
static void dksh_read_all(void)
{
    if (R_SUCCEEDED(romfsInit())) {
        dksh_read_dir("romfs:/", "dksh");
        romfsExit();                    /* the files are in RAM now */
    } else {
        fprintf(stderr, "  [DK] no shaders built into this NRO\n");
    }
    dksh_read_dir(cache_dir(), "dksh");
    dksh_read_dir(cache_dir(), LOCAL_DKSH);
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
static struct { char *src; uint64_t h; uint32_t stage, flip; } s_miss[MISS_MAX];
static uint32_t s_nmiss;

/* Each text once: <hash16>.vert|.frag, and one line in missing/missing.log
 * ("<hash16> vert|frag flip <n>", n = the flip count when first met). */
static void missing_flush(void)
{
    char path[512];
    uint32_t i;
    FILE *f, *log;
    if (!s_nmiss)
        return;
    snprintf(path, sizeof path, "%smissing", cache_dir());
    mkdir(path, 0777);
    snprintf(path, sizeof path, "%smissing/missing.log", cache_dir());
    if ((log = fopen(path, "a"))) {
        for (i = 0; i < s_nmiss; i++)
            fprintf(log, "%016llx %s flip %u\n", (unsigned long long)s_miss[i].h,
                    s_miss[i].stage ? "frag" : "vert", s_miss[i].flip);
        fclose(log);
    }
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

/* uam_glsl.c, uam_bridge.cpp */
char *clx_uam_glsl(const char *src);
int clx_uam_compile(const char *glsl, int frag, unsigned char **out, unsigned *size, char *log, unsigned logn);

/* A text the release has no DKSH for: compiled here, once, and kept on the
 * card. The draw waits for it (a short hitch), so nothing is left out.
 * ponytail: synchronous; a queue and a skipped draw if the hitches annoy. */
static int dksh_compile(DkEnt *e, const char *src)
{
    static char log[2048];
    char path[512], tmp[520];
    unsigned char *d = NULL;
    unsigned size = 0;
    const char *ext = e->stage ? "frag" : "vert";
    char *glsl = clx_uam_glsl(src);
    u64 t0 = armGetSystemTick();
    FILE *f;
    int ok;

    log[0] = 0;
    ok = glsl && clx_uam_compile(glsl, e->stage != 0, &d, &size, log, sizeof log) && dksh_init(d, size, &e->sh);
    free(glsl);
    if (!ok) {
        fprintf(stderr, "  [DK] compile failed: %016llx.%s: %s\n", (unsigned long long)e->hash, ext, log);
        free(d);
        return 0;
    }
    snprintf(path, sizeof path, "%s" LOCAL_DKSH, cache_dir());
    mkdir(path, 0777);
    snprintf(path, sizeof path, "%s" LOCAL_DKSH "/%016llx.%s.dksh", cache_dir(), (unsigned long long)e->hash, ext);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if ((f = fopen(tmp, "wb"))) {
        int w = fwrite(d, 1, size, f) == size;
        if (fclose(f) == 0 && w)
            rename(tmp, path);
    }
    free(d);
    fprintf(stderr, "  [DK] compiled on console: %016llx.%s, %u ms (%u so far)\n", (unsigned long long)e->hash, ext,
            (unsigned)(armTicksToNs(armGetSystemTick() - t0) / 1000000), ++s_compiled);
    return 1;
}

static DkCmdBuf s_cb;                   /* tentative: defined with its frame below */

/* Before the game's first frame: every text an earlier run left in missing/
 * and nothing has a DKSH for. The game builds its shaders as it runs, so this
 * folder is all that can be known ahead beyond the built-in set. */
static void compile_missing(void)
{
    static char src[320 * 1024];
    char path[512];
    struct dirent *de;
    DIR *dir;
    snprintf(path, sizeof path, "%smissing", cache_dir());
    if (!(dir = opendir(path)))
        return;
    while ((de = readdir(dir)) != NULL) {
        const char *nm = de->d_name;
        uint32_t stage;
        uint64_t h;
        char *end;
        DkEnt *e;
        FILE *f;
        size_t n;
        if (strlen(nm) != 21)
            continue;
        if (!strcmp(nm + 16, ".vert")) stage = 0;
        else if (!strcmp(nm + 16, ".frag")) stage = 4;
        else continue;
        h = strtoull(nm, &end, 16);
        if (end != nm + 16 || !(e = sh_slot(h, stage)) || e->state)
            continue;
        snprintf(path, sizeof path, "%smissing/%s", cache_dir(), nm);
        if (!(f = fopen(path, "rb")))
            continue;
        n = fread(src, 1, sizeof src - 1, f);
        fclose(f);
        src[n] = 0;
        if (text_hash(src, stage) != h)         /* cut short or edited */
            continue;
        e->hash = h;
        e->stage = stage;
        e->state = dksh_compile(e, src) ? 1 : -1;
    }
    closedir(dir);
}

/* The shader for a text, or NULL when it cannot be compiled. A text the NRO
 * has no DKSH for is kept for missing/ once (the next release takes it). */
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
        s_miss[s_nmiss].flip = s_flips;
        s_nmiss++;
    }
    if (!dksh_compile(e, src))
        return NULL;
    dkCmdBufBarrier(s_cb, DkBarrier_None, DkInvalidateFlags_Shader);    /* new code in the code block */
    e->state = 1;
    return &e->sh;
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
    uint64_t   vkey;                    /* vertex program words' hash, 0 fixed function */
    uint16_t   cmpm;
    Nv2aPshKey pk;
    const DkShader *vs, *fs;            /* NULL: no DKSH (draw skipped) */
    uint64_t   vh, fh;                  /* text hashes (the DKSH file names), for the draw log */
} DkProg;

#define PROG_SLOTS 1024                 /* ponytail: linear search, Conker has ~305 programs; hash it if it shows in a profile */
static DkProg s_prog[PROG_SLOTS];
static uint32_t s_nprog;

/* nv2a_vk.c prog_hash: the program words from vp_start to the end flag. */
static uint64_t prog_hash(const Nv2aRawBatch *b)
{
    uint64_t h = 1469598103934665603ull;
    uint32_t pc, k;
    for (pc = b->vp_start; pc < b->vp_slots; pc++) {
        for (k = 0; k < 4; k++)
            h = (h ^ b->vp_program[pc][k]) * 1099511628211ull;
        if (b->vp_program[pc][3] & 1)
            break;
    }
    return h ? h : 1;
}

static const DkProg *prog_for(const Nv2aRawBatch *b)
{
    static char vsrc[320 * 1024], fsrc[64 * 1024];
    static uint32_t last_gen;
    static uint64_t last_vkey;
    Nv2aPshKey pk;
    uint32_t nat, i;
    uint16_t cmpm = cmp_mask(b);
    const uint32_t *r = b->regs;
    uint64_t vkey = 0;
    DkProg *p;
    size_t n;

    psh_key(r, &pk);
    /* nv2a_vk: ALPHA_TEST_ENABLE off or ALPHA_FUNC ALWAYS -> the no-discard fragment shader */
    nat = !r[0x300 / 4] || r[0x33C / 4] == 0x207;
    /* Keyed by the program words as nv2a_vk's prog_get, not by vp_prog_gen:
     * Conker reloads its programs every frame, a new gen each time. */
    if (b->xform == 2) {
        if (b->vp_prog_gen != last_gen || !last_vkey) {
            last_vkey = prog_hash(b);
            last_gen = b->vp_prog_gen;
        }
        vkey = last_vkey;
    }
    for (i = 0; i < s_nprog; i++) {
        p = &s_prog[i];
        if (p->nat == nat && p->cmpm == cmpm && p->vkey == vkey && !memcmp(&p->pk, &pk, sizeof pk))
            return p;
    }
    /* ponytail: a full table is cleared, not aged; the texts' DKSH stay loaded */
    if (s_nprog == PROG_SLOTS)
        s_nprog = 0;
    p = &s_prog[s_nprog++];
    memset(p, 0, sizeof *p);
    p->nat = nat;
    p->cmpm = cmpm;
    p->vkey = vkey;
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
    p->vh = text_hash(vsrc, 0);
    p->fh = text_hash(fsrc, 4);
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
static uint32_t  s_list_gen;            /* command lists started (self_snapshot's key) */
static int       s_copy_pending;        /* the copy or 2D engine wrote an image since the last Full barrier */

static void cmd_addmem(void *user, DkCmdBuf cb, size_t min)
{
    DkFrame *f = (DkFrame *)user;
    if (f->chunks >= DK_CMD_CHUNKS || min > DK_CMD_USE) {
        /* room() flushes long before this: a single op larger than a chunk */
        LOGE("command memory exhausted (%u chunks, %zu wanted)\n", f->chunks, min);
        abort();
    }
    dkCmdBufAddMemory(cb, f->cmd, f->chunks++ * DK_CMD_CHUNK, DK_CMD_USE);
}

/* Bind cache: what the current command list last sent, by value. A bind
 * whose bytes equal the last one is not sent again. list_start() forgets it
 * all (new list, data ring reset). */
enum { DC_SH, DC_RS, DC_CS, DC_CW, DC_BS, DC_BC, DC_DS, DC_ST, DC_DB, DC_SC, DC_TEX, DC_VA, DC_VS, DC_N };
static uint8_t s_dc[DC_N][128], s_dc_ok[DC_N];

static int dc_same(int k, const void *p, size_t n)
{
    if (n > sizeof s_dc[0])
        return 0;
    if (s_dc_ok[k] && !memcmp(s_dc[k], p, n))
        return 1;
    memcpy(s_dc[k], p, n);
    s_dc_ok[k] = 1;
    return 0;
}

/* Uniform blocks VsU, VsC, FsU and the absent-attribute constants as last
 * uploaded (CPU copies: the ring is CPU-uncached), and the vertex buffers
 * as last bound. */
static uint8_t      s_ubo_last[3][192 * 16];
static int          s_ubo_ok[3];
static uint8_t      s_vc_last[16 * 16];
static DkGpuAddr    s_vc_at;            /* 0: not in this list's ring */
static DkBufExtents s_vb_last[16];
static int          s_vb_ok;

static void dc_forget(void)
{
    memset(s_dc_ok, 0, sizeof s_dc_ok);
    memset(s_ubo_ok, 0, sizeof s_ubo_ok);
    s_vc_at = 0;
    s_vb_ok = 0;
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
    dkCmdBufBarrier(s_cb, DkBarrier_None, DkInvalidateFlags_Descriptors | DkInvalidateFlags_Image);
    s_desc_new = 0;
    s_list_gen++;
    dc_forget();
}

static void garb_free(DkFrame *f)
{
    uint32_t i;
    for (i = 0; i < f->ngarb; i++) {
        dkMemBlockDestroy(f->garb[i].mem);
        s_ft.rm++;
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
    dkCmdBufAddMemory(f->cb, f->cmd, f->chunks++ * DK_CMD_CHUNK, DK_CMD_USE);
    f->used = 0;
}

static void rt_forget(void);

/* Submit what F holds, wait for the GPU, start again in the same frame:
 * when its command memory, data ring or garbage list is full. Every binding
 * is made again by the next op. */
static void mid_flush(void)
{
    u64 t = armGetSystemTick(), ms;
    uint32_t chunks = F->chunks, used = F->used, ngarb = F->ngarb;
    dkQueueSubmitCommands(s_queue, dkCmdBufFinishList(s_cb));
    dkQueueWaitIdle(s_queue);
    ms = armTicksToNs(armGetSystemTick() - t) / 1000000ull;
    if (!s_midflush || ms > 200)
        LOGE("mid-frame flush %u (flip %u): %u cmd chunks, %u KB data, %u freed images, "
             "GPU wait %llu ms\n", s_midflush + 1, s_flips + 1, chunks, used >> 10, ngarb,
             (unsigned long long)ms);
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
    s_ft.imgs++;
    s_ft.mk++;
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

/* ── Surfaces and depth buffers (nv2a_vk's) ──────────────────────────── */

/* w x h is the title's size, pw x ph the stored one (render scale). */
typedef struct {
    uint32_t va, w, h, aa_sx, aa_sy, used, gen;
    uint32_t pw, ph;
    int      dirty;                     /* rendered since the last barrier */
    int      sampled;                   /* sampled since the last barrier */
    DkImg    im;
} DkSurf;

typedef struct {
    uint32_t va, w, h, used;
    uint32_t pw, ph;                    /* as its surface's */
    uint32_t gen;                       /* bumped by every draw or clear with it attached */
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

/* nv2a_vk's render scale and square pixels (stored_size): the port's options
 * set nv2a_vk_scale_pct and xbox_wide_ratio; RECOMP_GL_SCALE forces a scale,
 * RECOMP_VK_SQUARE=0 turns square pixels off. */
extern volatile int nv2a_vk_scale_pct, nv2a_vk_square;
extern volatile float xbox_wide_ratio;
static float s_scale = 1.0f, s_wide = 16.0f / 9.0f;
static int   s_square;

static int scale_changed(void)
{
    static float env_scale = -1.0f;
    static int square_env;
    int pct = nv2a_vk_scale_pct, sq;
    float k, wide = xbox_wide_ratio;

    if (env_scale < 0.0f) {
        const char *e = getenv("RECOMP_GL_SCALE");
        env_scale = e && atof(e) > 0.0 ? (float)atof(e) : 0.0f;
        e = getenv("RECOMP_VK_SQUARE");
        square_env = !(e && *e == '0');
    }
    k = env_scale > 0.0f ? env_scale : pct >= 50 ? (float)pct / 100.0f : 1.0f;
    k = k < 0.5f ? 0.5f : k > 4.0f ? 4.0f : k;
    sq = square_env && xbox_video_widescreen() && nv2a_vk_square;
    if (k == s_scale && sq == s_square && (!sq || wide == s_wide))
        return 0;
    s_scale = k;
    s_square = sq;
    s_wide = wide;
    LOGE("rendering at %gx%s\n", (double)k, sq ? ", square pixels" : "");
    return 1;
}

static void stored_size(uint32_t w, uint32_t h, uint32_t aa_sx, uint32_t *pw, uint32_t *ph)
{
    float kx = s_scale * (s_square ? s_wide * 0.75f / (float)(aa_sx > 1 ? aa_sx : 1) : 1.0f);
    float ky = s_scale;
    if ((float)w * kx > 4096.0f) kx = 4096.0f / (float)w;
    if ((float)h * ky > 4096.0f) ky = 4096.0f / (float)h;
    *pw = (uint32_t)((float)w * kx + 0.5f);
    *ph = (uint32_t)((float)h * ky + 0.5f);
    if (!*pw) *pw = 1;
    if (!*ph) *ph = 1;
}

/* A title coordinate in a surface of size l stored at size p. */
static uint32_t to_stored(uint32_t v, uint32_t p, uint32_t l)
{
    return l ? (v * p + l / 2) / l : v;
}

static void set_scissor(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    DkScissor sc = { x, y, w, h };
    if (!dc_same(DC_SC, &sc, sizeof sc))
        dkCmdBufSetScissors(s_cb, 0, &sc, 1);
}

static void set_viewport(uint32_t w, uint32_t h);

/* The title's rectangle x0,y0-x1,y1 of surface s as a stored scissor. */
static void scissor_of(const DkSurf *s, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1)
{
    x0 = to_stored(x0, s->pw, s->w); x1 = to_stored(x1, s->pw, s->w);
    y0 = to_stored(y0, s->ph, s->h); y1 = to_stored(y1, s->ph, s->h);
    set_scissor(x0, y0, x1 - x0, y1 - y0);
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
    uint32_t pw, ph;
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
    stored_size(w, h, aa_sx, &pw, &ph);
    if (!img_make(&s->im, DkImageType_2D, DkImageFormat_RGBA8_Unorm,
                  DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine, pw, ph, 1, 1)) {
        LOGE("surface 0x%08X %ux%u: image creation failed\n", va, w, h);
        return NULL;
    }
    s->va = va; s->w = w; s->h = h; s->used = s_frame;
    s->pw = pw; s->ph = ph;
    s->aa_sx = aa_sx; s->aa_sy = aa_sy;
    /* nv2a_vk clears a new surface to opaque black */
    cv = &s->im.view;
    dkCmdBufBindRenderTargets(s_cb, &cv, 1, NULL);
    set_scissor(0, 0, pw, ph);
    dkCmdBufClearColorFloat(s_cb, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
    s->dirty = 1;
    s_rt_bound = 0;
    return s;
}

static DkDepth *depth_get(uint32_t va, uint32_t w, uint32_t h, uint32_t pw, uint32_t ph)
{
    DkDepth *d, *victim = NULL;
    int i;

    for (i = 0; i < DK_MAX_DEPTH; i++) {
        if (s_depth[i].im.mem && s_depth[i].va == va && s_depth[i].w == w && s_depth[i].h == h
            && s_depth[i].pw == pw && s_depth[i].ph == ph) {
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
    if (!img_make(&d->im, DkImageType_2D, DkImageFormat_Z24S8, DkImageFlags_UsageRender, pw, ph, 1, 1)) {
        LOGE("depth 0x%08X %ux%u: image creation failed\n", va, w, h);
        return NULL;
    }
    d->va = va; d->w = w; d->h = h; d->used = s_frame;
    d->pw = pw; d->ph = ph;
    /* nv2a_vk: the first pass clears a new depth buffer to 1.0, stencil 0 */
    dkCmdBufBindRenderTargets(s_cb, NULL, 0, &d->im.view);
    set_scissor(0, 0, pw, ph);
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
        *dout = depth_get(zeta_va, s->w, s->h, s->pw, s->ph);
    if (s)
        s_last = s;
    return s;
}

/* A barrier; after it no surface is dirty or sampled any more. */
static void bar(DkBarrier mode, uint32_t inv)
{
    int i;
    dkCmdBufBarrier(s_cb, mode, inv);
    if (mode == DkBarrier_Full) {
        s_bar_full++;
        s_copy_pending = 0;
    } else {
        s_bar_frag++;
    }
    for (i = 0; i < DK_MAX_SURF; i++)
        s_surf[i].dirty = s_surf[i].sampled = 0;
}

/* Bind s (and d) for rendering. A surface sampled since the last barrier
 * must not be overwritten before those reads finish. */
static void rt_bind(DkSurf *s, DkDepth *d)
{
    const DkImageView *cv = &s->im.view;
    if (s->sampled)
        bar(DkBarrier_Fragments, DkInvalidateFlags_Image);
    if (s_rt_bound && s_rt == s && s_rt_d == d)
        return;
    dkCmdBufBindRenderTargets(s_cb, &cv, 1, d ? &d->im.view : NULL);
    set_viewport(s->pw, s->ph);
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

/* ── Textures (nv2a_vk's cache, keys and decoders) ───────────────────── */

extern ptrdiff_t xbox_GetMemoryOffset(void);
extern volatile int nv2a_vk_aniso;      /* the game menu sets them (nv2a_vk.c) */
extern volatile int nv2a_vk_cube_maps;

typedef struct {
    uint32_t va, color, w, h, pitch, hash, bytes;
    uint32_t face;                      /* cube map: bytes per face; 0 = 2D */
    uint32_t levels;
    uint32_t palette_va, palette_reg;   /* format 0x0B */
    DkImageFormat fmt;
    uint32_t used, checked;
    DkImg    im;
} DkTex;

#define DK_MAX_TEX  1024
#define TEX_BUCKETS 2048
static DkTex    s_tex[DK_MAX_TEX];
static uint16_t s_tex_head[TEX_BUCKETS], s_tex_next[DK_MAX_TEX];
static uint64_t s_tex_bytes;
static uint32_t s_palette_reg, s_palette_va;
static DkImg    s_dummy, s_dummy_cube;  /* transparent black 1x1, 2D and cube */
static const Nv2aRawBatch *s_batch;

static uint32_t tex_bucket(uint32_t va, uint32_t color, uint32_t w, uint32_t h)
{
    uint32_t k = va ^ (color << 24) ^ (w << 12) ^ (h << 4);
    k ^= k >> 15; k *= 0x2C1B3C6Du; k ^= k >> 12;
    return k & (TEX_BUCKETS - 1);
}

static void tex_index_add(DkTex *t)
{
    uint32_t b = tex_bucket(t->va, t->color, t->w, t->h);
    uint16_t i = (uint16_t)(t - s_tex);
    s_tex_next[i] = s_tex_head[b];
    s_tex_head[b] = (uint16_t)(i + 1);
}

static void tex_index_del(DkTex *t)
{
    uint16_t *at = &s_tex_head[tex_bucket(t->va, t->color, t->w, t->h)];
    uint16_t i = (uint16_t)(t - s_tex);
    while (*at) {
        if (*at == i + 1) { *at = s_tex_next[i]; return; }
        at = &s_tex_next[*at - 1];
    }
}

static int tex_size_from_format(uint32_t color)
{
    if (color >= 0x0C && color <= 0x0F)
        return 1;
    switch (color) {
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15:
    case 0x16: case 0x17: case 0x18: case 0x1B: case 0x1C: case 0x1D:
    case 0x1E: case 0x1F: case 0x20: case 0x24: case 0x25: case 0x26:
    case 0x2E: case 0x2F: case 0x30: case 0x31: case 0x34: case 0x35:
    case 0x36: case 0x37: case 0x40: case 0x41: case 0x43: case 0x44:
    case 0x45: case 0x46:
        return 0;
    default:
        return 1;
    }
}

static uint32_t bytes_hash(uint32_t va, uint32_t bytes)
{
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset() + va;
    uint32_t h = 2166136261u ^ bytes, step, i;
    if (!bytes)
        return h;
    step = bytes / 256;
    if (step < 4) step = 4;
    step &= ~3u;
    for (i = 0; i + 4 <= bytes; i += step) {
        uint32_t w;
        memcpy(&w, mem + i, 4);
        h = (h ^ w) * 16777619u;
    }
    memcpy(&i, mem + bytes - 4, 4);
    return (h ^ i) * 16777619u;
}

/* Every byte, for linear images (nv2a_vk: movie frames). */
static uint32_t bytes_hash_full(uint32_t va, uint32_t bytes)
{
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset() + va;
    uint64_t a = 14695981039346656037ull ^ bytes, b = 1099511628211ull, x, y;
    uint32_t i;
    for (i = 0; i + 16 <= bytes; i += 16) {
        memcpy(&x, mem + i, 8);
        memcpy(&y, mem + i + 8, 8);
        a = (a ^ x) * 1099511628211ull;
        b = (b ^ y) * 1099511628211ull;
    }
    for (; i < bytes; i++)
        a = (a ^ mem[i]) * 1099511628211ull;
    a ^= b * 31u;
    return (uint32_t)(a ^ (a >> 32));
}

static uint32_t tex_bytes(uint32_t color, uint32_t w, uint32_t h, uint32_t pitch)
{
    if (color == 0x0C) return ((w + 3) / 4) * ((h + 3) / 4) * 8;
    if (color == 0x0E || color == 0x0F) return ((w + 3) / 4) * ((h + 3) / 4) * 16;
    if (pitch) return pitch * h;
    return w * h * 4;
}

static uint32_t swizzle_index(uint32_t u, uint32_t v, uint32_t w, uint32_t h)
{
    uint32_t out = 0, bit = 0, mw = w - 1, mh = h - 1, m;
    for (m = 1; mw >= m || mh >= m; m <<= 1) {
        if (mw >= m) { if (u & m) out |= 1u << bit; bit++; }
        if (mh >= m) { if (v & m) out |= 1u << bit; bit++; }
    }
    return out;
}

static uint32_t s_swz_x[4096], s_swz_y[4096], s_swz_w, s_swz_h;

static void swizzle_tables(uint32_t w, uint32_t h)
{
    uint32_t i;
    if (w == s_swz_w && h == s_swz_h)
        return;
    for (i = 0; i < w; i++) s_swz_x[i] = swizzle_index(i, 0, w, h);
    for (i = 0; i < h; i++) s_swz_y[i] = swizzle_index(0, i, w, h);
    s_swz_w = w;
    s_swz_h = h;
}

static int decode_indexed(uint32_t va, uint32_t w, uint32_t h, uint32_t *out)
{
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    uint32_t entries = 256u >> ((s_palette_reg >> 2) & 3);
    const uint8_t *idx = mem + va;
    uint32_t x, y, pal[256];
    if (!(s_palette_reg & ~0x3Fu))
        return 0;
    memcpy(pal, mem + s_palette_va, entries * 4);
    for (x = entries; x < 256; x++)
        pal[x] = pal[0];                /* past the end reads entry 0 */
    swizzle_tables(w, h);
    for (y = 0; y < h; y++) {
        const uint8_t *row = idx + s_swz_y[y];
        uint32_t *o = out + (size_t)y * w;
        for (x = 0; x < w; x++)
            o[x] = pal[row[s_swz_x[x]]];
    }
    return 1;
}

static void tex_free(DkTex *t)
{
    img_free(&t->im);
    s_tex_bytes -= t->bytes;
    tex_index_del(t);
    memset(t, 0, sizeof *t);
}

static void tex_account(DkTex *t, uint32_t bytes)
{
    static uint64_t budget;
    if (!budget) {
        const char *e = getenv("RECOMP_GL_TEX_MB");
        budget = (uint64_t)(e && atoi(e) > 0 ? atoi(e) : 256) << 20;
    }
    s_tex_bytes += (uint64_t)bytes - t->bytes;
    t->bytes = bytes;
    while (s_tex_bytes > budget) {
        DkTex *lru = NULL;
        uint32_t i;
        for (i = 0; i < DK_MAX_TEX; i++) {
            DkTex *c = &s_tex[i];
            if (c->im.mem && c != t && c->used != s_frame && (!lru || c->used < lru->used))
                lru = c;
        }
        if (!lru)
            break;
        tex_free(lru);
    }
}

/* Tight ring bytes at `off` into one level of one layer.
 * nv2a_vk: a full barrier before every level 0. */
static void tex_copy(DkImg *m, uint32_t w, uint32_t h, uint32_t off, uint32_t layer, uint32_t level)
{
    DkImageView v = m->view;
    DkCopyBuf src = { F->gpu + off, 0, 0 };
    DkImageRect rc = { 0, 0, layer, w >> level ? w >> level : 1, h >> level ? h >> level : 1, 1 };
    if (!level)
        bar(DkBarrier_Full, DkInvalidateFlags_Image);
    v.mipLevelOffset = (uint8_t)level;
    v.mipLevelCount = 1;
    dkCmdBufCopyBufferToImage(s_cb, &src, &v, &rc, 0);
    s_copy_pending = 1;
}

static void tex_upload(DkTex *t, const void *src, uint32_t bytes, uint32_t layer, uint32_t level)
{
    uint32_t off;
    room(bytes);
    off = ring_alloc(bytes, 256);
    memcpy(F->cpu + off, src, bytes);
    tex_copy(&t->im, t->w, t->h, off, layer, level);
}

/* Mip levels 1.. of every layer from level 0, by 2D-engine blits. */
static void gen_mips(DkImg *m, uint32_t w, uint32_t h, uint32_t levels, uint32_t layers)
{
    uint32_t l, f;
    for (l = 1; l < levels; l++) {
        DkImageView sv = m->view, dv = m->view;
        uint32_t nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
        sv.mipLevelOffset = (uint8_t)(l - 1); sv.mipLevelCount = 1;
        dv.mipLevelOffset = (uint8_t)l;       dv.mipLevelCount = 1;
        dkCmdBufBarrier(s_cb, DkBarrier_Full, 0);
        for (f = 0; f < layers; f++) {
            /* A cube face as a plain 2D view: a layered view gives the 2D
             * engine source depth 6 (Eden: "Source depth is not one"). */
            DkImageRect sr = { 0, 0, 0, w, h, 1 }, dr = { 0, 0, 0, nw, nh, 1 };
            if (layers > 1) {
                sv.type = dv.type = DkImageType_2D;
                sv.layerOffset = dv.layerOffset = (uint16_t)f;
                sv.layerCount = dv.layerCount = 1;
            }
            dkCmdBufBlitImage(s_cb, &sv, &sr, &dv, &dr, DkBlitFlag_FilterLinear, 0);
        }
        w = nw;
        h = nh;
    }
    s_copy_pending = 1;
}

static uint32_t full_levels(uint32_t w, uint32_t h)
{
    uint32_t n = 1;
    while ((w > h ? w : h) >> n) n++;
    return n;
}

/* Cube faces follow each other, each with its mip chain, padded to 128. */
static uint32_t cube_face_bytes(uint32_t color, uint32_t w, uint32_t h, uint32_t levels)
{
    uint32_t n = 0, l;
    if (!levels)
        levels = 1;
    for (l = 0; l < levels; l++) {
        n += tex_bytes(color, w, h, 0);
        w = w > 1 ? w / 2 : 1;
        h = h > 1 ? h / 2 : 1;
    }
    return (n + 127) & ~127u;
}

/* One 2D image (layer 0) or cube face from guest memory at va. */
static void tex_fill(DkTex *t, uint32_t va, uint32_t layer)
{
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    uint32_t color = t->color, w = t->w, h = t->h, pitch = t->pitch, *px, off;
    Nv2aTexture nt;

    if (t->fmt != DkImageFormat_BGRA8_Unorm) {
        /* DXT as it is, with the title's mip levels (they follow level 0) */
        uint32_t l, lw = w, lh = h;
        for (l = 0; l < t->levels; l++) {
            uint32_t n = tex_bytes(color, lw, lh, 0);
            tex_upload(t, mem + va, n, layer, l);
            va += n;
            lw = lw > 1 ? lw / 2 : 1;
            lh = lh > 1 ? lh / 2 : 1;
        }
        return;
    }
    room(w * h * 4);
    off = ring_alloc(w * h * 4, 256);
    px = (uint32_t *)(F->cpu + off);
    if (color == 0x12 && pitch && !(pitch & 3) && pitch / 4 >= w) {
        /* linear A8R8G8B8: the bytes are B8G8R8A8 already. nv2a_vk copies
         * with a row length; here rows are packed tight on the CPU */
        uint32_t y;
        for (y = 0; y < h; y++)
            memcpy(px + (size_t)y * w, mem + va + (size_t)y * pitch, w * 4);
        tex_copy(&t->im, w, h, off, layer, 0);
        return;
    }
    if (color == 0x06 || color == 0x07) {
        const uint32_t *src = (const uint32_t *)(mem + va);
        uint32_t x, y, fill = color == 0x07 ? 0xFF000000u : 0;
        swizzle_tables(w, h);
        for (y = 0; y < h; y++) {
            const uint32_t *row = src + s_swz_y[y];
            uint32_t *o = px + (size_t)y * w;
            for (x = 0; x < w; x++)
                o[x] = row[s_swz_x[x]] | fill;
        }
    } else {
        int ok;
        memset(&nt, 0, sizeof nt);
        nt.offset = va; nt.width = w; nt.height = h; nt.pitch = pitch; nt.color = color;
        nt.addr_u = nt.addr_v = 1;
        ok = color == 0x0B ? decode_indexed(va, w, h, px) : nv2a_backend_decode_texture(&nt, px);
        if (!ok) {
            static uint8_t said[256];   /* once per format (nv2a_vk's line) */
            uint32_t k;
            for (k = 0; k < w * h; k++)
                px[k] = 0xFFFF00FFu;
            if (!said[color & 0xFF]) {
                said[color & 0xFF] = 1;
                LOGE("texture 0x%08X format 0x%02X %ux%u not decodable: magenta\n", va, color, w, h);
            }
        }
    }
    nv2a_tex_decoded(va, color, w, h, px);      /* dump / a port's replacement art */
    tex_copy(&t->im, w, h, off, layer, 0);
}

/* nv2a_vk tex_get: the image descriptor of a guest texture. face: bytes per
 * cube face, 0 for 2D; levels: mip levels to sample. */
static uint32_t tex_get(uint32_t va, uint32_t color, uint32_t w, uint32_t h, uint32_t pitch,
                        uint32_t face, uint32_t levels)
{
    static int dump = -1;
    DkTex *t = NULL, *victim = NULL;
    DkImageFormat fmt = DkImageFormat_BGRA8_Unorm;
    uint32_t i, hash, layers = face ? 6 : 1, f, size;
    int bc = 1;

    if (dump < 0) {
        const char *e = getenv("RECOMP_TEX_DUMP");
        dump = e && *e;
    }
    if (dump || (nv2a_tex_hook && w <= 128 && h <= 128))
        bc = 0;
    {
        /* CLX_DK_NOBC=1: every DXT decoded to BGRA8 (bisect: green only with BC images?) */
        static int nobc = -1;
        if (nobc < 0) {
            const char *e = getenv("CLX_DK_NOBC");
            nobc = e && *e && *e != '0';
        }
        if (nobc)
            bc = 0;
    }
    if (bc && color == 0x0C) fmt = DkImageFormat_RGBA_BC1;
    if (bc && color == 0x0E) fmt = DkImageFormat_RGBA_BC2;
    if (bc && color == 0x0F) fmt = DkImageFormat_RGBA_BC3;
    /* ponytail: one level of one layer goes through the ring at once; a
     * larger one (4096x4096 decoded = 64 MB) samples the dummy. Upload in
     * slices if a title needs it. */
    if ((uint64_t)w * h * 4 > DK_DATA_BYTES - (64u << 10))
        return face ? s_dummy_cube.slot : s_dummy.slot;

    for (i = s_tex_head[tex_bucket(va, color, w, h)]; i; i = s_tex_next[i - 1]) {
        DkTex *c = &s_tex[i - 1];
        if (c->im.mem && c->va == va && c->color == color && c->w == w && c->h == h
            && c->face == face && c->pitch == pitch && c->levels == levels && c->fmt == fmt
            && (color != 0x0B || (c->palette_va == s_palette_va && c->palette_reg == s_palette_reg))) {
            t = c;
            break;
        }
    }
    if (t && t->checked == s_frame) {
        t->used = s_frame;
        return t->im.slot;
    }
    size = tex_bytes(color, w, h, pitch);
    if (!face && !pitch && fmt != DkImageFormat_BGRA8_Unorm) {
        uint32_t lw = w, lh = h, level;
        for (level = 1; level < levels; level++) {
            lw = lw > 1 ? lw / 2 : 1; lh = lh > 1 ? lh / 2 : 1;
            size += tex_bytes(color, lw, lh, 0);
        }
    }
    hash = pitch ? bytes_hash_full(va, size) : bytes_hash(va, face ? face * 6 : size);
    if (color == 0x0B)
        hash ^= bytes_hash(s_palette_va, 1024) * 31u;
    if (t && t->hash == hash) {
        t->used = t->checked = s_frame;
        return t->im.slot;
    }
    if (!t) {
        for (i = 0; i < DK_MAX_TEX; i++) {
            DkTex *c = &s_tex[i];
            if (!c->im.mem) { if (!victim || victim->im.mem) victim = c; }
            else if (!victim || (victim->im.mem && c->used < victim->used)) victim = c;
        }
        t = victim;
        if (t->im.mem)
            tex_free(t);
        if (!img_make(&t->im, face ? DkImageType_Cubemap : DkImageType_2D, fmt,
                      fmt == DkImageFormat_BGRA8_Unorm ? DkImageFlags_Usage2DEngine : 0,
                      w, h, layers, levels)) {
            memset(t, 0, sizeof *t);
            return face ? s_dummy_cube.slot : s_dummy.slot;
        }
        t->va = va; t->color = color; t->w = w; t->h = h; t->pitch = pitch; t->fmt = fmt;
        t->face = face; t->levels = levels;
        t->palette_va = s_palette_va; t->palette_reg = s_palette_reg;
        tex_index_add(t);
    }
    t->hash = hash;
    t->used = t->checked = s_frame;
    for (f = 0; f < layers; f++)
        tex_fill(t, va + f * face, f);
    if (fmt == DkImageFormat_BGRA8_Unorm && levels > 1)
        gen_mips(&t->im, w, h, levels, layers);
    size = fmt != DkImageFormat_BGRA8_Unorm ? tex_bytes(color, w, h, 0) : w * h * 4;
    if (levels > 1)
        size += size / 3;
    tex_account(t, size * layers);
    return t->im.slot;
}

/* nv2a_vk self_snapshot: a draw that samples its own target samples a copy
 * of it, as the NV2A reads what was there before the draw. */
static DkImg    s_snap;
static uint32_t s_snap_w, s_snap_h, s_snap_va, s_snap_gen, s_snap_list;

static uint32_t self_snapshot(DkSurf *sf)
{
    DkImageRect rc = { 0, 0, 0, sf->pw, sf->ph, 1 };
    if (sf->pw != s_snap_w || sf->ph != s_snap_h) {
        img_free(&s_snap);
        s_snap_w = s_snap_h = 0;
        if (!img_make(&s_snap, DkImageType_2D, DkImageFormat_RGBA8_Unorm, 0, sf->pw, sf->ph, 1, 1))
            return sf->im.slot;
        s_snap_w = sf->pw;
        s_snap_h = sf->ph;
        s_snap_va = 0;
    }
    if (s_snap_va == sf->va && s_snap_gen == sf->gen && s_snap_list == s_list_gen)
        return s_snap.slot;
    bar(DkBarrier_Full, DkInvalidateFlags_Image);
    dkCmdBufCopyImage(s_cb, &sf->im.view, &rc, &s_snap.view, &rc, 0);
    bar(DkBarrier_Full, DkInvalidateFlags_Image);
    s_snap_va = sf->va; s_snap_gen = sf->gen; s_snap_list = s_list_gen;
    return s_snap.slot;
}

/* ── Samplers ────────────────────────────────────────────────────────── */

static uint32_t s_samp_key[DK_MAX_SAMP], s_nsamp;

static DkWrapMode wrap_mode(uint32_t m)
{
    switch (m) {
    case 2:  return DkWrapMode_MirroredRepeat;
    case 3:  return DkWrapMode_ClampToEdge;
    case 4:  return DkWrapMode_ClampToBorder;
    case 5:  return DkWrapMode_ClampToEdge;
    default: return DkWrapMode_Repeat;
    }
}

/* nv2a_vk sampler_get: key = wrap u | wrap v << 8 | border | filters | mips | aniso << 20. */
static uint32_t sampler_get(uint32_t key)
{
    DkSampler sm;
    uint32_t i;
    float bc[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

    for (i = 0; i < s_nsamp; i++)
        if (s_samp_key[i] == key)
            return i;
    if (s_nsamp == DK_MAX_SAMP)
        return 0;                       /* ponytail: never in practice (nv2a_vk: 6 x 6 x 8 keys x levels) */
    dkSamplerDefaults(&sm);
    sm.wrapMode[0] = wrap_mode(key & 0xF);
    sm.wrapMode[1] = wrap_mode((key >> 8) & 0xF);
    sm.wrapMode[2] = DkWrapMode_Repeat;
    sm.magFilter = (key & 0x10000) ? DkFilter_Nearest : DkFilter_Linear;
    sm.minFilter = (key & 0x20000) ? DkFilter_Nearest : DkFilter_Linear;
    sm.mipFilter = DkMipFilter_Nearest;
    sm.lodClampMax = 0.0f;
    if (key & 0x40000) {
        sm.mipFilter = DkMipFilter_Linear;
        sm.lodClampMax = 1000.0f;
        sm.lodBias = -0.25f;
        if (key >> 20)
            sm.maxAnisotropy = (float)(key >> 20);
    }
    if (key & 0x2000)
        bc[0] = bc[1] = bc[2] = bc[3] = 1.0f;
    else if (key & 0x1000)
        bc[3] = 1.0f;
    for (i = 0; i < 4; i++)
        sm.borderColor[i].value_f = bc[i];
    dkSamplerDescriptorInitialize(&s_sampdesc[s_nsamp], &sm);
    s_desc_new = 1;
    s_samp_key[s_nsamp] = key;
    return s_nsamp++;
}

/* The most recently used depth buffer at va, or NULL. */
static DkDepth *depth_at(uint32_t va)
{
    DkDepth *d = NULL;
    int i;
    for (i = 0; i < DK_MAX_DEPTH; i++)
        if (s_depth[i].im.mem && s_depth[i].va == va && (!d || s_depth[i].used > d->used))
            d = &s_depth[i];
    return d;
}

static void rt_scale(uint32_t w, uint32_t h, uint32_t sw, uint32_t sh,
                     uint32_t aa_sx, uint32_t aa_sy, float scale[2])
{
    uint32_t lw = sw / (aa_sx ? aa_sx : 1), lh = sh / (aa_sy ? aa_sy : 1);
    if (w < lw) scale[0] *= (float)w / (float)lw;
    if (h < lh) scale[1] *= (float)h / (float)lh;
}

/* nv2a_vk depth_as_color: a Z buffer sampled as a colour texture (Conker's
 * depth of field reads its Z24S8 buffer as LIN_R8G8B8A8, format 0x41/0x3F).
 * A fullscreen pass packs the depth into an RGBA8 image as the NV2A's dword
 * (z << 8) | s (stencil 0), in the byte order of the format sampled. The
 * texts are nv2a_vk's zc_pipe texts byte for byte, so they hash the same:
 * their DKSH come from tools/deko3d/k1.py (helpers, or missing/). deko3d
 * samples any image, so the depth image needs no remake (nv2a_vk's
 * SAMPLED usage). Returns the image slot, or 0 (no DKSH: the dummy). */
static DkImg    s_zc;
static uint32_t s_zc_w, s_zc_h, s_zc_slot, s_zc_gen, s_zc_order;
static uint32_t ubo_put(const void *p, uint32_t size);

/* A fullscreen pass's state: its two shaders, no cull, no blend, all
 * channels, no depth or stencil. The caller has done dc_forget(). */
static void pass_state(const DkShader *const sh[2])
{
    DkRasterizerState rs;
    DkColorState cs;
    DkColorWriteState cw;
    DkDepthStencilState ds;

    dkCmdBufBindShaders(s_cb, DkStageFlag_GraphicsMask, sh, 2);
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(s_cb, &rs);
    dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(s_cb, &cs);
    memset(&cw, 0, sizeof cw);
    cw.masks = DkColorMask_RGBA;
    dkCmdBufBindColorWriteState(s_cb, &cw);
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = ds.depthWriteEnable = ds.stencilTestEnable = 0;
    dkCmdBufBindDepthStencilState(s_cb, &ds);
}

/* nv2a_vk's fullscreen-triangle vertex text (zc_pipe, s_pp_vs). */
static const char s_tri_vsrc[] =
    "#version 450\n"
    "void main() {\n"
    "    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static uint32_t depth_as_color(DkDepth *d, uint32_t fmt)
{
    static const char fsrc[] =
        "#version 450\n"
        "layout(set = 0, binding = 0) uniform sampler2D z;\n"
        "layout(push_constant) uniform P { uint order; } pc;\n"
        "layout(location = 0) out vec4 o;\n"
        "void main() {\n"
        "    uint v = uint(texelFetch(z, ivec2(gl_FragCoord.xy), 0).r * 16777215.0 + 0.5);\n"
        "    uvec4 sh = ((uvec4(pc.order) >> uvec4(0u, 2u, 4u, 6u)) & 3u) * 8u;\n"
        "    o = vec4((uvec4(v << 8) >> sh) & 255u) / 255.0;\n"
        "}\n";
    static const DkShader *sh[2];
    static int tried;
    uint32_t order = nv2a_depth_texel_order(fmt), ub[4] = { order, 0, 0, 0 };
    const DkImageView *cv;
    DkBufExtents u;
    DkResHandle th;

    if (!tried) {
        tried = 1;
        sh[0] = shader_for(s_tri_vsrc, 0);
        sh[1] = shader_for(fsrc, 4);
        LOGE("Z buffer 0x%08X sampled as a texture: %s\n", d->va, sh[0] && sh[1]
             ? "packed into colour" : "no DKSH for the pack shaders (missing/), the dummy is sampled");
    }
    if (!sh[0] || !sh[1])
        return 0;
    if (s_zc.mem && s_zc_slot == d->im.slot && s_zc_gen == d->gen && s_zc_order == order)
        return s_zc.slot;
    if (s_zc.mem && (s_zc_w != d->pw || s_zc_h != d->ph))
        img_free(&s_zc);
    if (!s_zc.mem) {
        if (!img_make(&s_zc, DkImageType_2D, DkImageFormat_RGBA8_Unorm, DkImageFlags_UsageRender,
                      d->pw, d->ph, 1, 1))
            return 0;
        s_zc_w = d->pw;
        s_zc_h = d->ph;
    }
    /* Depth writes before -> this read; earlier reads of the copy -> this write. */
    bar(s_copy_pending ? DkBarrier_Full : DkBarrier_Fragments, DkInvalidateFlags_Image);
    if (s_desc_new) {
        dkCmdBufBarrier(s_cb, DkBarrier_None, DkInvalidateFlags_Descriptors);
        s_desc_new = 0;
    }
    cv = &s_zc.view;
    dkCmdBufBindRenderTargets(s_cb, &cv, 1, NULL);
    rt_forget();
    dc_forget();                        /* every bind below is foreign to the draws' cache */
    set_viewport(d->pw, d->ph);
    set_scissor(0, 0, d->pw, d->ph);
    pass_state(sh);
    th = dkMakeTextureHandle(d->im.slot, sampler_get(0));
    dkCmdBufBindTextures(s_cb, DkStage_Fragment, 0, &th, 1);
    u.addr = F->gpu + ubo_put(ub, sizeof ub);   /* the push constant: std140 UBO 15 (k1.py) */
    u.size = sizeof ub;
    dkCmdBufBindUniformBuffers(s_cb, DkStage_Fragment, 15, &u, 1);
    dkCmdBufDraw(s_cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    /* The copy -> the draw that samples it. */
    bar(DkBarrier_Fragments, DkInvalidateFlags_Image);
    s_zc_slot = d->im.slot;
    s_zc_gen = d->gen;
    s_zc_order = order;
    return s_zc.slot;
}

/* nv2a_vk cube_from_surfaces: a cube map whose faces the title renders (six
 * targets, one per face). The faces exist only as surface images, so the cube
 * is assembled from them on the GPU, again whenever a face was drawn into. */
typedef struct {
    uint32_t va, w, h, face, size, used;
    DkImg    im;
    DkSurf  *src[6];
    uint32_t gen[6];
} DkCube;
#define DK_MAX_CUBE 4
static DkCube s_cube[DK_MAX_CUBE];

static DkImageView cube_face_view(const DkImg *m, uint32_t f)
{
    DkImageView v = m->view;                    /* one face as a plain 2D view */
    v.type = DkImageType_2D;
    v.layerOffset = (uint16_t)f;
    v.layerCount = 1;
    v.mipLevelOffset = 0;
    v.mipLevelCount = 1;
    return v;
}

static uint32_t cube_from_surfaces(uint32_t va, uint32_t w, uint32_t h, uint32_t face)
{
    DkCube *c = NULL;
    DkSurf *faces[6];
    uint32_t f, size = 0, levels;
    int i, copied = 0;

    for (f = 0; f < 6; f++) {
        faces[f] = surf_find(va + f * face);
        if (faces[f] && to_stored(w, faces[f]->pw, faces[f]->w) > size)
            size = to_stored(w, faces[f]->pw, faces[f]->w);
    }
    if (!size)
        return s_dummy_cube.slot;
    levels = full_levels(size, size);
    for (i = 0; i < DK_MAX_CUBE; i++)
        if (s_cube[i].im.mem && s_cube[i].va == va && s_cube[i].w == w && s_cube[i].h == h
            && s_cube[i].face == face && s_cube[i].size == size) {
            c = &s_cube[i];
            break;
        }
    if (!c) {
        for (i = 0; i < DK_MAX_CUBE; i++)
            if (!c || !s_cube[i].im.mem || (c->im.mem && s_cube[i].used < c->used))
                c = &s_cube[i];
        if (c->im.mem)
            img_free(&c->im);
        memset(c, 0, sizeof *c);
        if (!img_make(&c->im, DkImageType_Cubemap, DkImageFormat_RGBA8_Unorm,
                      DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine, size, size, 6, levels)) {
            memset(c, 0, sizeof *c);
            return s_dummy_cube.slot;
        }
        for (f = 0; f < 6; f++) {               /* faces never rendered stay empty */
            DkImageView v = cube_face_view(&c->im, f);
            const DkImageView *pv = &v;
            dkCmdBufBindRenderTargets(s_cb, &pv, 1, NULL);
            set_scissor(0, 0, size, size);
            dkCmdBufClearColorFloat(s_cb, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 0.0f);
        }
        rt_forget();
        c->va = va; c->w = w; c->h = h; c->face = face; c->size = size;
        LOGE("cube 0x%08X %ux%u made from rendered faces (stored %u)\n", va, w, h, size);
    }
    c->used = s_frame;
    for (f = 0; f < 6; f++) {
        DkSurf *sf = faces[f];
        if (!sf || (c->src[f] == sf && c->gen[f] == sf->gen))
            continue;
        if (!copied) {
            bar(DkBarrier_Full, DkInvalidateFlags_Image);
            copied = 1;
        }
        {
            DkImageView v = cube_face_view(&c->im, f);
            DkImageRect sr = { 0, 0, 0, to_stored(w, sf->pw, sf->w), to_stored(h, sf->ph, sf->h), 1 };
            DkImageRect dr = { 0, 0, 0, size, size, 1 };
            dkCmdBufBlitImage(s_cb, &sf->im.view, &sr, &v, &dr, DkBlitFlag_FilterLinear, 0);
        }
        c->src[f] = sf;
        c->gen[f] = sf->gen;
    }
    if (copied) {
        if (levels > 1)
            gen_mips(&c->im, size, size, levels, 6);
        bar(DkBarrier_Full, DkInvalidateFlags_Image);
    }
    return c->im.slot;
}

/* nv2a_vk bind_stage: texture stage i as an image and a sampler descriptor. */
static void bind_stage(const uint32_t *regs, int i, float scale[2], uint32_t *img, uint32_t *smp,
                       DkSurf **sampled)
{
    static int cube_env = -1;
    int cube = ((regs[0x1E70 / 4] >> (5 * i)) & 0x1F) == 3, cube_on, dyn_cube = 0;
    uint32_t base = (0x1B00u + (uint32_t)i * 0x40u) / 4;
    uint32_t control0 = regs[base + 3], format = regs[base + 1], color = (format >> 8) & 0xFF;
    uint32_t va, w, h, pitch = 0, addr, filter, key, levels = 1, minf;
    DkSurf *rt;
    DkDepth *zd;

    if (cube_env < 0) {
        const char *e = getenv("RECOMP_VK_CUBE");
        cube_env = !(e && *e == '0');
    }
    cube_on = cube_env && nv2a_vk_cube_maps;
    scale[0] = scale[1] = 1.0f;
    *img = cube ? s_dummy_cube.slot : s_dummy.slot;
    *smp = sampler_get(0);
    *sampled = NULL;
    if (!(control0 & 0x40000000u) || !regs[base])
        return;
    va = s_batch->tex_va[i];
    if (tex_size_from_format(color)) {
        uint32_t most;
        w = 1u << ((format >> 20) & 0xF);
        h = 1u << ((format >> 24) & 0xF);
        most = full_levels(w, h);
        levels = (format >> 16) & 0xF;
        if (!levels) levels = 1;
        if (levels > most) levels = most;
    } else {
        uint32_t rect = regs[base + 7];
        w = rect >> 16;
        h = rect & 0xFFFF;
        pitch = regs[base + 4] >> 16;
        if (w) scale[0] = 1.0f / (float)w;
        if (h) scale[1] = 1.0f / (float)h;
    }
    if (!w || !h || w > 4096 || h > 4096)
        return;
    s_palette_reg = regs[base + 8];
    s_palette_va = s_batch->pal_va[i];
    rt = cube ? NULL : surf_find(va);
    if (cube) {
        /* once per distinct cube stage: what the green-wet-surfaces bisect needs in the log */
        static uint32_t seen[32][4];
        static uint32_t nseen;
        uint32_t k, key1 = color | (levels << 8) | ((format & 4) << 12) | (cube_on << 16);
        for (k = 0; k < nseen && (seen[k][0] != va || seen[k][1] != key1 || seen[k][2] != w); k++) { }
        if (k == nseen && nseen < 32) {
            uint32_t fb = cube_face_bytes(color, w, h, (format >> 16) & 0xF), f, nf = 0;
            for (f = 0; f < 6; f++)
                nf += surf_find(va + f * fb) != NULL;
            seen[nseen][0] = va; seen[nseen][1] = key1; seen[nseen][2] = w; nseen++;
            LOGE("cube stage %d: 0x%08X fmt 0x%02X %ux%u levels %u cube-bit %u, %u of 6 faces are render targets -> %s\n",
                 i, va, color, w, h, levels, (format >> 2) & 1, nf,
                 !(cube_on && (format & 4)) ? "dummy (cube off / bit clear)"
                 : nf ? "cube of rendered faces" : "static cube image");
        }
        if (cube_on && (format & 4)) {
            uint32_t face = cube_face_bytes(color, w, h, (format >> 16) & 0xF), f;
            int any = 0;
            for (f = 0; f < 6; f++)
                any |= surf_find(va + f * face) != NULL;
            if (any) {
                *img = cube_from_surfaces(va, w, h, face);
                levels = 2;
                dyn_cube = 1;
            } else {
                *img = tex_get(va, color, w, h, 0, face, levels);
            }
        }
    } else if (rt) {
        *img = rt->im.slot;
        *sampled = rt;
        rt_scale(w, h, rt->w, rt->h, rt->aa_sx, rt->aa_sy, scale);
    } else if ((zd = depth_at(va)) != NULL) {
        uint32_t slot = depth_as_color(zd, color);
        int k;
        if (slot) {
            *img = slot;
            for (k = 0; k < DK_MAX_SURF; k++)       /* its surface's logical size */
                if (s_surf[k].im.mem && s_surf[k].w == zd->w && s_surf[k].h == zd->h) {
                    rt_scale(w, h, s_surf[k].w, s_surf[k].h, s_surf[k].aa_sx, s_surf[k].aa_sy,
                             scale);
                    break;
                }
        }
    } else {
        *img = tex_get(va, color, w, h, pitch, 0, levels);
    }
    addr = regs[base + 2];
    filter = regs[base + 5];
    key = addr & 0xF0F;
    if ((addr & 0xF) == 4 || ((addr >> 8) & 0xF) == 4) {
        uint32_t bc = regs[base + 9];
        if ((bc & 0x808080u) == 0x808080u) key |= 0x2000;
        else if (bc >> 24 >= 0x80) key |= 0x1000;
    }
    minf = (filter >> 16) & 0xFF;
    if (((filter >> 24) & 0xF) == 1) key |= 0x10000;
    if (minf == 1) key |= 0x20000;
    if (levels > 1 && ((minf >= 3 && minf <= 6) || (dyn_cube && minf != 1))) {
        int an = nv2a_vk_aniso;
        key |= 0x40000;
        if (an > 16) an = 16;
        if (an > 1 && !(key & 0x30000))
            key |= (uint32_t)an << 20;
    }
    *smp = sampler_get(key);
}

/* ── Draw state (nv2a_vk pipe_create + apply_dynamic) ────────────────── */

static DkBlendFactor blend_factor(uint32_t v)
{
    switch (v) {
    case 0: return DkBlendFactor_Zero;
    case 1: return DkBlendFactor_One;
    case 0x300: return DkBlendFactor_SrcColor;
    case 0x301: return DkBlendFactor_InvSrcColor;
    case 0x302: return DkBlendFactor_SrcAlpha;
    case 0x303: return DkBlendFactor_InvSrcAlpha;
    case 0x304: return DkBlendFactor_DstAlpha;
    case 0x305: return DkBlendFactor_InvDstAlpha;
    case 0x306: return DkBlendFactor_DstColor;
    case 0x307: return DkBlendFactor_InvDstColor;
    case 0x308: return DkBlendFactor_SrcAlphaSaturate;
    case 0x8001: return DkBlendFactor_ConstColor;
    case 0x8002: return DkBlendFactor_InvConstColor;
    case 0x8003: return DkBlendFactor_ConstAlpha;
    case 0x8004: return DkBlendFactor_InvConstAlpha;
    default: return DkBlendFactor_One;
    }
}

static DkBlendOp blend_op(uint32_t v)
{
    switch (v) {
    case 0x800A: return DkBlendOp_Sub;
    case 0x800B: return DkBlendOp_RevSub;
    case 0x8007: return DkBlendOp_Min;
    case 0x8008: return DkBlendOp_Max;
    default: return DkBlendOp_Add;
    }
}

/* GL_NEVER 0x200 .. GL_ALWAYS 0x207 -> DkCompareOp_Never 1 .. Always 8 */
static DkCompareOp cmp_op(uint32_t v, uint32_t dflt)
{
    if (!v || v < 0x200 || v > 0x207) v = dflt;
    return (DkCompareOp)(v - 0x200 + 1);
}

static DkStencilOp stencil_op(uint32_t v)
{
    switch (v) {
    case 0x1E01: return DkStencilOp_Replace;
    case 0x1E02: return DkStencilOp_Incr;
    case 0x1E03: return DkStencilOp_Decr;
    case 0x150A: return DkStencilOp_Invert;
    case 0x8507: return DkStencilOp_IncrWrap;
    case 0x8508: return DkStencilOp_DecrWrap;
    default: return DkStencilOp_Keep;
    }
}

static void apply_state(const uint32_t *r, int has_depth)
{
    DkRasterizerState rs;
    DkColorState cs;
    DkColorWriteState cw;
    DkBlendState bs;
    DkDepthStencilState ds;
    uint32_t cm = r[0x358 / 4], m = 0, stest;
    float bias = 0.0f, slope = 0.0f, c[4], db[2];
    uint32_t st[3];

    /* zeroed first: dc_same compares the padding too */
    memset(&rs, 0, sizeof rs);
    memset(&cs, 0, sizeof cs);
    memset(&cw, 0, sizeof cw);
    memset(&bs, 0, sizeof bs);
    memset(&ds, 0, sizeof ds);
    dkRasterizerStateDefaults(&rs);
    rs.depthClampEnable = 1;            /* nv2a_vk pipelines: depth clamp on */
    rs.cullMode = !r[0x308 / 4] ? DkFace_None
                : r[0x39C / 4] == 0x404 ? DkFace_Front
                : r[0x39C / 4] == 0x408 ? DkFace_FrontAndBack : DkFace_Back;
    /* as nv2a_vk: NV2A winding as seen on screen, rows top-first */
    rs.frontFace = r[0x3A0 / 4] == 0x901 ? DkFrontFace_CCW : DkFrontFace_CW;
    rs.provokingVertex = DkProvokingVertex_First;       /* Vulkan's */
    rs.depthBiasEnableMask = DkPolygonFlag_All;         /* nv2a_vk: bias always on, 0 when off */
    if (!dc_same(DC_RS, &rs, sizeof rs))
        dkCmdBufBindRasterizerState(s_cb, &rs);

    dkColorStateDefaults(&cs);
    cs.blendEnableMask = r[0x304 / 4] ? 1 : 0;
    if (!dc_same(DC_CS, &cs, sizeof cs))
        dkCmdBufBindColorState(s_cb, &cs);
    if (cm & 0x00010000u) m |= DkColorMask_R;
    if (cm & 0x00000100u) m |= DkColorMask_G;
    if (cm & 0x00000001u) m |= DkColorMask_B;
    if (cm & 0x01000000u) m |= DkColorMask_A;
    cw.masks = m;
    if (!dc_same(DC_CW, &cw, sizeof cw))
        dkCmdBufBindColorWriteState(s_cb, &cw);
    dkBlendStateDefaults(&bs);
    bs.colorBlendOp = bs.alphaBlendOp = blend_op(r[0x350 / 4]);
    bs.srcColorBlendFactor = bs.srcAlphaBlendFactor = blend_factor(r[0x344 / 4]);
    bs.dstColorBlendFactor = bs.dstAlphaBlendFactor = blend_factor(r[0x348 / 4]);
    if (!dc_same(DC_BS, &bs, sizeof bs))
        dkCmdBufBindBlendStates(s_cb, 0, &bs, 1);
    byte_f4(r[0x34C / 4], c);
    if (!dc_same(DC_BC, c, sizeof c))
        dkCmdBufSetBlendConst(s_cb, c[0], c[1], c[2], c[3]);

    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = has_depth && r[0x30C / 4];
    ds.depthWriteEnable = has_depth && r[0x35C / 4];
    ds.depthCompareOp = cmp_op(r[0x354 / 4], 0x203);
    stest = has_depth && r[0x32C / 4];
    ds.stencilTestEnable = stest;
    ds.stencilFrontFailOp = ds.stencilBackFailOp = stencil_op(stest ? r[0x370 / 4] : 0);
    ds.stencilFrontDepthFailOp = ds.stencilBackDepthFailOp = stencil_op(stest ? r[0x374 / 4] : 0);
    ds.stencilFrontPassOp = ds.stencilBackPassOp = stencil_op(stest ? r[0x378 / 4] : 0);
    ds.stencilFrontCompareOp = ds.stencilBackCompareOp = cmp_op(stest ? r[0x364 / 4] : 0, 0x207);
    if (!dc_same(DC_DS, &ds, sizeof ds))
        dkCmdBufBindDepthStencilState(s_cb, &ds);
    st[0] = stest ? r[0x360 / 4] & 0xFF : 0;
    st[1] = stest ? r[0x368 / 4] & 0xFF : 0;
    st[2] = stest ? r[0x36C / 4] & 0xFF : 0;
    if (!dc_same(DC_ST, st, sizeof st))
        dkCmdBufSetStencil(s_cb, DkFace_FrontAndBack, (uint8_t)st[0], (uint8_t)st[1], (uint8_t)st[2]);

    /* SET_POLY_OFFSET_FILL_ENABLE: a Z16 surface's step is 256 of our Z24's */
    if (has_depth && r[0x338 / 4]) {
        memcpy(&slope, &r[0x384 / 4], 4);
        memcpy(&bias, &r[0x388 / 4], 4);
        if (((r[0x208 / 4] >> 4) & 0xF) == 1)
            bias *= 256.0f;
        if (!isfinite(bias)) bias = 0.0f;
        if (!isfinite(slope)) slope = 0.0f;
    }
    db[0] = bias;
    db[1] = slope;
    if (!dc_same(DC_DB, db, sizeof db))
        dkCmdBufSetDepthBias(s_cb, bias, 0.0f, slope);
}

/* nv2a_vk set_surface_scissor (SET_SURFACE_CLIP_HORIZONTAL/VERTICAL). */
static void surface_scissor(const uint32_t *r, const DkSurf *s)
{
    uint32_t x0 = (r[0x200 / 4] & 0xFFFF) * s->aa_sx, x1 = x0 + (r[0x200 / 4] >> 16) * s->aa_sx;
    uint32_t y0 = (r[0x204 / 4] & 0xFFFF) * s->aa_sy, y1 = y0 + (r[0x204 / 4] >> 16) * s->aa_sy;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    if (x1 > x0 && y1 > y0)
        scissor_of(s, x0, y0, x1, y1);
    else
        scissor_of(s, 0, 0, s->w, s->h);
}

/* ── Vertices (nv2a_vk upload_vertices) ──────────────────────────────── */

typedef struct { const uint8_t *lo, *hi; uint32_t at; } VRun;

static uint32_t elem_bytes(uint32_t type, uint32_t size)
{
    switch (type) {
    case 0: return 4;
    case 2: return 4 * size;
    case 4: return size;
    case 6: return 4;
    default: return 2 * size;
    }
}

static uint32_t vertex_runs(const Nv2aRawBatch *b, uint16_t direct, VRun *run, int *of_run)
{
    uint32_t nv = b->vertex_count, nrun = 0, a, i;
    for (a = 0; a < NV2A_RAW_ATTRS; a++) {
        const uint8_t *lo, *hi;
        if (!(direct & (1u << a)))
            continue;
        lo = (const uint8_t *)((uintptr_t)b->direct[a].ptr & ~(uintptr_t)3);
        hi = b->direct[a].ptr + (size_t)(nv - 1) * b->direct[a].stride
           + elem_bytes(b->direct[a].type, b->direct[a].size);
        for (i = 0; i < nrun; i++)
            if (lo <= run[i].hi && run[i].lo <= hi)
                break;
        if (i == nrun) {
            run[nrun].lo = lo;
            run[nrun].hi = hi;
            nrun++;
        } else {
            if (lo < run[i].lo) run[i].lo = lo;
            if (hi > run[i].hi) run[i].hi = hi;
        }
        of_run[a] = (int)i;
    }
    for (i = 0; i + 1 < nrun; ) {
        uint32_t j;
        for (j = i + 1; j < nrun; j++)
            if (run[j].lo <= run[i].hi && run[i].lo <= run[j].hi)
                break;
        if (j == nrun) { i++; continue; }
        if (run[j].lo < run[i].lo) run[i].lo = run[j].lo;
        if (run[j].hi > run[i].hi) run[i].hi = run[j].hi;
        for (a = 0; a < NV2A_RAW_ATTRS; a++) {
            if (!(direct & (1u << a)))
                continue;
            if (of_run[a] == (int)j) of_run[a] = (int)i;
            else if (of_run[a] == (int)(nrun - 1)) of_run[a] = (int)j;
        }
        run[j] = run[nrun - 1];
        nrun--;
    }
    return nrun;
}

/* nv2a_vk vertex_format, as a deko3d attribute; 0 when fetched as converted float4. */
static int vertex_format(uint32_t type, uint32_t size, DkVtxAttribState *o)
{
    static const DkVtxAttribSize s32[5] = { 0, DkVtxAttribSize_1x32, DkVtxAttribSize_2x32,
                                            DkVtxAttribSize_3x32, DkVtxAttribSize_4x32 };
    static const DkVtxAttribSize s16[5] = { 0, DkVtxAttribSize_1x16, DkVtxAttribSize_2x16,
                                            DkVtxAttribSize_3x16, DkVtxAttribSize_4x16 };
    static const DkVtxAttribSize s8[5] = { 0, DkVtxAttribSize_1x8, DkVtxAttribSize_2x8,
                                           DkVtxAttribSize_3x8, DkVtxAttribSize_4x8 };
    if (size < 1 || size > 4)
        return 0;
    switch (type) {
    case 0: o->size = DkVtxAttribSize_4x8; o->type = DkVtxAttribType_Unorm; o->isBgra = 1; return 1;
    case 1: o->size = s16[size]; o->type = DkVtxAttribType_Snorm; return 1;
    case 2: o->size = s32[size]; o->type = DkVtxAttribType_Float; return 1;
    case 4: o->size = s8[size]; o->type = DkVtxAttribType_Unorm; return 1;
    case 5: o->size = s16[size]; o->type = DkVtxAttribType_Sscaled; return 1;
    case 6: if (size != 1) return 0;                        /* CMP: unpacked by the shader */
            o->size = DkVtxAttribSize_1x32; o->type = DkVtxAttribType_Uint; return 1;
    default: return 0;
    }
}

static void attr_to_float4(const Nv2aRawBatch *b, uint32_t a, uint32_t v, float out[4])
{
    const uint8_t *p = b->direct[a].ptr + (size_t)v * b->direct[a].stride;
    uint32_t size = b->direct[a].size, c;
    out[0] = out[1] = out[2] = 0.0f;
    out[3] = 1.0f;
    switch (b->direct[a].type) {
    case 0:
        out[0] = p[2] / 255.0f; out[1] = p[1] / 255.0f; out[2] = p[0] / 255.0f; out[3] = p[3] / 255.0f;
        break;
    case 1:
        for (c = 0; c < size && c < 4; c++) {
            int16_t s; memcpy(&s, p + 2 * c, 2);
            out[c] = s / 32767.0f < -1.0f ? -1.0f : s / 32767.0f;
        }
        break;
    case 2:
        for (c = 0; c < size && c < 4; c++) memcpy(&out[c], p + 4 * c, 4);
        break;
    case 4:
        for (c = 0; c < size && c < 4; c++) out[c] = p[c] / 255.0f;
        break;
    case 6: {
        int32_t x;
        memcpy(&x, p, 4);
        out[0] = (float)((int32_t)((uint32_t)x << 21) >> 21) / 1023.0f;
        out[1] = (float)((int32_t)((uint32_t)x << 10) >> 21) / 1023.0f;
        out[2] = (float)(x >> 22) / 511.0f;
        break;
    }
    default:
        for (c = 0; c < size && c < 4; c++) { int16_t s; memcpy(&s, p + 2 * c, 2); out[c] = (float)s; }
        break;
    }
}

/* Stored attributes as they are, the rest as float4, absent ones from
 * attr_const at stride 0; one vertex buffer per attribute. */
static DkGpuAddr s_dl_vg;               /* draw log: last vertex upload, index offset */
static uint32_t s_dl_ib;
static int s_drawlog = -1;              /* CLX_DK_DRAWLOG set (not "0"), read at the first draw */

static void upload_vertices(const Nv2aRawBatch *b)
{
    VRun run[NV2A_RAW_ATTRS];
    int of_run[NV2A_RAW_ATTRS];
    uint32_t slot[NV2A_RAW_ATTRS], np = 0, nrun, a, i, v, nv = b->vertex_count;
    uint32_t bytes = 0, pack_at, const_at, at;
    uint16_t direct = 0, conv, cdirect = 0;
    DkVtxAttribState va[NV2A_RAW_ATTRS];
    DkVtxBufferState vs[NV2A_RAW_ATTRS];
    DkBufExtents vb[NV2A_RAW_ATTRS];
    DkGpuAddr g;
    uint8_t *dst;

    memset(va, 0, sizeof va);
    for (a = 0; a < NV2A_RAW_ATTRS; a++) {
        if (!(b->attr_direct & (1u << a)))
            continue;
        if (!(b->direct[a].type == 6 && b->xform != 2) &&
            vertex_format(b->direct[a].type, b->direct[a].size, &va[a]))
            direct |= (uint16_t)(1u << a);
        else
            cdirect |= (uint16_t)(1u << a);
    }
    conv = b->attr_present & (uint16_t)~direct;
    nrun = vertex_runs(b, direct, run, of_run);
    for (i = 0; i < nrun; i++) {
        run[i].at = bytes;
        bytes += ((uint32_t)(run[i].hi - run[i].lo) + 15) & ~15u;
    }
    for (a = 0; a < NV2A_RAW_ATTRS; a++)
        if (conv & (1u << a))
            slot[np++] = a;
    pack_at = bytes;
    bytes += nv * np * 16;
    at = ring_alloc(bytes, 16);
    dst = F->cpu + at;
    g = F->gpu + at;
    for (i = 0; i < nrun; i++)
        memcpy(dst + run[i].at, run[i].lo, (size_t)(run[i].hi - run[i].lo));
    if (np) {
        float *out = (float *)(dst + pack_at);
        for (v = 0; v < nv; v++)
            for (i = 0; i < np; i++) {
                float *o = out + ((size_t)v * np + i) * 4;
                if (cdirect & (1u << slot[i]))
                    attr_to_float4(b, slot[i], v, o);
                else
                    memcpy(o, b->attrs + ((size_t)v * NV2A_RAW_ATTRS + slot[i]) * 4, 16);
            }
    }
    /* The absent attributes' constants: the block of the last draw while
     * they are the same, so those vertex buffers stay bound. */
    if (!s_vc_at || memcmp(s_vc_last, b->attr_const, sizeof s_vc_last)) {
        const_at = ring_alloc(sizeof s_vc_last, 16);
        memcpy(F->cpu + const_at, b->attr_const, sizeof s_vc_last);
        memcpy(s_vc_last, b->attr_const, sizeof s_vc_last);
        s_vc_at = F->gpu + const_at;
    }
    s_dl_vg = g;

    for (a = 0; a < NV2A_RAW_ATTRS; a++) {
        va[a].bufferId = a;
        vs[a].divisor = 0;
        if (direct & (1u << a)) {
            const VRun *rn = &run[of_run[a]];
            uint32_t o = rn->at + (uint32_t)(b->direct[a].ptr - rn->lo);
            vs[a].stride = b->direct[a].stride;
            vb[a].addr = g + o;
            vb[a].size = (uint32_t)(rn->hi - b->direct[a].ptr);
        } else if (conv & (1u << a)) {
            for (i = 0; i < np && slot[i] != a; i++) { }
            va[a].size = DkVtxAttribSize_4x32;
            va[a].type = DkVtxAttribType_Float;
            va[a].isBgra = 0;
            vs[a].stride = np * 16;
            vb[a].addr = g + pack_at + i * 16;
            vb[a].size = nv * np * 16 - i * 16;
        } else {
            va[a].size = DkVtxAttribSize_4x32;
            va[a].type = DkVtxAttribType_Float;
            va[a].isBgra = 0;
            vs[a].stride = 0;
            vb[a].addr = s_vc_at + a * 16;
            vb[a].size = 16;
        }
    }
    if (!dc_same(DC_VA, va, sizeof va))
        dkCmdBufBindVtxAttribState(s_cb, va, NV2A_RAW_ATTRS);
    if (!dc_same(DC_VS, vs, sizeof vs))
        dkCmdBufBindVtxBufferState(s_cb, vs, NV2A_RAW_ATTRS);
    /* one buffer per call: 6 command words each, no header to share */
    for (a = 0; a < NV2A_RAW_ATTRS; a++)
        if (!s_vb_ok || vb[a].addr != s_vb_last[a].addr || vb[a].size != s_vb_last[a].size) {
            dkCmdBufBindVtxBuffers(s_cb, a, &vb[a], 1);
            s_vb_last[a] = vb[a];
        }
    s_vb_ok = 1;
}

/* std140 blocks (gl_vsh.c / gl_psh.c, Vulkan dialect), as nv2a_vk's. */
typedef struct {
    float surf[4];
    float m[16];
    float vpoff[4];
    float aa[2];
    int32_t xform;
    float snap_y;
} VsBlock;

typedef struct {
    float tscale[4][4];
    float c0[8][4], c1[8][4];
    float fc0[4], fc1[4];
    float fog[4];
    int32_t afunc;
    float aref;
    float pad[2];
    float fogp[4];
} FsBlock;

#define VK_CONST_SIZE (192 * 16)        /* VsC: the 192 transform constants */

static uint32_t ubo_put(const void *p, uint32_t size)
{
    uint32_t at = ring_alloc(size, DK_UNIFORM_BUF_ALIGNMENT);
    memcpy(F->cpu + at, p, size);
    return at;
}

/* Uniform block k (0 VsU, 1 VsC, 2 FsU): upload and bind it unless the
 * same bytes are bound already in this list. */
static void ubo_bind(int k, DkStage st, uint32_t id, const void *p, uint32_t size)
{
    DkBufExtents ub;
    if (s_ubo_ok[k] && !memcmp(s_ubo_last[k], p, size))
        return;
    ub.addr = F->gpu + ubo_put(p, size);
    ub.size = size;
    dkCmdBufBindUniformBuffers(s_cb, st, id, &ub, 1);
    memcpy(s_ubo_last[k], p, size);
    s_ubo_ok[k] = 1;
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

    /* nv2a_vk's dummies: transparent black 1x1, a 2D image and a cube */
    if (!img_make(&s_dummy, DkImageType_2D, DkImageFormat_BGRA8_Unorm, 0, 1, 1, 1, 1) ||
        !img_make(&s_dummy_cube, DkImageType_Cubemap, DkImageFormat_BGRA8_Unorm, 0, 1, 1, 6, 1))
        return 0;

    F = &s_fr[0];
    s_cb = F->cb;
    frame_reset(F);
    list_start();
    {
        uint32_t off = ring_alloc(16, 256), f;
        memset(F->cpu + off, 0, 16);
        tex_copy(&s_dummy, 1, 1, off, 0, 0);
        for (f = 0; f < 6; f++)
            tex_copy(&s_dummy_cube, 1, 1, off, f, 0);
    }
    return 1;
}

/* ── Back end ────────────────────────────────────────────────────────── */

/* NV097 SET_BEGIN_END op -> deko3d primitive. Line loops and quads are
 * rewritten as nv2a_vk does (prim_indices): strip + first index, triangles. */
static const DkPrimitive s_prims[11] = {
    DkPrimitive_Points, DkPrimitive_Points, DkPrimitive_Lines, DkPrimitive_LineStrip,
    DkPrimitive_LineStrip, DkPrimitive_Triangles, DkPrimitive_TriangleStrip,
    DkPrimitive_TriangleFan, DkPrimitive_Triangles,
    DkPrimitive_TriangleStrip,          /* quad strip: as nv2a_vk */
    DkPrimitive_TriangleFan,            /* polygon: as nv2a_vk */
};

/* nv2a_vk vk_draw_raw, one draw at a time (no instancing, no caches). */
static void dk_draw_raw(const Nv2aRawBatch *b)
{
    const uint32_t *r = b->regs;
    const DkProg *p;
    const DkShader *sh[2];
    DkSurf *s, *sampled[4];
    DkDepth *d;
    uint32_t img[4], smp[4], i, a, n = b->index_count, nout, need;
    float tscale[4][2];
    DkResHandle th[4];
    VsBlock vb;
    FsBlock fb;

    if (!ready())
        return;
    s_regs = r;
    s_batch = b;
    s_draws++;
    if (b->prim < 1 || b->prim > 10 || !n || !b->vertex_count || !b->indices)
        return;
    nout = b->prim == 8 ? n / 4 * 6 : b->prim == 3 ? n + 1 : n;
    if (!nout)
        return;
    room(0);
    s = target(&b->surface, b->zeta_va, &d);
    if (!s)
        return;
    s_drew_any = 1;
    p = prog_for(b);
    /* Eden crash hunt: one line per draw, flips 100..140 only, flushed at once;
     * off unless CLX_DK_DRAWLOG is set. */
    if (s_drawlog < 0) {
        const char *e = getenv("CLX_DK_DRAWLOG");
        s_drawlog = e && *e && *e != '0';
    }
    if (s_drawlog && s_flips >= 100 && s_flips <= 140) {
        LOGE("draw %u flip %u: prim %u idx %u->%u vtx %u prog %d vs %016llx fs %016llx%s attr %04x direct %04x xform %u\n",
             s_draws, s_flips, b->prim, n, nout, b->vertex_count, (int)(p - s_prog),
             (unsigned long long)p->vh, (unsigned long long)p->fh,
             p->vs && p->fs ? "" : " NO-DKSH", b->attr_present, b->attr_direct, b->xform);
        fflush(stderr);
    }
    if (!p->vs || !p->fs) {
        s_skipped++;                    /* K4: no DKSH, no draw; the frame goes on */
        return;
    }

    /* Textures first: their uploads go before the draw in the list. */
    for (i = 0; i < 4; i++)
        bind_stage(r, (int)i, tscale[i], &img[i], &smp[i], &sampled[i]);
    for (i = 0; i < 4; i++)
        if (sampled[i] && sampled[i] == s)
            img[i] = self_snapshot(s);

    /* Everything this draw puts in the ring, reserved now (nv2a_vk's sum,
     * plus the uniform alignment): a flush later in the draw would reuse
     * the ring under it. */
    need = 2 * 4096 + sizeof(VsBlock) + sizeof(FsBlock) + VK_CONST_SIZE + nout * 4
         + NV2A_RAW_ATTRS * 16 + 16 * 16 + 3 * DK_UNIFORM_BUF_ALIGNMENT;
    for (a = 0; a < NV2A_RAW_ATTRS; a++)
        if (b->attr_present & (1u << a)) {
            uint32_t st = (b->attr_direct & (1u << a)) ? b->direct[a].stride : 0;
            need += b->vertex_count * (st > 16 ? st : 16) + 16;
        }
    if (need > DK_DATA_BYTES - 4096)
        return;
    room(need);

    /* Copies and 2D blits (uploads, mips, the snapshot) before any sampling;
     * a surface rendered since the last barrier before it is sampled. */
    if (s_copy_pending) {
        bar(DkBarrier_Full, DkInvalidateFlags_Image);
    } else {
        for (i = 0; i < 4; i++)
            if (sampled[i] && sampled[i] != s && sampled[i]->dirty) {
                bar(DkBarrier_Fragments, DkInvalidateFlags_Image);
                break;
            }
    }
    if (s_desc_new) {
        dkCmdBufBarrier(s_cb, DkBarrier_None, DkInvalidateFlags_Descriptors);
        s_desc_new = 0;
    }
    rt_bind(s, d);
    s->dirty = 1;
    s->gen++;
    /* a draw with Z write and stencil test off leaves depth_as_color's
     * packed copy valid (no repack of the whole screen per such draw) */
    if (d && (r[0x35C / 4] || r[0x32C / 4]))
        d->gen++;
    for (i = 0; i < 4; i++)
        if (sampled[i] && sampled[i] != s)
            sampled[i]->sampled = 1;

    sh[0] = p->vs;
    sh[1] = p->fs;
    if (!dc_same(DC_SH, sh, sizeof sh))   /* a DkShader stays in s_sh for good: same pointer, same code */
        dkCmdBufBindShaders(s_cb, DkStageFlag_GraphicsMask, sh, 2);
    apply_state(r, d != NULL);
    surface_scissor(r, s);

    memset(&vb, 0, sizeof vb);
    vb.surf[0] = 2.0f / (float)s->w;
    vb.surf[1] = 2.0f / (float)s->h;
    vb.surf[2] = 1.0f / (float)zmax_of(r);
    vb.surf[3] = 0.5f - 0.5f * (float)s->w / (float)s->pw;      /* nv2a_vk, see nv2a_snap */
    vb.snap_y = 0.0f;
    memcpy(vb.m, b->composite, sizeof vb.m);
    memcpy(vb.vpoff, b->vp_offset, sizeof vb.vpoff);
    vb.aa[0] = b->aa_sx > 0 ? b->aa_sx : 1.0f;
    vb.aa[1] = b->aa_sy > 0 ? b->aa_sy : 1.0f;
    vb.xform = b->xform == 1 ? 1 : 0;
    ubo_bind(0, DkStage_Vertex, 0, &vb, sizeof vb);
    ubo_bind(1, DkStage_Vertex, 1, b->vp_consts, VK_CONST_SIZE);

    memset(&fb, 0, sizeof fb);
    for (i = 0; i < 4; i++) {
        fb.tscale[i][0] = tscale[i][0];
        fb.tscale[i][1] = tscale[i][1];
    }
    for (i = 0; i < 8; i++) {
        byte_f4(r[0xA60 / 4 + i], fb.c0[i]);
        byte_f4(r[0xA80 / 4 + i], fb.c1[i]);
    }
    byte_f4(r[0x1E20 / 4], fb.fc0);
    byte_f4(r[0x1E24 / 4], fb.fc1);
    for (i = 0; i < 4; i++)
        fb.fog[i] = (float)((r[0x2A8 / 4] >> (8 * i)) & 0xFF) / 255.0f;
    fb.afunc = r[0x300 / 4] ? (int32_t)r[0x33C / 4] : 0x207;
    fb.aref = (float)(r[0x340 / 4] & 0xFF);
    /* fogp stays 0: nv2a_vk fills it after its upload, so its GPU sees 0 too */
    ubo_bind(2, DkStage_Fragment, 0, &fb, sizeof fb);

    for (i = 0; i < 4; i++)
        th[i] = dkMakeTextureHandle(img[i], smp[i]);
    if (!dc_same(DC_TEX, th, sizeof th))
        dkCmdBufBindTextures(s_cb, DkStage_Fragment, 0, th, 4);

    upload_vertices(b);
    {
        /* ponytail: always 32-bit indices (nv2a_vk: 16-bit up to 65536 vertices) */
        uint32_t at = ring_alloc(nout * 4, 4), *o = (uint32_t *)(F->cpu + at);
        if (b->prim == 8) {
            for (i = 0; i + 3 < n; i += 4) {
                const uint32_t *q = b->indices + i;
                *o++ = q[0]; *o++ = q[1]; *o++ = q[2];
                *o++ = q[0]; *o++ = q[2]; *o++ = q[3];
            }
        } else {
            memcpy(o, b->indices, (size_t)n * 4);
            if (b->prim == 3)
                o[n] = b->indices[0];
        }
        s_dl_ib = at;
        dkCmdBufBindIdxBuffer(s_cb, DkIdxFormat_Uint32, F->gpu + at);
    }
    dkCmdBufDrawIndexed(s_cb, s_prims[b->prim], nout, 1, 0, 0, 0);
    if (s_drawlog && s_flips >= 100 && s_flips <= 140) {
        LOGE("  recorded: ring used %u KB, vbuf gpu %llx, ibuf gpu %llx\n", F->used >> 10,
             (unsigned long long)s_dl_vg, (unsigned long long)(F->gpu + s_dl_ib));
        fflush(stderr);
    }
    s_ready_draws++;
    if (!s_prim_runs[b->prim]++ && (b->prim == 3 || b->prim >= 8))
        LOGE("first run of NV2A prim %u (%u idx -> %u) at flip %u\n", b->prim, n, nout, s_flips);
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
    scissor_of(s, x0, y0, x1, y1);              /* deko3d clears honour the scissor */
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
    if (d && (flags & 3))
        d->gen++;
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
        u64 t = armGetSystemTick();
        if (dkFenceWait(&F->fence, 2000000000ll) != DkResult_Success)
            LOGE("frame fence: GPU 2 s late\n");
        s_ft.fence += armTicksToNs(armGetSystemTick() - t);
        F->pending = 0;
    }
    frame_reset(F);
    list_start();
    rt_forget();
}

/* The port's overlay (platform/overlay.h), as nv2a_vk's ovl_view: its image,
 * uploaded through the frame ring when it changed. NULL when hidden. Called
 * before the present list (room() may flush). */
static DkImg *ovl_img(void)
{
    static DkImg im;
    static unsigned gen;
    static uint8_t *px;
    static int failed;
    uint32_t off;
    int st;

    if (failed || (!px && !(px = (uint8_t *)malloc(OVL_W * OVL_H * 4))))
        return NULL;
    st = ovl_take(&gen, px);
    if (!st)
        return NULL;
    if (!im.mem) {
        if (!img_make(&im, DkImageType_2D, DkImageFormat_RGBA8_Unorm, DkImageFlags_Usage2DEngine,
                      OVL_W, OVL_H, 1, 1)) {
            failed = 1;
            return NULL;
        }
        st = 2;
    }
    if (st == 2) {
        room(OVL_W * OVL_H * 4);
        off = ring_alloc(OVL_W * OVL_H * 4, 256);
        memcpy(F->cpu + off, px, OVL_W * OVL_H * 4);
        tex_copy(&im, OVL_W, OVL_H, off, 0, 0);
    }
    return &im;
}

/* RECOMP_FPS_OSD / ovl_fps_osd, as nv2a_vk's osd_fps: presented frames per
 * second as seven-segment digits top-left (scissored clears of the bound
 * swapchain image), "[fps1] N" in the log every second, and RECOMP_OSD_TAG's
 * digits small in grey under them. */
static void osd_rect(int x, int y, int w, int h, float r, float g, float b)
{
    y = DK_SC_H - (y + h);              /* y up from the bottom, as nv2a_vk */
    if (x < 0 || y < 0 || w <= 0 || h <= 0)
        return;
    set_scissor((uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
    dkCmdBufClearColorFloat(s_cb, 0, DkColorMask_RGBA, r, g, b, 1.0f);
}

static void osd_digits(const char *str, int x0, int top, int u, float r, float g, float b)
{
    static const unsigned char seg[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66,
                                           0x6D, 0x7D, 0x07, 0x7F, 0x6F };
    int dw = 4 * u, dh = 7 * u, i = 0;
    for (; *str; str++) {
        unsigned m;
        int x;
        if (*str < '0' || *str > '9')
            continue;
        m = seg[*str - '0'];
        x = x0 + i++ * (dw + 2 * u);
        if (m & 0x01) osd_rect(x, top - u, dw, u, r, g, b);                  /* a */
        if (m & 0x02) osd_rect(x + dw - u, top - dh / 2, u, dh / 2, r, g, b); /* b */
        if (m & 0x04) osd_rect(x + dw - u, top - dh, u, dh / 2 + 1, r, g, b); /* c */
        if (m & 0x08) osd_rect(x, top - dh, dw, u, r, g, b);                  /* d */
        if (m & 0x10) osd_rect(x, top - dh, u, dh / 2 + 1, r, g, b);          /* e */
        if (m & 0x20) osd_rect(x, top - dh / 2, u, dh / 2, r, g, b);          /* f */
        if (m & 0x40) osd_rect(x, top - dh / 2 - u / 2, dw, u, r, g, b);      /* g */
    }
}

static int digits_in(const char *s)
{
    int n = 0;
    for (; *s; s++)
        n += *s >= '0' && *s <= '9';
    return n;
}

/* A digit block's black background: n digits of size u, top edge `top`. */
static void osd_back(int n, int x0, int top, int u)
{
    osd_rect(x0 - u, top - 8 * u, n * 6 * u + u, 9 * u, 0, 0, 0);
}

static void osd_fps(void)
{
    static int on = -1;
    static unsigned shown, frames;
    static u64 t0;
    static const char *tag;
    u64 now = armGetSystemTick(), ns;
    int H = DK_SC_H, u = H / 180 > 2 ? H / 180 : 2, ut = u / 2 > 1 ? u / 2 : 1;
    char buf[12];

    if (on < 0) {
        const char *e = getenv("RECOMP_FPS_OSD");
        on = e && *e == '1';
        if (ovl_fps_osd < 0)
            ovl_fps_osd = on;
        tag = getenv("RECOMP_OSD_TAG");
        if (tag && !digits_in(tag))
            tag = NULL;
        t0 = now;
    }
    if (!ovl_fps_osd)
        return;
    frames++;
    ns = armTicksToNs(now - t0);
    if (ns >= 1000000000ull) {
        shown = (unsigned)(frames * 1e9 / (double)ns + 0.5);
        fprintf(stderr, "[fps1] %u\n", shown);
        frames = 0;
        t0 = now;
    }
    snprintf(buf, sizeof buf, "%u", shown);
    osd_back(digits_in(buf), 3 * u, H - 3 * u, u);
    if (tag)
        osd_back(digits_in(tag), 3 * u, H - 13 * u, ut);
    osd_digits(buf, 3 * u, H - 3 * u, u, 1.0f, 1.0f, 0.0f);
    if (tag)
        osd_digits(tag, 3 * u, H - 13 * u, ut, 0.6f, 0.6f, 0.6f);
}

/* nv2a_vk present_fxaa: the presented surface drawn into the picture
 * rectangle with FXAA 3.11 (nv2a_vk's s_pp texts byte for byte, so the same
 * DKSH: 9c8cc4e85c7187d3.vert + 269cc75caf0c35e8.frag from k1.py). The
 * overlay stays the 2D blend blit (rcp.z = 0). 0 = not drawn: FXAA off
 * (RECOMP_VK_FXAA=0 or the menu) or no DKSH; the caller blits. */
extern volatile int nv2a_vk_fxaa;

static int present_fxaa(const DkSurf *s, int dx, int dy, int dw, int dh)
{
    static const char fsrc[] =
        "#version 450\n"
        "layout(set = 0, binding = 0) uniform sampler2D src;\n"
        "layout(set = 0, binding = 1) uniform sampler2D ovl;\n"
        "layout(push_constant) uniform P { vec4 rect; vec4 rcp; } pc;\n"
        "layout(location = 0) out vec4 o;\n"
        "float L(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
        "float Lat(vec2 uv) { return L(textureLod(src, uv, 0.0).rgb); }\n"
        "#define LO(x, y) L(textureLodOffset(src, uv, 0.0, ivec2(x, y)).rgb)\n"
        "const float Q[8] = float[](1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 4.0, 8.0);\n"
        "vec4 fx() {\n"
        "    vec2 uv = (gl_FragCoord.xy - pc.rect.xy) / pc.rect.zw;\n"
        "    vec2 r = pc.rcp.xy;\n"
        "    vec4 cM = textureLod(src, uv, 0.0);\n"
        "    float lM = L(cM.rgb), lD = LO(0, 1), lU = LO(0, -1), lL = LO(-1, 0), lR = LO(1, 0);\n"
        "    float mx = max(lM, max(max(lD, lU), max(lL, lR)));\n"
        "    float mn = min(lM, min(min(lD, lU), min(lL, lR)));\n"
        "    float range = mx - mn;\n"
        "    if (range < max(0.0312, mx * 0.125)) return vec4(cM.rgb, 1.0);\n"
        "    float lDL = LO(-1, 1), lUR = LO(1, -1), lUL = LO(-1, -1), lDR = LO(1, 1);\n"
        "    float lDU = lD + lU, lLR = lL + lR;\n"
        "    float lLc = lDL + lUL, lDc = lDL + lDR, lRc = lDR + lUR, lUc = lUR + lUL;\n"
        "    float eH = abs(-2.0 * lL + lLc) + abs(-2.0 * lM + lDU) * 2.0 + abs(-2.0 * lR + lRc);\n"
        "    float eV = abs(-2.0 * lU + lUc) + abs(-2.0 * lM + lLR) * 2.0 + abs(-2.0 * lD + lDc);\n"
        "    bool hor = eH >= eV;\n"
        "    float l1 = hor ? lU : lL, l2 = hor ? lD : lR;\n"
        "    float g1 = l1 - lM, g2 = l2 - lM;\n"
        "    bool steep1 = abs(g1) >= abs(g2);\n"
        "    float gs = 0.25 * max(abs(g1), abs(g2));\n"
        "    float step = hor ? r.y : r.x, avg;\n"
        "    if (steep1) { step = -step; avg = 0.5 * (l1 + lM); } else avg = 0.5 * (l2 + lM);\n"
        "    vec2 cur = uv;\n"
        "    if (hor) cur.y += step * 0.5; else cur.x += step * 0.5;\n"
        "    vec2 off = hor ? vec2(r.x, 0.0) : vec2(0.0, r.y);\n"
        "    vec2 uv1 = cur - off, uv2 = cur + off;\n"
        "    float e1 = Lat(uv1) - avg, e2 = Lat(uv2) - avg;\n"
        "    bool r1 = abs(e1) >= gs, r2 = abs(e2) >= gs;\n"
        "    if (!r1) uv1 -= off;\n"
        "    if (!r2) uv2 += off;\n"
        "    for (int i = 2; i < 8 && !(r1 && r2); i++) {\n"
        "        if (!r1) e1 = Lat(uv1) - avg;\n"
        "        if (!r2) e2 = Lat(uv2) - avg;\n"
        "        r1 = abs(e1) >= gs; r2 = abs(e2) >= gs;\n"
        "        if (!r1) uv1 -= off * Q[i];\n"
        "        if (!r2) uv2 += off * Q[i];\n"
        "    }\n"
        "    float d1 = hor ? uv.x - uv1.x : uv.y - uv1.y;\n"
        "    float d2 = hor ? uv2.x - uv.x : uv2.y - uv.y;\n"
        "    bool dir1 = d1 < d2;\n"
        "    float px = -min(d1, d2) / (d1 + d2) + 0.5;\n"
        "    bool ok = ((dir1 ? e1 : e2) < 0.0) != (lM < avg);\n"
        "    float fin = ok ? px : 0.0;\n"
        "    float la = (1.0 / 12.0) * (2.0 * (lDU + lLR) + lLc + lRc);\n"
        "    float s1 = clamp(abs(la - lM) / range, 0.0, 1.0);\n"
        "    float s2 = (-2.0 * s1 + 3.0) * s1 * s1;\n"
        "    fin = max(fin, s2 * s2 * 0.75);\n"
        "    if (hor) uv.y += fin * step; else uv.x += fin * step;\n"
        "    return vec4(textureLod(src, uv, 0.0).rgb, 1.0);\n"
        "}\n"
        "void main() {\n"
        "    vec2 uv = (gl_FragCoord.xy - pc.rect.xy) / pc.rect.zw;\n"
        "    vec4 c = pc.rcp.w > 0.5 ? fx() : vec4(textureLod(src, uv, 0.0).rgb, 1.0);\n"
        "    if (pc.rcp.z > 0.5) { vec4 v = textureLod(ovl, uv, 0.0); c.rgb = mix(c.rgb, v.rgb, v.a); }\n"
        "    o = c;\n"
        "}\n";
    static const DkShader *sh[2];
    static int env = -1;
    DkViewport vp = { (float)dx, (float)dy, (float)dw, (float)dh, 0.0f, 1.0f };
    DkResHandle th[2];
    DkBufExtents u;
    float pc[8];

    if (env < 0) {
        const char *e = getenv("RECOMP_VK_FXAA");
        env = !(e && *e == '0');
        sh[0] = shader_for(s_tri_vsrc, 0);
        sh[1] = shader_for(fsrc, 4);
        LOGE("present: %s\n", !env ? "linear blit (RECOMP_VK_FXAA=0)" : sh[0] && sh[1]
             ? "FXAA pass" : "linear blit (no DKSH for the FXAA shaders, see missing/)");
    }
    if (!env || !nv2a_vk_fxaa || !sh[0] || !sh[1])
        return 0;
    th[0] = dkMakeTextureHandle(s->im.slot, sampler_get(0x303));    /* clamp to edge, linear */
    th[1] = dkMakeTextureHandle(s_dummy.slot, sampler_get(0x303));
    if (s_desc_new) {
        dkCmdBufBarrier(s_cb, DkBarrier_None, DkInvalidateFlags_Descriptors);
        s_desc_new = 0;
    }
    pass_state(sh);
    dkCmdBufSetViewports(s_cb, 0, &vp, 1);
    set_scissor((uint32_t)dx, (uint32_t)dy, (uint32_t)dw, (uint32_t)dh);
    dkCmdBufBindTextures(s_cb, DkStage_Fragment, 0, th, 2);
    pc[0] = (float)dx; pc[1] = (float)dy; pc[2] = (float)dw; pc[3] = (float)dh;
    pc[4] = 1.0f / (float)s->pw; pc[5] = 1.0f / (float)s->ph;
    pc[6] = 0.0f;                       /* overlay: the blit after this */
    pc[7] = 1.0f;                       /* FXAA */
    u.addr = F->gpu + ubo_put(pc, sizeof pc);   /* the push constant: std140 UBO 15 (k1.py) */
    u.size = sizeof pc;
    dkCmdBufBindUniformBuffers(s_cb, DkStage_Fragment, 15, &u, 1);
    dkCmdBufDraw(s_cb, DkPrimitive_Triangles, 3, 1, 0, 0);
    return 1;
}

/* nv2a_vk vk_flip: the presented surface (g_nv2a_present_va, else the last
 * drawn), letterboxed at its logical aspect, linear blit, black around; the
 * overlay alpha-blended over the picture, the FPS digits on top. */
static int s_overlay_flip;
static u64 s_guest_flip_tick;

/* A new scale or aspect: drop the surfaces, the next draws make them again.
 * ponytail: their pixels are lost for a frame (nv2a_vk copies them over);
 * this runs only on a menu change or docking. */
static void rescale_surfaces(void)
{
    int i;
    for (i = 0; i < DK_MAX_SURF; i++)
        if (s_surf[i].im.mem) {
            img_free(&s_surf[i].im);
            memset(&s_surf[i], 0, sizeof s_surf[i]);
        }
    for (i = 0; i < DK_MAX_DEPTH; i++)
        if (s_depth[i].im.mem) {
            img_free(&s_depth[i].im);
            memset(&s_depth[i], 0, sizeof s_depth[i]);
        }
    for (i = 0; i < DK_MAX_CUBE; i++)
        memset(s_cube[i].src, 0, sizeof s_cube[i].src);
    s_rt = s_last = NULL;
    s_rt_d = NULL;
    s_rt_bound = 0;
}

static void dk_flip(void)
{
    extern uint32_t g_nv2a_present_va;
    DkSurf *s = s_last, *p;
    DkImg *ov;
    DkImageRect pic = { 0, 0, 0, DK_SC_W, DK_SC_H, 1 };
    int slot;
    u64 t_in, t0, t1;
    static int early = -1;              /* CLX_DK_EARLYFLUSH=0 turns the flush off */

    if (!ready())
        return;
    if (early < 0) {
        const char *e = getenv("CLX_DK_EARLYFLUSH");
        early = !(e && e[0] == '0');
        LOGE("early flush %s\n", early ? "on" : "off");
    }
    t_in = armGetSystemTick();
    {
        static u64 last;
        u64 ms = last ? armTicksToNs(t_in - last) / 1000000ull : 0;
        if (last)
            s_ft.total += armTicksToNs(t_in - last);
        if (ms > 200)
            LOGE("no flip for %llu ms (flip %u)\n", (unsigned long long)ms, s_flips + 1);
        last = t_in;
    }
    if (!s_overlay_flip)
        s_guest_flip_tick = t_in;
    p = g_nv2a_present_va && !s_overlay_flip ? surf_find(g_nv2a_present_va) : NULL;
    if (p)
        s = p;
    s_frame++;
    ov = ovl_img();

    /* The frame's work first, so it runs while the image is acquired. */
    t0 = armGetSystemTick();
    dkQueueSubmitCommands(s_queue, dkCmdBufFinishList(s_cb));
    t1 = armGetSystemTick();
    s_ft.submit += armTicksToNs(t1 - t0);
    if (early)                          /* deko3d kicks the gpfifo only on a flush: start the scene now, as hcu */
        dkQueueFlush(s_queue);
    t0 = armGetSystemTick();
    s_ft.flush += armTicksToNs(t0 - t1);
    dc_forget();                        /* the present is a list of its own */
    slot = dkQueueAcquireImage(s_queue, s_sc);
    s_ft.acquire += armTicksToNs(armGetSystemTick() - t0);
    {
        const DkImageView *dv = &s_sc_img[slot].view;
        bar(DkBarrier_Full, DkInvalidateFlags_Image);
        dkCmdBufBindRenderTargets(s_cb, &dv, 1, NULL);
        set_scissor(0, 0, DK_SC_W, DK_SC_H);
        dkCmdBufClearColorFloat(s_cb, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
        if (s && s_drew_any) {
            float lw = (float)s->w / (float)s->aa_sx, lh = (float)s->h / (float)s->aa_sy;
            float ww = (float)DK_SC_W, wh = (float)DK_SC_H, scale;
            int dw, dh, dx, dy;
            if (xbox_video_widescreen() && lw < lh * 1.5f)
                lw = lh * xbox_wide_ratio;
            scale = ww / lw < wh / lh ? ww / lw : wh / lh;
            dw = (int)(lw * scale); dh = (int)(lh * scale);
            dx = ((int)ww - dw) / 2; dy = ((int)wh - dh) / 2;
            if (dw > 0 && dh > 0) {
                DkImageRect sr = { 0, 0, 0, s->pw, s->ph, 1 };
                DkImageRect dr = { (uint32_t)dx, (uint32_t)dy, 0, (uint32_t)dw, (uint32_t)dh, 1 };
                dkCmdBufBarrier(s_cb, DkBarrier_Full, 0);
                if (!present_fxaa(s, dx, dy, dw, dh))
                    dkCmdBufBlitImage(s_cb, &s->im.view, &sr, dv, &dr, DkBlitFlag_FilterLinear, 0);
                pic = dr;
            }
        }
        if (ov) {                       /* 2D op Blend, Beta1 as deko3d's setupTransfer sets it; not seen on a console */
            DkImageRect sr = { 0, 0, 0, OVL_W, OVL_H, 1 };
            dkCmdBufBarrier(s_cb, DkBarrier_Full, 0);
            dkCmdBufBlitImage(s_cb, &ov->view, &sr, dv, &pic,
                              DkBlitFlag_FilterLinear | DkBlitFlag_ModeAlphaBlend, 0);
        }
        dkCmdBufBarrier(s_cb, DkBarrier_Full, 0);
        osd_fps();
        dkCmdBufBarrier(s_cb, DkBarrier_Full, 0);
        dkQueueSubmitCommands(s_queue, dkCmdBufFinishList(s_cb));
    }
    dkQueueSignalFence(s_queue, &F->fence, false);
    F->pending = 1;
    t0 = armGetSystemTick();
    dkQueuePresentImage(s_queue, s_sc, slot);
    s_ft.present += armTicksToNs(armGetSystemTick() - t0);
    if (dkQueueIsInErrorState(s_queue)) {
        static int said;
        if (!said++)
            LOGE("queue in error state after flip %u\n", s_frame);
    }
    frame_next();
    if (scale_changed())
        rescale_surfaces();
    {
        u64 ms = armTicksToNs(armGetSystemTick() - t_in) / 1000000ull;
        if (ms > 100)
            LOGE("flip %u took %llu ms\n", s_flips + 1, (unsigned long long)ms);
    }

    if (++s_flips % 60 == 0)
        missing_flush();                /* the only file access after install */
    if (s_flips % 300 == 0)
        LOGE("flip %u: %u draws, %u with DKSH, %u skipped (no DKSH), %u clears, "
             "%u texts in missing/ (%u compiled here), %u KB shader code, %u mid-frame flushes, barriers %u full %u frag, "
             "max %u gpfifo entries per kickoff\n",
             s_flips, s_draws, s_ready_draws, s_skipped, s_clears, s_missing_written, s_compiled,
             s_code_used >> 10, s_midflush, s_bar_full, s_bar_frag, s_kick_max);
    if (s_flips % 60 == 0) {
        /* [ft] average ms per flip over the last 60: fence = frame_next's wait for the GPU, submit/flush =
         * the scene list, acquire, present, total = flip to flip; imgs = img_make calls and mk/rm =
         * memory block create/destroy per flip (images only). No GPU timestamps. */
        double k = 1.0 / 60e6;
        LOGE("[ft] flip %u: total %.2f fence %.2f submit %.2f flush %.2f acquire %.2f present %.2f ms; "
             "per flip imgs %.1f mk %.1f rm %.1f\n", s_flips, s_ft.total * k, s_ft.fence * k,
             s_ft.submit * k, s_ft.flush * k, s_ft.acquire * k, s_ft.present * k,
             s_ft.imgs / 60.0, s_ft.mk / 60.0, s_ft.rm / 60.0);
        memset(&s_ft, 0, sizeof s_ft);
    }
    if (s_flips % 60 == 0)
        LOGE("flip %u: %u draws, %u run, %u skipped; prims run: pt %u ln %u loop %u strip %u "
             "tri %u tstrip %u fan %u quad %u qstrip %u poly %u\n", s_flips, s_draws,
             s_ready_draws, s_skipped, s_prim_runs[1], s_prim_runs[2],
             s_prim_runs[3], s_prim_runs[4], s_prim_runs[5], s_prim_runs[6], s_prim_runs[7],
             s_prim_runs[8], s_prim_runs[9], s_prim_runs[10]);
}

/* nv2a_vk_overlay_tick: movies shown through the NV2A's video overlay
 * (PVIDEO, a YUY2 surface) while the title flips nothing. */
#define DK_OVL_SURF_VA 0xFE0F0000u

static void dk_overlay_tick(void)
{
    static u64 last;
    static uint32_t last_src, last_vb;
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    const volatile uint32_t *pv = (const volatile uint32_t *)(mem + 0xFD008000u);
    uint32_t src, pitch, ox, oy, ow, oh, dsdx, dtdy, s0, x, y, vb, n, off, *px;
    u64 now;
    DkSurf *sf;

    if (!s_sc || !(pv[0x700 / 4] & 1u))
        return;
    now = armGetSystemTick();
    if (armTicksToNs(now - s_guest_flip_tick) < 100000000ull || armTicksToNs(now - last) < 16000000ull)
        return;
    src = (pv[0x900 / 4] + pv[0x920 / 4]) & 0x07FFFFFFu;
    vb = pv[0x928 / 4] ^ pv[0x950 / 4];
    if (src == last_src && vb == last_vb)       /* the frame already on screen */
        return;
    last_src = src;
    last_vb = vb;
    last = now;
    pitch = pv[0x958 / 4] & 0x1FFFu;
    ox = pv[0x948 / 4] & 0xFFFFu; oy = pv[0x948 / 4] >> 16;
    ow = pv[0x950 / 4] & 0xFFFFu; oh = pv[0x950 / 4] >> 16;
    dsdx = pv[0x938 / 4]; dtdy = pv[0x940 / 4];
    s0 = (pv[0x930 / 4] & 0xFFFFu) >> 4;
    if (!pitch || !ow || !oh || ow > 4096 || oh > 4096)
        return;
    room(0);
    sf = surf_get(DK_OVL_SURF_VA, 640, 480, 1, 1);
    if (!sf)
        return;
    n = sf->pw * sf->ph * 4;
    if (n > DK_DATA_BYTES - (64u << 10))
        return;
    room(n);
    off = ring_alloc(n, 256);
    px = (uint32_t *)(F->cpu + off);
    for (y = 0; y < sf->ph; y++) {
        uint32_t sy = (uint32_t)((uint64_t)y * 480 / sf->ph);
        uint32_t *row = px + (size_t)y * sf->pw;
        const uint8_t *line = NULL;
        if (sy >= oy && sy < oy + oh) {
            uint32_t ty = (uint32_t)(((uint64_t)(sy - oy) * dtdy) >> 20);
            line = mem + 0x80000000u + src + (size_t)ty * pitch;
        }
        for (x = 0; x < sf->pw; x++) {
            uint32_t sx = (uint32_t)((uint64_t)x * 640 / sf->pw), tx;
            const uint8_t *q;
            int Y, U, V, r, g, b;
            if (!line || sx < ox || sx >= ox + ow) { row[x] = 0xFF000000u; continue; }
            tx = s0 + (uint32_t)(((uint64_t)(sx - ox) * dsdx) >> 20);
            if (tx * 2 + 4 > pitch) tx = pitch / 2 - 2;
            q = line + (tx & ~1u) * 2;                  /* Y0 U Y1 V */
            Y = (tx & 1) ? q[2] : q[0];
            U = q[1] - 128; V = q[3] - 128;
            Y = (Y - 16) * 298;
            r = (Y + 409 * V + 128) >> 8;
            g = (Y - 100 * U - 208 * V + 128) >> 8;
            b = (Y + 516 * U + 128) >> 8;
            r = r < 0 ? 0 : r > 255 ? 255 : r;
            g = g < 0 ? 0 : g > 255 ? 255 : g;
            b = b < 0 ? 0 : b > 255 ? 255 : b;
            row[x] = 0xFF000000u | (uint32_t)b << 16 | (uint32_t)g << 8 | (uint32_t)r;  /* RGBA8 */
        }
    }
    tex_copy(&sf->im, sf->pw, sf->ph, off, 0, 0);
    sf->dirty = 1;
    s_last = sf;
    s_drew_any = 1;
    s_overlay_flip = 1;
    dk_flip();
    s_overlay_flip = 0;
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
    scale_changed();                    /* the boot mode's scale, from the first frame */
    {
        extern void (*g_nv2a_overlay_tick)(void);
        g_nv2a_overlay_tick = dk_overlay_tick;
    }
    fprintf(stderr, "[BOOT] NV2A deko3d renderer registered (draws with DKSH; the rest skipped)\n");
}
