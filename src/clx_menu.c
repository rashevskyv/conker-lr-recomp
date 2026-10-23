/* In-game settings menu: BACK (Switch: -, PC: Esc or F1) opens and closes
 * it. While it is open the title gets no input (the game keeps running:
 * cutscenes go on); up/down pick a line, left/right or A change it, B or
 * BACK close it, and closing saves clx_options.txt. Drawn through the
 * renderers' overlay (xboxrecomp platform/overlay.h). The title never sees
 * BACK: it only opened the Xbox Live sign-up (main.c, RECOMP_PAD_MASK). */
#include "clx_settings.h"
#include "platform/overlay.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#if defined(NFSU2_VULKAN)
extern volatile int nv2a_vk_fxaa, nv2a_vk_aniso;
#endif
extern volatile int xbox_widescreen;                 /* kernel_xbox.c */
void xa2_set_master_volume(float v);                 /* apu_xaudio2.c */
void clx_scale_apply(void);                          /* switch_nx.c / here */

enum { RESTART = 1, VK_ONLY = 2, SWITCH_ONLY = 4, GL_RESTART = 8 };

typedef struct {
    const char *label;
    volatile int *val;
    int n;
    int v[8];
    const char *name[8];         /* NULL: the number itself (with % for scales) */
    int flags;
} Item;

static const Item k_items[] = {
    { "ASPECT", &g_clx.aspect169, 2, { 0, 1 }, { "4:3", "16:9" }, 0 },
    { "FRAME RATE", &g_clx.fps60, 2, { 0, 1 }, { "30", "60" }, RESTART },
    { "CAMERA", &g_clx.cam_free, 2, { 0, 1 }, { "CLASSIC", "FREE" }, 0 },
    { "INVERT CAMERA UP/DOWN", &g_clx.cam_invert, 2, { 0, 1 }, { "OFF", "ON" }, 0 },
    { "SUBTITLE BOX", &g_clx.bubble_wide, 2, { 1, 0 }, { "WIDE", "CLASSIC" }, 0 },
    { "FPS COUNTER", &g_clx.fps_osd, 2, { 0, 1 }, { "OFF", "ON" }, 0 },
    { "BUTTON ICONS", &g_clx.glyphs, 3, { 1, 0, 2 }, { "SWITCH", "XBOX", "PLAYSTATION" }, RESTART },
    { "VOLUME", &g_clx.volume, 6, { 0, 20, 40, 60, 80, 100 }, { 0 }, 0 },
#if defined(__SWITCH__)
    { "SCALE HANDHELD", &g_clx.scale_handheld, 5, { 100, 125, 150, 175, 200 }, { 0 }, GL_RESTART },
    { "SCALE DOCKED", &g_clx.scale_docked, 6, { 100, 150, 200, 225, 250, 300 }, { 0 }, GL_RESTART },
#else
    { "RENDER SCALE", &g_clx.scale_handheld, 6, { 100, 150, 200, 250, 300, 400 }, { 0 }, GL_RESTART },
#endif
#if defined(NFSU2_VULKAN)
    { "ANISOTROPIC FILTER", &g_clx.aniso, 5, { 1, 2, 4, 8, 16 }, { 0 }, 0 },
    { "FXAA", &g_clx.fxaa, 2, { 0, 1 }, { "OFF", "ON" }, 0 },
#endif
};
#define NITEMS ((int)(sizeof k_items / sizeof k_items[0]))

static int s_open, s_sel, s_restart_note;

static unsigned now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static int restart_needed(const Item *it)
{
#if defined(NFSU2_VULKAN)
    return (it->flags & RESTART) != 0;
#else
    return (it->flags & (RESTART | GL_RESTART)) != 0;
#endif
}

/* Make a changed value take effect where the game and renderer allow it. */
static void apply(const Item *it)
{
    if (it->val == &g_clx.aspect169)
        xbox_widescreen = g_clx.aspect169;
    else if (it->val == &g_clx.fps_osd)
        ovl_fps_osd = g_clx.fps_osd;
    else if (it->val == &g_clx.volume)
        xa2_set_master_volume(g_clx.volume / 100.0f);
    else if (it->val == &g_clx.scale_handheld || it->val == &g_clx.scale_docked)
        clx_scale_apply();
#if defined(NFSU2_VULKAN)
    else if (it->val == &g_clx.aniso)
        nv2a_vk_aniso = g_clx.aniso;
    else if (it->val == &g_clx.fxaa)
        nv2a_vk_fxaa = g_clx.fxaa;
#endif
    if (restart_needed(it))
        s_restart_note = 1;
}

static void step(int dir)
{
    const Item *it = &k_items[s_sel];
    int i, k = 0;
    for (i = 0; i < it->n; i++)
        if (it->v[i] == *it->val)
            k = i;
    k = (k + dir + it->n) % it->n;
    *it->val = it->v[k];
    apply(it);
}

static void paint(void)
{
    const int sc = 2, lh = 22, w = 470, x0 = (OVL_W - w) / 2;
    const int h = 46 + NITEMS * lh + 40, y0 = (OVL_H - h) / 2;
    const uint32_t white = OVL_RGBA(235, 235, 235, 255), grey = OVL_RGBA(150, 150, 160, 255);
    const uint32_t gold = OVL_RGBA(255, 210, 60, 255);
    char val[24], shown[32];
    int i;

    ovl_begin();
    ovl_rect(x0, y0, w, h, OVL_RGBA(14, 16, 24, 225));
    ovl_rect(x0, y0, w, 2, gold);
    ovl_text(x0 + (w - ovl_text_width(3, "SETTINGS")) / 2, y0 + 10, 3, gold, "SETTINGS");
    for (i = 0; i < NITEMS; i++) {
        const Item *it = &k_items[i];
        int y = y0 + 46 + i * lh, k;
        uint32_t c = i == s_sel ? gold : white;
        if (i == s_sel)
            ovl_rect(x0 + 6, y - 4, w - 12, lh, OVL_RGBA(60, 64, 96, 255));
        ovl_text(x0 + 16, y, sc, c, it->label);
        snprintf(val, sizeof val, "%d", *it->val);
        for (k = 0; k < it->n; k++)
            if (it->v[k] == *it->val && it->name[k])
                snprintf(val, sizeof val, "%s", it->name[k]);
        snprintf(shown, sizeof shown, i == s_sel ? "< %s%s%s >" : "%s%s%s", val,
                 it->val == &g_clx.scale_handheld || it->val == &g_clx.scale_docked ? "%" : "",
                 restart_needed(it) ? "*" : "");
        ovl_text(x0 + w - 16 - ovl_text_width(sc, shown), y, sc, c, shown);
    }
    ovl_text(x0 + 16, y0 + h - 34, 1, grey, "UP/DOWN CHOOSE   LEFT/RIGHT/A CHANGE   B CLOSE AND SAVE");
    ovl_text(x0 + 16, y0 + h - 20, 1, s_restart_note ? gold : grey,
             "* TAKES EFFECT AFTER A RESTART");
    ovl_publish(1);
}

void clx_menu_hook(unsigned char *r, unsigned host)
{
    static unsigned prev, rep_at;
    int swallow = s_open;
    unsigned b = host | r[2] | (unsigned)r[3] << 8, now = now_ms(), edge;
    int16_t ly = (int16_t)(r[14] | r[15] << 8), lx = (int16_t)(r[12] | r[13] << 8);
    int16_t ry = (int16_t)(r[18] | r[19] << 8), rx = (int16_t)(r[16] | r[17] << 8);
    int dir = 0;

    /* Pseudo-buttons from both sticks (a PC's arrow keys are the right
     * stick), A (analog 0) and B (analog 1). */
    if (ly > 16000 || ry > 16000) b |= 0x01;
    if (ly < -16000 || ry < -16000) b |= 0x02;
    if (lx < -16000 || rx < -16000) b |= 0x04;
    if (lx > 16000 || rx > 16000) b |= 0x08;
    if (r[4] > 0x80) b |= 0x10000;
    if (r[5] > 0x80) b |= 0x20000;
    edge = b & ~prev;
    prev = b;
    r[2] &= (unsigned char)~0x20;           /* BACK belongs to the menu */

    if (edge & 0x20) {
        s_open = !s_open;
        if (s_open) {
            s_restart_note = 0;
            paint();
            printf("[menu] open\n");
        } else {
            ovl_publish(0);
            clx_options_save();
            printf("[menu] closed\n");
        }
    } else if (s_open) {
        /* Directions repeat while held: first after 350 ms, then every 120 ms. */
        if (edge & 0x0F) {
            rep_at = now + 350;
        } else if ((b & 0x0F) && (int)(now - rep_at) >= 0) {
            edge |= b & 0x0F;
            rep_at = now + 120;
        }
        if (edge & 0x01) s_sel = (s_sel + NITEMS - 1) % NITEMS;
        if (edge & 0x02) s_sel = (s_sel + 1) % NITEMS;
        if (edge & 0x04) dir = -1;
        if (edge & (0x08 | 0x10000 | 0x10)) dir = 1;
        if (dir)
            step(dir);
        if (edge & 0x20000) {
            s_open = 0;
            ovl_publish(0);
            clx_options_save();
            printf("[menu] closed\n");
        } else if (edge & (0x0F | 0x10 | 0x10000)) {
            paint();
        }
    }
    if (swallow || s_open)
        memset(r + 2, 0, 18);               /* the title sees nothing pressed */
}
