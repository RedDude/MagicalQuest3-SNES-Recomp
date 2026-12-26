/* The views of the cheat menu that show what the game tests. Nothing is written
 * to the game's RAM.
 *
 * TILE COLLISION: the point test $C1:811E. page = $7E:3B00[(Y>>8)*32 + (X>>8)],
 *   block = word $7E:8000[page*$200 + ((Y&$F0)*2 | (X&$F0)/8)], and the byte
 *   $7E:4100[block] says what the 16x16 block is. 0 = air.
 * BODY COLLISION: the touch test $80:A647 (player 2: $80:A89B). Every body is a
 *   box: centre +5, +8 plus +$4C, half size +$48 and +$4A. A player and an enemy
 *   touch when the boxes do, unless a $1C bit of either's +0 or the enemy's +$40
 *   or the player's +$41 is set. Enemies are the 24 slots from $0A00; the shots
 *   and effects from $0600 have other tests and are drawn grey, as are the
 *   items from $1900 (position only).
 * CAMERA BOUNDS: limits $1DD4-$1DDA, both cameras, and a small map.
 * SPAWN LIST: what the spawner $C1:F325 reads: $88:E6AC[room] points at 7-byte
 *   entries: id, class, variant, X and Y (12 bits; the top bits of X are the
 *   difficulties that leave it out, against $88:8000[$8C]). $7E:2600[id] is set
 *   once an entry is on the field or used up.
 *
 * The picture shown is the frame built before the last one simulated, so the
 * RAM it was built from is kept ($80:BDAB) until the NMI that shows it. */
#include "cheats.h"

#include <stdio.h>
#include <string.h>

#include "common_rtl.h"
#include "cpu_state.h"
#include "snes/interp_bridge.h"
#include "snes_overlay_draw.h"
#include "split.h"

enum { LOW = 0x2000, IDS = 0x2600 };
typedef struct { int valid; uint8_t low[LOW], ids[256]; } Snap;
static Snap s_pend, s_shown;
static int s_age;                               /* frames since the level loop last ran */

static uint16_t lo16(int a) { return (uint16_t)(s_shown.low[a] | s_shown.low[a + 1] << 8); }
static uint16_t ram16(uint32_t a) { return (uint16_t)(g_ram[a] | g_ram[a + 1] << 8); }
static uint8_t rom88(uint16_t a) { return g_rom[0x080000 + a]; }
static uint16_t rom88w(unsigned a) { return (uint16_t)(rom88((uint16_t)a) | rom88((uint16_t)(a + 1)) << 8); }

static void on_built(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    if (s_pend.valid) s_shown = s_pend;         /* the NMI took it: $68 was 0 */
    memcpy(s_pend.low, g_ram, LOW);
    memcpy(s_pend.ids, g_ram + IDS, 256);
    s_pend.valid = 1;
}
static void on_wait(CpuState *c, uint32_t pc) { (void)c; (void)pc; s_age = 0; }

void Mq3ViewEndFrame(void)
{
    if (s_pend.valid && !g_ram[0x68]) { s_shown = s_pend; s_pend.valid = 0; }
    if (s_age < 1000) s_age++;
}
void Mq3ViewReset(void) { s_pend.valid = s_shown.valid = 0; }

void Mq3ViewOnRomLoaded(const uint8_t *rom, size_t size)
{
    (void)rom; (void)size;
    interp_bridge_add_pre_opcode_hook(0x80BDAB, on_built);
    interp_bridge_add_pre_opcode_hook(0x80BCC1, on_wait);
}

/* ---- Drawing, clipped to a pane --------------------------------------------- */
typedef struct { uint32_t *px; int stride, x0, x1, h, ox, oy; } Fb;   /* ox, oy: world to picture */

static void blend(const Fb *f, int x, int y, int w, int h, uint32_t col, int a)
{
    int x1 = x + w, y1 = y + h;
    if (x < f->x0) x = f->x0;
    if (y < 0) y = 0;
    if (x1 > f->x1) x1 = f->x1;
    if (y1 > f->h) y1 = f->h;
    for (int j = y; j < y1; j++)
        for (int i = x; i < x1; i++) {
            uint32_t *p = f->px + j * f->stride + i, o = 0xFF000000u;
            for (int s = 0; s < 24; s += 8) {
                int d = *p >> s & 255, c = col >> s & 255;
                o |= (uint32_t)(d + (c - d) * a / 256) << s;
            }
            *p = o;
        }
}
static void box(const Fb *f, int x, int y, int w, int h, uint32_t c)
{
    blend(f, x, y, w, 1, c, 256); blend(f, x, y + h - 1, w, 1, c, 256);
    blend(f, x, y, 1, h, c, 256); blend(f, x + w - 1, y, 1, h, c, 256);
}
static void cross(const Fb *f, int x, int y, int r, uint32_t c)
{
    blend(f, x - r, y, 2 * r + 1, 1, c, 256); blend(f, x, y - r, 1, 2 * r + 1, c, 256);
}

/* 3x5 hex digits, so a label fits a 16x16 block */
static void hex2(const Fb *f, int x, int y, int v, uint32_t c)
{
    static const uint16_t k[16] = {
        0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249,
        0x7BEF, 0x7BCF, 0x7BED, 0x6BAE, 0x7927, 0x6B6E, 0x79E7, 0x79E4,
    };
    blend(f, x - 1, y - 1, 9, 7, 0, 160);
    for (int d = 0; d < 2; d++)
        for (int i = 0; i < 15; i++)
            if (k[(d ? v : v >> 4) & 15] >> (14 - i) & 1) blend(f, x + d * 4 + i % 3, y + i / 3, 1, 1, c, 256);
}

static void text(const Fb *f, int x, int y, const char *s, uint32_t c)
{
    blend(f, x - 2, y - 2, (int)strlen(s) * 8 + 3, 11, 0, 170);
    snes_ovl_draw_text(f->px, f->stride, f->h, x, y, s, 0xFF000000u | c, 1);
}

static uint8_t block_kind(int x, int y)
{
    if (x < 0 || y < 0 || x >= 0x2000 || y >= 0x1800) return 0;
    uint32_t page = g_ram[0x3B00 + (y >> 8) * 32 + (x >> 8)];
    uint32_t a = 0x8000 + page * 0x200 + ((y & 0xF0) << 1 | (x & 0xF0) >> 3);
    return a < 0x1FFFF ? g_ram[0x4100 + (ram16(a) & 0xFFF)] : 0;
}

static void draw_tiles(const Fb *f)
{
    static const uint32_t col[8] = {
        0xB0B0B0, 0xFF4040, 0x40A0FF, 0xFFD040, 0x40FF80, 0xFF40FF, 0x40FFFF, 0xFF9040,
    };
    for (int sy = -(-f->oy & 15); sy < f->h; sy += 16)
        for (int sx = f->x0 - ((f->x0 - f->ox) & 15); sx < f->x1; sx += 16) {
            uint8_t k = block_kind(sx - f->ox, sy - f->oy);
            if (!k) continue;
            blend(f, sx, sy, 16, 16, col[k & 7], 80);
            box(f, sx, sy, 16, 16, col[k & 7]);
            hex2(f, sx + 5, sy + 5, k, 0xFFFFFF);
        }
}

static void body(const Fb *f, int o, uint32_t c, int live)
{
    int fixed = s_shown.low[o + 0x0A] && s_shown.low[o + 0x0A] < 0x80;     /* fixed on the screen */
    int x = lo16(o + 5) + (fixed ? -0x100 : f->ox);
    int y = lo16(o + 8) + (int16_t)lo16(o + 0x4C) + (fixed ? -0x100 : f->oy);
    int hw = lo16(o + 0x48), hh = lo16(o + 0x4A);
    if (hw > 128 || hh > 128) hw = hh = 0;
    if (hw && hh) {
        if (live) blend(f, x - hw, y - hh, hw * 2 + 1, hh * 2 + 1, c, 60);
        box(f, x - hw, y - hh, hw * 2 + 1, hh * 2 + 1, c);
    }
    cross(f, x, y, 2, c);
}

static void draw_bodies(const Fb *f)
{
    const uint8_t *r = s_shown.low;
    for (int o = 0x1900; o < 0x1A80; o += 0x20)
        if (r[o]) cross(f, lo16(o + 5) + f->ox, lo16(o + 8) + f->oy, 3, 0xC0C0C0);
    for (int o = 0x0600; o < 0x0A00; o += 0x80)
        if (r[o]) body(f, o, 0xC0C0C0, 0);
    for (int o = 0x0A00; o < 0x1600; o += 0x80)
        if (r[o]) {
            int live = !(r[o] & 0x1C) && !r[o + 0x40];
            body(f, o, live ? 0xFF3030 : 0x909090, live);
        }
    for (int p = 0; p < 2; p++) {
        int o = 0x0400 + p * 0x100;
        if (r[o]) body(f, o, p ? 0xFF80FF : 0x30FF30, !(r[o] & 0x1C) && !r[o + 0x41]);
    }
}

static void draw_camera(const Fb *f, const Mq3Pane *pane, int n, int fh)
{
    int y0 = lo16(0x1DD4), y1 = lo16(0x1DD6) + fh, x0 = lo16(0x1DD8), x1 = lo16(0x1DDA) + 256;
    const uint32_t lim = 0xFFE040;
    for (int x = (f->x0 - f->ox) & ~255; x + f->ox < f->x1; x += 256) blend(f, x + f->ox, 0, 1, f->h, 0x808080, 256);
    for (int y = -f->oy & ~255; y + f->oy < f->h; y += 256) blend(f, f->x0, y + f->oy, 256, 1, 0x808080, 256);
    blend(f, x0 + f->ox - 1, 0, 3, f->h, lim, 256);
    blend(f, x1 + f->ox - 1, 0, 3, f->h, lim, 256);
    blend(f, f->x0, y0 + f->oy - 1, 256, 3, lim, 256);
    blend(f, f->x0, y1 + f->oy - 1, 256, 3, lim, 256);
    for (int i = 0; i < n; i++)
        box(f, pane[i].camx + f->ox, pane[i].camy + f->oy, 256, fh, i ? 0xFF80FF : 0x40E0FF);
}

static void draw_map(const Fb *f, const Mq3Pane *pane, int n, int fw, int fh)
{
    int y0 = lo16(0x1DD4), y1 = lo16(0x1DD6) + fh, x0 = lo16(0x1DD8), x1 = lo16(0x1DDA) + 256;
    int lw = x1 - x0, lh = y1 - y0;
    if (lw < 1 || lh < 1) return;
    int mw = 96, mh = lh * mw / lw;
    if (mh > 64) { mh = 64; mw = lw * mh / lh; }
    if (mw < 6) mw = 6;
    if (mh < 6) mh = 6;
    int mx = fw - mw - 6, my = 54;
#define MX(v) (mx + ((v) - x0) * mw / lw)
#define MY(v) (my + ((v) - y0) * mh / lh)
    blend(f, mx - 1, my - 1, mw + 2, mh + 2, 0, 190);
    box(f, mx - 1, my - 1, mw + 2, mh + 2, 0xFFE040);
    for (int i = 0; i < n; i++)
        box(f, MX(pane[i].camx), MY(pane[i].camy), 256 * mw / lw + 1, fh * mh / lh + 1, i ? 0xFF80FF : 0x40E0FF);
    for (int p = 0; p < 2; p++)
        if (s_shown.low[0x400 + p * 0x100])
            blend(f, MX(lo16(0x405 + p * 0x100)) - 1, MY(lo16(0x408 + p * 0x100)) - 1, 3, 3, p ? 0xFF80FF : 0x30FF30, 256);
#undef MX
#undef MY
    char b[48];
    for (int i = 0; i < n; i++) {
        snprintf(b, sizeof b, "CAM%d %d,%d", i + 1, pane[i].camx, pane[i].camy);
        text(f, 4 + (n > 1 ? pane[i].x0 : 0), fh - 11, b, i ? 0xFF80FF : 0x40E0FF);
    }
    snprintf(b, sizeof b, "X %d-%d Y %d-%d", x0, x1 - 256, y0, y1 - fh);
    text(f, 4, fh - 23, b, 0xFFE040);
}

static int spawn_table(int *start)
{
    int room = s_shown.low[0x8E], end = 0x10000;
    if (!room || room > 0x4F) return 0;
    *start = rom88w(0xE6AC + room * 2);
    for (int r = 0; r < 0x50; r++) {
        int a = rom88w(0xE6AC + r * 2);
        if (a > *start && a < end) end = a;
    }
    int n = (end - *start) / 7;
    return n > 128 ? 128 : n;
}

static void draw_spawns(const Fb *f)
{
    int at, n = spawn_table(&at);
    unsigned skip = rom88w(0x8000 + s_shown.low[0x8C]) & 0xF000;
    for (int i = 0; i < n; i++, at += 7) {
        unsigned x = rom88w(at + 3), y = rom88w(at + 5);
        int sx = (int)(x & 0xFFF) + f->ox, sy = (int)(y & 0xFFF) + f->oy;
        uint32_t c = s_shown.ids[rom88((uint16_t)at)] ? 0x40FF40 : (x & skip) ? 0x905050 : 0xFFE040;
        box(f, sx - 3, sy - 3, 7, 7, c);
        hex2(f, sx - 3, sy - 12, rom88((uint16_t)(at + 1)), c);
    }
}

void Mq3ViewDraw(uint32_t *px, int stride, int fw, int fh, unsigned what)
{
    if (!s_shown.valid || s_age > 8 || !g_rom) return;
    Mq3Pane pane[2];
    int n = Mq3SplitPanes(pane);
    if (!n) {
        n = 1;
        pane[0] = (Mq3Pane){ 0, fw, 0, lo16(0x71), lo16(0x74) };
    }
    for (int i = 0; i < n; i++) {
        Fb f = { px, stride, pane[i].x0, pane[i].x0 + pane[i].w, fh,
                 pane[i].org - pane[i].camx, -pane[i].camy };
        if (what & MQ3_VIEW_TILES) draw_tiles(&f);
        if (what & MQ3_VIEW_CAMERA) draw_camera(&f, pane, n, fh);
        if (what & MQ3_VIEW_BODIES) draw_bodies(&f);
        if (what & MQ3_VIEW_SPAWNS) draw_spawns(&f);
    }
    Fb all = { px, stride, 0, fw, fh, 0, 0 };
    if (what & MQ3_VIEW_CAMERA) draw_map(&all, pane, n, fw, fh);
    if (what & MQ3_VIEW_SPAWNS) text(&all, 4, fh - 35, "YELLOW WAITS  GREEN USED", 0xC0C0C0);
}
