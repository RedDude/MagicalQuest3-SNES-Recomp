/* Host-side simulation state in rollback snapshots: see netstate.h. */
#include "netstate.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blocks.h"
#include "common_cpu_infra.h"
#include "common_rtl.h"
#include "snes/ppu.h"
#include "snes/snes.h"
#include "split.h"
#ifdef SNESRECOMP_NET
#include "netplay/snes_netplay.h"
#endif

#define SDL_MAIN_HANDLED 1
#include "desktop/sdl_compat.h"

int Mq3Netplay(void)
{
#ifdef SNESRECOMP_NET
    return snes_netplay_active();
#else
    return 0;
#endif
}

int Mq3Replaying(void) { return Mq3Netplay() && g_snes->disableRender; }

static int solo_env(void)
{
    static int v = -1;
    if (v < 0) { const char *e = getenv("MQ3_SOLO"); v = e && (*e == '1' || *e == '2') ? *e - '0' : 0; }
    return v;
}
int Mq3Solo(void) { return Mq3Netplay() || solo_env(); }

int Mq3SoloPlayer(void)
{
#ifdef SNESRECOMP_NET
    if (snes_netplay_active()) return snes_netplay_local_slot() == 1;
#endif
    return solo_env() == 2;
}

#if defined(_WIN32) && defined(__GNUC__)
/* The linker sorts .mqsim$a < $m < $z into one .mqsim section. */
__attribute__((section(".mqsim$a"), aligned(16), used)) static char s_begin[16] = { 1 };
__attribute__((section(".mqsim$z"), aligned(16), used)) static char s_end[16] = { 1 };
#define SIM_BEGIN ((char *)s_begin + sizeof s_begin)
#define SIM_END   ((char *)s_end)
#elif defined(__ELF__) && defined(__GNUC__)
extern char __start_mqsim[], __stop_mqsim[];
#define SIM_BEGIN __start_mqsim
#define SIM_END   __stop_mqsim
#else
static char s_none[1];
#define SIM_BEGIN s_none
#define SIM_END   (s_none + 1)
#endif

/* The PPU's access ports ($2116 VRAM address, $2121, scroll latches...) are not
 * in the framework's snapshot, and an upload can be spread over frames. */
#define PORTS_AT  offsetof(Ppu, vramPointer)
#define PORTS_LEN (offsetof(Ppu, extraLeftCur) - PORTS_AT)

/* Not `SIM_END - SIM_BEGIN` directly: they are separate objects to the compiler. */
static size_t vars_size(void) { return (size_t)((uintptr_t)SIM_END - (uintptr_t)SIM_BEGIN); }

size_t Mq3SimStateBound(void) { return vars_size() + PORTS_LEN + Mq3BlocksListsBound(); }

size_t Mq3SimStateSave(void *out, size_t capacity)
{
    size_t n = vars_size();
    if (Mq3SimStateBound() > capacity) return 0;
    memcpy(out, SIM_BEGIN, n);
    memcpy((char *)out + n, (const char *)g_ppu + PORTS_AT, PORTS_LEN);
    n += PORTS_LEN;
    return n + Mq3BlocksListsSave((uint8_t *)out + n);
}

int Mq3SimStateLoad(const void *in, size_t size)
{
    size_t n = vars_size();
    if (size < n + PORTS_LEN) return 0;
    memcpy(SIM_BEGIN, in, n);
    memcpy((char *)g_ppu + PORTS_AT, (const char *)in + n, PORTS_LEN);
    n += PORTS_LEN;
    if (!Mq3BlocksListsLoad((const uint8_t *)in + n, size - n)) return 0;
    /* The journals of video writes are private to the framework and still hold
     * the discarded timeline. Without them the next frame starts from the
     * restored registers, the same on every peer that rewinds here. */
    ppu_rasterReset();
    Mq3SplitRewound();
    return 1;
}

/* Dev aid: input scripts are refused online, so MQ3_BOT presses keys (of the
 * layout in keybinds.ini, SDL names) in place of a person:
 *   MQ3_BOT="300-306:Return,900-:random=7:Left+Right+Z"
 * from-to are this PC's frames; random picks new keys of its list, by the seed,
 * every few frames. MQ3_NET_STATE=file: both PCs load that save state (the
 * same file) at the same early frame, so a test need not go through the menus. */
static void load_together(void)
{
    static SIM_STATE int done;
    static const char *path; static int init;
    if (!init) { init = 1; path = getenv("MQ3_NET_STATE"); }
    if (!path || done || snes_frame_counter < 20) return;
    done = 1;
    int ok = RtlLoadSnapshot(path);
    done = 1;
    if (!Mq3Replaying()) fprintf(stderr, "bot: state %s\n", ok ? "loaded" : "not loaded");
}

void Mq3BotFrame(void)
{
    load_together();
    static const char *spec; static int init; static unsigned frame, seed, left; static unsigned pick;
    if (!init) { init = 1; spec = getenv("MQ3_BOT"); }
    if (!spec || !*spec || Mq3Replaying()) return;
    frame++;
    int n = 0;
    uint8_t *k = (uint8_t *)SDL_GetKeyboardState(&n);
    if (!k) return;
    memset(k, 0, (size_t)n);
    for (const char *p = spec; *p;) {
        char item[256];
        size_t len = strcspn(p, ",");
        snprintf(item, sizeof item, "%.*s", (int)len, p);
        p += len + (p[len] == ',');
        char *keys = strchr(item, ':');
        if (!keys) continue;
        *keys++ = 0;
        unsigned from = 0, to = ~0u;
        if (sscanf(item, "%u-%u", &from, &to) < 1 || frame < from || frame > to) continue;
        int random = !strncmp(keys, "random=", 7);
        if (random) {
            if (!seed) seed = (unsigned)strtoul(keys + 7, NULL, 10) | 1;
            keys = strchr(keys, ':');
            if (!keys) continue;
            keys++;
            if (!left--) {
                seed = seed * 1103515245u + 12345u;
                pick = seed >> 12;
                left = 3 + (seed >> 8) % 28;
            }
        }
        int i = 0;
        for (char *w = strtok(keys, "+"); w; w = strtok(NULL, "+"), i++) {
            int sc = SDL_GetScancodeFromName(w);
            if (sc > 0 && sc < n && (!random || pick >> i & 1)) k[sc] = 1;
        }
    }
}
