/* Cheat / debug menu (the ' key), after the one of the Magical Quest 1 project.
 *
 * ' opens a panel over the game; Up/Down pick a row, Left/Right the P1 / P2
 * column, Return or Space toggles, ' or Esc closes. In a level the main loop
 * ($80:BCC1) only waits for frames while the panel is open, which freezes the
 * players, the enemies and the clock; the picture stays up behind it.
 *
 * Cheats are RAM writes made at the top of the level loop ($80:BCC5). Player
 * records are at $0400 and $0500:
 *   invincible  bit 0 of +$9F, the game's own "cannot be hurt" flag (every
 *               place that takes a heart tests it), and hearts +$6F = +$9C
 *   lives       +$86 = $0A, shown as 9
 *   power       +$8A and +$8B = $38, a full bar
 *   costumes    low four bits of +$9A
 *   coins       +$84 (word); with one purse (src/coop.c) 9999 for both
 *   copy, swap  the pads $50/$52 (held) and $58/$5A (new), after the NMI read them
 * ROOM: the loop leaves through the game's own "next room" way ($96 = 1), and
 * the room number $8E/$BC is put in on that way ($80:BEF5), before the map and
 * the stage card, which the game shows for the first room of a stage.
 *
 * Online there is no menu, only the frame counter (N).
 *
 * Dev aids: MQ3_CHEATS=<hex flags>, MQ3_CHEATS_MENU=<frame> opens the panel,
 * MQ3_CHEATS_WARP=<frame>:<room>, MQ3_CHEATS_KEYS=<frame>:<key>,... presses
 * keys (SDL names), MQ3_FRAMES=1 shows the frame counter. */
#include "cheats.h"
#include "coop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common_rtl.h"
#include "cpu_state.h"
#include "netstate.h"
#include "snes/interp_bridge.h"
#include "snes_overlay_draw.h"

#define SDL_MAIN_HANDLED 1
#include "desktop/sdl_compat.h"

enum { R_INVINCIBLE, R_LIVES, R_POWER, R_COSTUMES, R_COINS, R_COPY, R_SWAP,
       R_TILES, R_BODIES, R_CAMERA, R_SPAWNS, R_ROOM, R_COUNT };
static const struct { const char *label; int per_player; } k_rows[R_COUNT] = {
    { "INVINCIBLE", 1 }, { "INFINITE LIVES", 1 }, { "INFINITE POWER", 1 },
    { "ALL COSTUMES", 1 }, { "INFINITE COINS", 1 },
    { "P2 COPIES P1 INPUT", 0 }, { "SWAP CONTROLS", 0 },
    { "TILE COLLISION", 0 }, { "BODY COLLISION", 0 }, { "CAMERA BOUNDS", 0 }, { "SPAWN LIST", 0 },
    { "ROOM", 0 },
};
enum { ROOM_MAX = 33, FULL_POWER = 0x38, FULL_LIVES = 0x0A };

static int s_open, s_row, s_col, s_room = 1, s_warp, s_going;
static unsigned s_frame;                        /* simulated frames, shown by N */
static int s_counter;
static uint32_t s_flags, s_before;              /* bit row*2 + player */
static int s_open_at = -1, s_warp_at = -1, s_warp_to;
static uint16_t s_raw[2];

static int bit(int row, int p) { return row * 2 + (k_rows[row].per_player ? p : 0); }
static int on(int row, int p) { return s_flags >> bit(row, p) & 1; }
static uint16_t rd16(uint32_t a) { return (uint16_t)(g_ram[a] | g_ram[a + 1] << 8); }
static void wr16(uint32_t a, unsigned v) { g_ram[a] = (uint8_t)v; g_ram[a + 1] = (uint8_t)(v >> 8); }

/* ---- Keyboard, once per simulated frame ---------------------------------- */
static int s_fake;                              /* the scancode MQ3_CHEATS_KEYS presses now */

static int down(int sc)
{
    int n = 0;
    const uint8_t *k = (const uint8_t *)SDL_GetKeyboardState(&n);
    return (sc && sc == s_fake) || (k && sc < n && k[sc]);
}
static int edge(int sc, uint8_t *was)
{
    int d = down(sc), e = d && !*was;
    *was = (uint8_t)d;
    return e;
}

/* The key that types ' on the layout in use, wherever it is. */
static int quote_down(void)
{
    int n = 0;
    const uint8_t *k = (const uint8_t *)SDL_GetKeyboardState(&n);
    for (int sc = 0; k && sc < n; sc++) {
        if (!k[sc]) continue;
#if SDL_MAJOR_VERSION >= 3
        if (SDL_GetKeyFromScancode((SDL_Scancode)sc, 0, false) == '\'') return 1;
#else
        if (SDL_GetKeyFromScancode((SDL_Scancode)sc) == '\'') return 1;
#endif
    }
    return down(SDL_SCANCODE_APOSTROPHE) | down(SDL_SCANCODE_GRAVE);
}

static void fake_keys(unsigned frame)
{
    static const char *next; static int init;
    if (!init) { init = 1; next = getenv("MQ3_CHEATS_KEYS"); }
    s_fake = 0;
    unsigned at; char name[24]; int len;
    if (next && sscanf(next, "%u:%23[^,]%n", &at, name, &len) == 2 && frame >= at) {
        s_fake = SDL_GetScancodeFromName(name);
        next += len;
        if (*next == ',') next++;
    }
}

static void poll_keys(void)
{
    static uint8_t q0, up0, dn0, lt0, rt0, rt1, sp0, esc0, n0, u0;
    int shift = down(SDL_SCANCODE_LSHIFT) | down(SDL_SCANCODE_RSHIFT);
    int mod = shift | down(SDL_SCANCODE_LCTRL) | down(SDL_SCANCODE_RCTRL);
    int q = quote_down(), toggle = q && !q0 && !mod;
    q0 = (uint8_t)q;
    int up = edge(SDL_SCANCODE_UP, &up0), dn = edge(SDL_SCANCODE_DOWN, &dn0);
    int lt = edge(SDL_SCANCODE_LEFT, &lt0), rt = edge(SDL_SCANCODE_RIGHT, &rt0);
    int ok = edge(SDL_SCANCODE_RETURN, &rt1) | edge(SDL_SCANCODE_SPACE, &sp0);
    int esc = edge(SDL_SCANCODE_ESCAPE, &esc0);
    int n = edge(SDL_SCANCODE_N, &n0), u = edge(SDL_SCANCODE_U, &u0);

    if (toggle) {
        s_open = !s_open;
        if (s_open && g_ram[0x8E] >= 1 && g_ram[0x8E] <= ROOM_MAX) s_room = g_ram[0x8E];
        return;
    }
    if (!s_open) {
        if (n && shift) { s_frame = 0; s_counter = 1; }
        else if (n && !mod) s_counter = !s_counter;
        if (u && !mod) s_flags ^= 1u << bit(R_SWAP, 0);
        return;
    }
    if (esc) { s_open = 0; return; }
    if (up) s_row = (s_row + R_COUNT - 1) % R_COUNT;
    if (dn) s_row = (s_row + 1) % R_COUNT;
    if (s_row == R_ROOM) {
        if (lt) s_room = s_room > 1 ? s_room - 1 : ROOM_MAX;
        if (rt) s_room = s_room < ROOM_MAX ? s_room + 1 : 1;
        if (ok) { s_warp = s_room; s_open = 0; }
        return;
    }
    if (lt) s_col = 0;
    if (rt) s_col = 1;
    if (ok) s_flags ^= 1u << bit(s_row, s_col);
}

/* ---- Cheats --------------------------------------------------------------- */
static void apply(int p)
{
    uint8_t *r = g_ram + 0x0400 + p * 0x100;
    if (!r[0]) return;                          /* not playing */
    if (on(R_INVINCIBLE, p)) {
        r[0x9F] |= 1;
        if (r[0x6F] && r[0x6F] < r[0x9C]) r[0x6F] = r[0x9C];
    } else if (s_before >> bit(R_INVINCIBLE, p) & 1) r[0x9F] &= (uint8_t)~1;
    if (on(R_LIVES, p)) r[0x86] = FULL_LIVES;
    if (on(R_POWER, p)) r[0x8A] = r[0x8B] = FULL_POWER;
    if (on(R_COSTUMES, p)) r[0x9A] |= 0x0F;
    if (on(R_COINS, p)) {
        if (Mq3CoopShared()) Mq3CoopCoinsSet(Mq3CoopCoinMax());
        else wr16(0x0484 + p * 0x100, 999);
    }
}

static void pads(void)
{
    uint16_t was[2] = { s_raw[0], s_raw[1] };
    s_raw[0] = rd16(0x50); s_raw[1] = rd16(0x52);
    if (!on(R_COPY, 0) && !on(R_SWAP, 0)) return;
    for (int p = 0; p < 2; p++) {
        int from = on(R_COPY, 0) ? 0 : p;
        if (on(R_SWAP, 0)) from = on(R_COPY, 0) ? 1 : !p;
        wr16(0x50 + p * 2, s_raw[from]);
        wr16(0x58 + p * 2, s_raw[from] & ~was[from]);
    }
}

/* $80:BCC5, the level loop after its wait for a frame. */
static void on_loop(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    if (s_warp && !g_ram[0x96]) {
        s_going = s_warp; s_warp = 0;
        g_ram[0x96] = 1;
        interp_bridge_pre_opcode_redirect(0x80BE22);
        return;
    }
    pads();
    if (s_open) { interp_bridge_pre_opcode_redirect(0x80BCC1); return; }
    for (int p = 0; p < 2; p++) apply(p);
    s_before = s_flags;
}

/* $80:BEF5, on the way to the next room. */
static void on_room(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    if (!s_going) return;
    fprintf(stderr, "cheats: room %d\n", s_going);
    g_ram[0x8E] = g_ram[0xBC] = (uint8_t)s_going;
    s_going = 0;
}

void Mq3CheatsBeforeFrame(void)
{
    static unsigned frame;
    Mq3BotFrame();
    if (Mq3Netplay()) {                 /* only the frame counter: the rest would change this PC's game alone */
        static uint8_t n0;
        s_open = s_warp = s_going = 0;
        s_flags = s_before = 0;
        if (Mq3Replaying()) return;
        ++s_frame;
        if (edge(SDL_SCANCODE_N, &n0)) s_counter = !s_counter;
        return;
    }
    ++frame; ++s_frame;
    fake_keys(frame);
    if (s_open_at >= 0 && frame == (unsigned)s_open_at) s_open = 1;
    if (s_warp_at >= 0 && frame >= (unsigned)s_warp_at) { s_warp = s_warp_to; s_warp_at = -1; }
    poll_keys();
}

void Mq3CheatsEndFrame(void) { Mq3ViewEndFrame(); }

void Mq3CheatsOnRomLoaded(const uint8_t *rom, size_t size)
{
    const char *v;
    if ((v = getenv("MQ3_CHEATS")) && *v) s_flags = (uint32_t)strtoul(v, NULL, 16);
    if ((v = getenv("MQ3_CHEATS_MENU")) && *v) s_open_at = atoi(v);
    if ((v = getenv("MQ3_CHEATS_WARP")) && sscanf(v, "%d:%d", &s_warp_at, &s_warp_to) != 2) s_warp_at = -1;
    if ((v = getenv("MQ3_FRAMES")) && *v && *v != '0') s_counter = 1;
    static int hooked;
    if (hooked) return;
    static const uint8_t wait[] = { 0x22, 0x4A, 0xB9, 0x80, 0xA5, 0xFE };
    if (size < 0x10000 || memcmp(rom + 0xBCC1, wait, sizeof wait)) {
        fprintf(stderr, "cheats: unexpected code at $80:BCC1, menu off\n");
        return;
    }
    hooked = 1;
    interp_bridge_add_pre_opcode_hook(0x80BCC5, on_loop);
    interp_bridge_add_pre_opcode_hook(0x80BEF5, on_room);
    Mq3ViewOnRomLoaded(rom, size);
}

/* ---- Drawing --------------------------------------------------------------- */
#define COL_PANEL  0xFF14143Cu
#define COL_EDGE   0xFFE0E0FFu
#define COL_TEXT   0xFFFFFFFFu
#define COL_DIM    0xFF9090B0u
#define COL_SEL    0xFF3A3A8Cu
#define COL_ON     0xFF6BE06Bu

static unsigned views(void)
{
    return (on(R_TILES, 0) ? MQ3_VIEW_TILES : 0) | (on(R_BODIES, 0) ? MQ3_VIEW_BODIES : 0)
         | (on(R_CAMERA, 0) ? MQ3_VIEW_CAMERA : 0) | (on(R_SPAWNS, 0) ? MQ3_VIEW_SPAWNS : 0);
}

int Mq3CheatsVisible(void) { return s_open || s_counter || views(); }

void Mq3CheatsDraw(uint8_t *dst, size_t pitch, int fw, int fh, int top)
{
    uint32_t *px = (uint32_t *)dst;
    int stride = (int)(pitch / 4);
    char b[24];
    if (views()) Mq3ViewDraw(px - top * stride, stride, fw, top + fh, views());
    if (s_counter) {
        snprintf(b, sizeof b, "%u", s_frame);
        snes_ovl_fill_rect(px, stride, fh, 2, 2, (int)strlen(b) * 8 + 6, 11, 0xC0000000u);
        snes_ovl_draw_text(px, stride, fh, 5, 4, b, 0xFFFFFF60u, 1);
    }
    if (!s_open) return;
    const int x0 = (fw - 240) / 2, y0 = 8, w = 240, h = 24 + R_COUNT * 13 + 18;
    const int cx[2] = { x0 + w - 68, x0 + w - 32 };
    snes_ovl_fill_rect(px, stride, fh, x0, y0, w, h, COL_PANEL);
    snes_ovl_stroke_rect(px, stride, fh, x0, y0, w, h, COL_EDGE);
    snes_ovl_draw_text(px, stride, fh, x0 + 8, y0 + 6, "CHEAT MENU", COL_TEXT, 1);
    snes_ovl_draw_text(px, stride, fh, cx[0], y0 + 6, "P1", COL_DIM, 1);
    snes_ovl_draw_text(px, stride, fh, cx[1], y0 + 6, "P2", COL_DIM, 1);
    for (int r = 0; r < R_COUNT; r++) {
        int y = y0 + 21 + r * 13;
        if (r == s_row) snes_ovl_fill_rect(px, stride, fh, x0 + 3, y - 2, w - 6, 12, COL_SEL);
        snes_ovl_draw_text(px, stride, fh, x0 + 8, y, k_rows[r].label, COL_TEXT, 1);
        if (r == R_ROOM) {
            snprintf(b, sizeof b, "< %2d >", s_room);
            snes_ovl_draw_text(px, stride, fh, cx[0], y, b, r == s_row ? COL_ON : COL_DIM, 1);
            continue;
        }
        for (int p = 0; p <= k_rows[r].per_player; p++) {
            snes_ovl_stroke_rect(px, stride, fh, cx[p] + 4, y, 8, 8, COL_TEXT);
            if (on(r, p)) snes_ovl_fill_rect(px, stride, fh, cx[p] + 6, y + 2, 4, 4, COL_ON);
            if (r == s_row && (!k_rows[r].per_player || p == s_col))
                snes_ovl_stroke_rect(px, stride, fh, cx[p] + 1, y - 2, 14, 12, COL_EDGE);
        }
    }
    snes_ovl_draw_text(px, stride, fh, x0 + 8, y0 + h - 13,
                       s_row == R_ROOM ? "</> PICK  ENTER GO" : "'/ESC CLOSE  ENTER TOGGLE", COL_DIM, 1);
}
