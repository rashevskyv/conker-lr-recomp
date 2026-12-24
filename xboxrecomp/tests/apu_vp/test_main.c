/* The voice processor's front end against a small fake guest RAM.
 *
 * From sp00nznet/xboxrecomp tests/apu_vp (MIT); the checks for changes this
 * tree does not have are left out. apu_vp.c is compiled into this file so its
 * static helpers can be called directly.
 *   - voice_fields_*: voice_set_mask was a plain read-modify-write, so the
 *     frame thread's envelope write could put back a VOICE_OFF's active bit.
 *   - idle_traps_*: every idle voice of a frame trapped, each over the one
 *     before, so the ISR heard of one of them only.
 *   - fe_methods_*: the title's methods ran while the front end was trapped
 *     on an idle voice, beside the ISR taking that voice out of its list.
 *   - self_linked_*: an idle voice the ISR had linked to itself but left
 *     reachable hid the idle voices after it.
 *
 * Run with: ctest --test-dir <build> */
#include "../../src/apu/apu_vp.c"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Symbols the VP takes from the rest of the APU. */
MCPXAPUState *g_state;
struct McpxApuDebug g_dbg, g_dbg_cache;
int g_dbg_voice_monitor = -1;
uint64_t g_dbg_muted_voices[4];
uint8_t *g_apu_ram_ptr;
uint32_t g_bin_jumps[NUM_MIXBINS];
uint32_t mcpx_apu_nonfinite(void) { return 0; }

#define RAM_SIZE   0x100000u
#define VOICE_BASE 0x10000u   /* NV_PAPU_VPVADDR */

#define s_ram g_apu_ram_ptr
static int s_failures;

int xbox_ContiguousIsPhysical(uint32_t phys) { (void)phys; return 0; }

#define CHECK(cond, ...) do { if (!(cond)) { \
    fprintf(stderr, "FAIL line %d: ", __LINE__); \
    fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); s_failures++; } } while (0)

/* voice_set_mask from two threads on two fields of one word, as the frame
 * thread's envelope and a title's VOICE_OFF share PAR_STATE: each thread
 * counts its own half up, so a write that puts back the other half's old
 * value shows as a count that comes up short. */
#define FIELD_RACE_N 300000
static MCPXAPUState s_race_d;
static volatile LONG s_race_go;

static DWORD WINAPI field_race_thread(LPVOID arg)
{
    uint32_t mask = (uint32_t)(uintptr_t)arg;
    while (!s_race_go)
        ;
    for (int i = 0; i < FIELD_RACE_N; i++) {
        uint32_t n = voice_get_mask(&s_race_d, 5, NV_PAVS_VOICE_PAR_STATE, mask);
        voice_set_mask(&s_race_d, 5, NV_PAVS_VOICE_PAR_STATE, mask, (n + 1) & 0xFFFF);
    }
    return 0;
}

static void voice_fields_survive_concurrent_writes(void)
{
    HANDLE t[2];

    memset(s_ram, 0, RAM_SIZE);
    memset(&s_race_d, 0, sizeof(s_race_d));
    s_race_d.regs[NV_PAPU_VPVADDR] = VOICE_BASE;
    s_race_go = 0;
    t[0] = CreateThread(NULL, 0, field_race_thread, (LPVOID)(uintptr_t)0x0000FFFFu, 0, NULL);
    t[1] = CreateThread(NULL, 0, field_race_thread, (LPVOID)(uintptr_t)0xFFFF0000u, 0, NULL);
    InterlockedExchange(&s_race_go, 1);
    WaitForMultipleObjects(2, t, TRUE, INFINITE);
    CloseHandle(t[0]);
    CloseHandle(t[1]);

    uint32_t lo = voice_get_mask(&s_race_d, 5, NV_PAVS_VOICE_PAR_STATE, 0x0000FFFFu);
    uint32_t hi = voice_get_mask(&s_race_d, 5, NV_PAVS_VOICE_PAR_STATE, 0xFFFF0000u);
    CHECK(lo == (FIELD_RACE_N & 0xFFFF) && hi == (FIELD_RACE_N & 0xFFFF),
          "a field write lost the other field's update: low %u, high %u, expected %u each",
          lo, hi, FIELD_RACE_N & 0xFFFF);
}

/* Two idle voices left listed (0xF2 then 0xF4, as DirectSound leaves a
 * stopped two-voice stream until its last voice's notice): the front end
 * traps on one per frame, and the ISR resumes it between frames. Each must
 * get its turn; starting from the list head every frame, 0xF4 never did. */
static void idle_traps_take_turns(void)
{
    static MCPXAPUState d;
    static float mixbins[NUM_MIXBINS][NUM_SAMPLES_PER_FRAME];
    static const uint16_t expect[4] = { 0xF2, 0xF4, 0xF2, 0xF4 };

    memset(s_ram, 0, RAM_SIZE);
    memset(&d, 0, sizeof(d));
    d.regs[NV_PAPU_VPVADDR] = VOICE_BASE;
    d.regs[NV_PAPU_FETFORCE1] = NV_PAPU_FETFORCE1_SE2FE_IDLE_VOICE;
    d.regs[NV_PAPU_TVL2D] = 0xF2;
    d.regs[NV_PAPU_TVL3D] = 0xFFFF;
    d.regs[NV_PAPU_TVLMP] = 0xFFFF;
    d.vp.idle_trap_last = 0xFFFF;
    voice_set_mask(&d, 0xF2, NV_PAVS_VOICE_TAR_PITCH_LINK,
                   NV_PAVS_VOICE_TAR_PITCH_LINK_NEXT_VOICE_HANDLE, 0xF4);
    voice_set_mask(&d, 0xF4, NV_PAVS_VOICE_TAR_PITCH_LINK,
                   NV_PAVS_VOICE_TAR_PITCH_LINK_NEXT_VOICE_HANDLE, 0xFFFF);

    for (int f = 0; f < 4; f++) {
        mcpx_apu_vp_frame(&d, mixbins);
        CHECK((d.regs[NV_PAPU_FECTL] & NV_PAPU_FECTL_FEMETHMODE)
                  == NV_PAPU_FECTL_FEMETHMODE_TRAPPED,
              "frame %d raised no idle-voice trap", f);
        CHECK(d.regs[NV_PAPU_FEDECPARAM] == expect[f],
              "frame %d trapped on voice 0x%X, expected 0x%X",
              f, d.regs[NV_PAPU_FEDECPARAM], expect[f]);
        d.regs[NV_PAPU_FECTL] &= ~NV_PAPU_FECTL_FEMETHMODE;   /* the ISR resumes */
    }
}

/* While the front end is trapped, the hardware decodes no method: the
 * title's wait in the PIO FIFO and run, in order, once the ISR resumes it.
 * Run at once, they raced the ISR's unlinking of the trapped voice (JSRF lost
 * a VOICE_ON's voice that way, and with it its level music). */
static void fe_methods_wait_while_trapped(void)
{
    static MCPXAPUState d;

    memset(&d, 0, sizeof(d));
    d.regs[NV_PAPU_VPVADDR] = VOICE_BASE;

    mcpx_apu_vp_write(&d, NV1BA0_PIO_SET_CURRENT_VOICE, 3, 4);
    CHECK(d.regs[NV_PAPU_FECV] == 3, "a method did not run on a running front end");

    d.regs[NV_PAPU_FECTL] |= NV_PAPU_FECTL_FEMETHMODE_TRAPPED;
    mcpx_apu_vp_write(&d, NV1BA0_PIO_SET_CURRENT_VOICE, 5, 4);
    mcpx_apu_vp_write(&d, NV1BA0_PIO_SET_ANTECEDENT_VOICE, 6, 4);
    mcpx_apu_vp_write(&d, NV1BA0_PIO_SET_CURRENT_VOICE, 7, 4);
    CHECK(d.regs[NV_PAPU_FECV] == 3 && d.regs[NV_PAPU_FEAV] == 0,
          "a method ran while the front end was trapped (FECV %u, FEAV %u)",
          d.regs[NV_PAPU_FECV], d.regs[NV_PAPU_FEAV]);

    /* A FECTL write that leaves it trapped runs nothing. */
    mcpx_apu_fe_resumed(&d);
    CHECK(d.regs[NV_PAPU_FECV] == 3, "the queue ran while still trapped");

    d.regs[NV_PAPU_FECTL] &= ~NV_PAPU_FECTL_FEMETHMODE;   /* the ISR resumes */
    mcpx_apu_fe_resumed(&d);
    CHECK(d.regs[NV_PAPU_FECV] == 7 && d.regs[NV_PAPU_FEAV] == 6,
          "the queued methods did not run in order on resume (FECV %u, FEAV %u)",
          d.regs[NV_PAPU_FECV], d.regs[NV_PAPU_FEAV]);

    mcpx_apu_vp_write(&d, NV1BA0_PIO_SET_CURRENT_VOICE, 9, 4);
    CHECK(d.regs[NV_PAPU_FECV] == 9, "a method after the resume did not run at once");

    /* The ISR's FECTL write stores "running" before mcpx_apu_fe_resumed
     * takes the lock. A method from another thread in between must not run
     * ahead of the ones still queued: it drains them first. */
    d.regs[NV_PAPU_FEAV] = 0;
    d.regs[NV_PAPU_FECTL] |= NV_PAPU_FECTL_FEMETHMODE_TRAPPED;
    mcpx_apu_vp_write(&d, NV1BA0_PIO_SET_CURRENT_VOICE, 11, 4);
    mcpx_apu_vp_write(&d, NV1BA0_PIO_SET_ANTECEDENT_VOICE, 12, 4);
    d.regs[NV_PAPU_FECTL] &= ~NV_PAPU_FECTL_FEMETHMODE;   /* resumed, not yet drained */
    mcpx_apu_vp_write(&d, NV1BA0_PIO_SET_CURRENT_VOICE, 13, 4);
    CHECK(d.regs[NV_PAPU_FECV] == 13 && d.regs[NV_PAPU_FEAV] == 12,
          "a method between the resume and the drain ran ahead of the queue"
          " (FECV %u, FEAV %u)", d.regs[NV_PAPU_FECV], d.regs[NV_PAPU_FEAV]);
    mcpx_apu_fe_resumed(&d);                              /* the late drain */
    CHECK(d.regs[NV_PAPU_FECV] == 13,
          "the late drain replayed methods already run (FECV %u)",
          d.regs[NV_PAPU_FECV]);
}

/* 2D list 0x13 -> 0x17 -> 0x17 (the ISR linked 0x17 to itself to take it
 * out, but 0x13 still points at it), then the 3D list's idle 0x20. All idle;
 * 0x13 trapped last. 0x17 must be cut out and the trap go to 0x20, not to
 * 0x17 again, which is what left JSRF's DirectSound waiting on 0x20 for good. */
static void self_linked_idle_voice_is_cut_out(void)
{
    static MCPXAPUState d;
    static float mixbins[NUM_MIXBINS][NUM_SAMPLES_PER_FRAME];

    memset(s_ram, 0, RAM_SIZE);
    memset(&d, 0, sizeof(d));
    d.regs[NV_PAPU_VPVADDR] = VOICE_BASE;
    d.regs[NV_PAPU_FETFORCE1] = NV_PAPU_FETFORCE1_SE2FE_IDLE_VOICE;
    d.regs[NV_PAPU_TVL2D] = 0x13;
    d.regs[NV_PAPU_TVL3D] = 0x20;
    d.regs[NV_PAPU_TVLMP] = 0xFFFF;
    d.vp.idle_trap_last = 0x13;
    voice_set_mask(&d, 0x13, NV_PAVS_VOICE_TAR_PITCH_LINK,
                   NV_PAVS_VOICE_TAR_PITCH_LINK_NEXT_VOICE_HANDLE, 0x17);
    voice_set_mask(&d, 0x17, NV_PAVS_VOICE_TAR_PITCH_LINK,
                   NV_PAVS_VOICE_TAR_PITCH_LINK_NEXT_VOICE_HANDLE, 0x17);
    voice_set_mask(&d, 0x20, NV_PAVS_VOICE_TAR_PITCH_LINK,
                   NV_PAVS_VOICE_TAR_PITCH_LINK_NEXT_VOICE_HANDLE, 0xFFFF);

    mcpx_apu_vp_frame(&d, mixbins);
    CHECK((d.regs[NV_PAPU_FECTL] & NV_PAPU_FECTL_FEMETHMODE)
              == NV_PAPU_FECTL_FEMETHMODE_TRAPPED, "no idle-voice trap");
    CHECK(d.regs[NV_PAPU_FEDECPARAM] == 0x20,
          "trapped on voice 0x%X, expected 0x20 behind the self-linked 0x17",
          d.regs[NV_PAPU_FEDECPARAM]);
    CHECK(voice_get_mask(&d, 0x13, NV_PAVS_VOICE_TAR_PITCH_LINK,
                         NV_PAVS_VOICE_TAR_PITCH_LINK_NEXT_VOICE_HANDLE) == 0xFFFF,
          "0x13 still links to the self-linked 0x17");
}

int main(void)
{
    s_ram = (uint8_t *)calloc(1, RAM_SIZE);
    if (!s_ram) return 2;

    voice_fields_survive_concurrent_writes();
    idle_traps_take_turns();
    fe_methods_wait_while_trapped();
    self_linked_idle_voice_is_cut_out();

    free(s_ram);
    if (s_failures) {
        fprintf(stderr, "%d check(s) failed\n", s_failures);
        return 1;
    }
    puts("PASS");
    return 0;
}
