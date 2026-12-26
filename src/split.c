/* Split screen for the two-player game (mod "mq3.split").
 *
 * The game already has both players on screen, held together by one camera.
 * Here the camera splits when they walk apart: the left half of the picture
 * follows the player on the left, the right half the other one, and the two
 * halves join again when both fit one picture. At the joining distance the
 * halves show exactly what the single picture shows, so nothing jumps.
 *
 * How (addresses in docs/RE_NOTES.md):
 *  - Camera 2 is the game's own camera routine ($80:EE81) run a second time,
 *    in its "follow player 2" mode ($9C = 4) on a second copy of the camera
 *    variables; the first run uses "follow player 1" ($9C = 2).
 *  - Player 2's code runs with camera 2 in $71/$74, so the screen-edge limits
 *    are those of player 2's own picture. An enemy, shot or item gets the
 *    camera nearest to it, so it lives while either camera is near.
 *  - The spawner ($C1:F325) runs once more with camera 2.
 *  - The sprite build ($80:ADDD + $80:AEC1) runs once more for a second OAM.
 *  - After the field is drawn, the PPU draws it again from camera 2, with the
 *    tilemaps rebuilt around it from the level map in $7E, and the two
 *    pictures are put together under the one HUD.
 *  - The room's tiles and palettes that change along the way are camera 1's in
 *    VRAM; the other pictures get their own (src/regions.c).
 *  - Enemies that find no room for their tiles get it from us (src/blocks.c).
 * The extra passes are not charged to the emulated CPU (free passes), so the
 * game's speed does not change. With the split closed nothing is touched.
 *
 * Wide picture (mod "mq3.wide"): the picture is 256 + 2 * s_m wide. The game's
 * camera stays where it is; what is drawn is the window V .. V + width around
 * it, pushed back inside the room's camera limits, so nothing past the end of
 * the room shows and the game's own rules about its 256 pixels still hold.
 *  - The strips left and right of the game's picture come from two more draws,
 *    with the camera at V and at V + width - 256, each with its own sprite pass.
 *  - Enemies are made and removed ($C1:F4EC, $C1:F77A) by the wide window, and
 *    the spawner runs for its two ends too.
 *  - A room narrower than the picture, or a camera locked for a boss, gets black
 *    bars; they slide in and out.
 *  - With the split open each half is just wider: it still fits one 256 draw.
 *
 * One view per player (online, src/netstate.h; docs/NETPLAY.md): no halves. The
 * split is open whenever the room lets each player have a camera, near or far,
 * so nothing has to join, and each PC draws the whole wide picture of its own
 * player. Both PCs run everything for both cameras (the spawner and the sprite
 * pass for the two ends of each, too) and only end_frame asks whose PC it is.
 *
 * MQ3_SPLIT=0/1 and MQ3_WS=<pixels a side> override the mod switches,
 * MQ3_SPLIT_DBG=1 prints events. */
#include "split.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "beam_frame_driver.h"
#include "blocks.h"
#include "fill.h"
#include "common_cpu_infra.h"
#include "common_rtl.h"
#include "coop.h"
#include "cpu_state.h"
#include "mod_runtime.h"
#include "netstate.h"
#include "regions.h"
#include "snes/dma.h"
#include "snes/interp_bridge.h"
#include "snes/ppu.h"
#include "snes/snes.h"

#define PKG "mq3.split"
#define PKG_WIDE "mq3.wide"

enum {
    CAMX = 0x71, CAMY = 0x74, BG2X = 0x77, BG2Y = 0x7A,
    CAM_LEN = 12,               /* $71-$7C */
    CAMMODE = 0x9C,             /* 0 fixed, 2 P1, 4 P2, 6 both */
    SPAWN = 0xA0, SPAWN_LEN = 0x0F,
    P1 = 0x0400, P2 = 0x0500,
    BMINY = 0x1DD4, BMAXY = 0x1DD6, BMINX = 0x1DD8, BMAXX = 0x1DDA,
    OAMBUF = 0x0100, OAM_LEN = 0x300,   /* high table $0100-$011F, entries from $03FF down */
    RASTER = 0x2800, RASTER_LEN = 0x800,        /* raster effect tables, $7E:2800 */
    HUD_H = 48, W = 256, H = 224,
    M_MAX = 48, WMAX = W + 2 * M_MAX,   /* 16:9 is 46 a side */
    OPEN_MORE = 24, OPEN_Y = 120, CLOSE_Y = 80,
    CROSSED = 32,               /* players this far past each other change halves */
    LIM_KEEP = 0x97,            /* a script has set the limits; else they are those of the camera's page */
    LEFT_OUT = 8, BRING_BLINK = 90,     /* a player this far outside a shut room is brought in, and blinks */
    OPEN_FAR = 218, CLOSE_FAR = 206,    /* between the players: the game stops them at 225 */
    LIM_STEP = 4,
};

/* One built frame: what the next NMI puts on screen. */
typedef struct {
    uint8_t valid, split, right_is_p2;
    int16_t cam[2][4];          /* camera x, y, BG2 x, y */
    int16_t sx[2];              /* player's x in his camera's picture */
    uint8_t m;                  /* the margin it was built for */
    int16_t v, lo, hi;          /* wide picture: left edge, ends of the room */
    uint8_t raster2[RASTER_LEN];            /* the raster tables as camera 2 has them */
    uint8_t oam1[OAM_LEN], oam2[OAM_LEN];   /* cameras 1 and 2, or the left and right end */
} Built;

static struct {
    uint32_t magic;
    uint8_t open, right_is_p2;  /* the player in the right half */
    uint8_t sel;                /* 1 = camera 2 is in $71-$7C */
    uint8_t refill;             /* rebuild the tilemaps around the camera */
    uint8_t other[CAM_LEN];     /* the camera not in $71-$7C */
    uint8_t spawn2[SPAWN_LEN];
    uint8_t zone;               /* room the split was opened in */
    Built pend, shown;
    uint8_t lim_ok, ends_ok;    /* lo/hi and the spawner states below are set */
    int16_t lo, hi;             /* the room's limits, eased */
    uint8_t spawn_end[2][SPAWN_LEN];
    uint8_t raster2[RASTER_LEN];    /* camera 2's raster tables, where own2 is set: */
    uint8_t own2[RASTER_LEN];       /* some layers' places are added up in there */
} S;

/* One view per player: what camera 2 and the ends of both pictures need more.
 * Not in S, whose layout is that of the save states. */
static SIM_STATE struct {
    uint8_t lim_ok, ends_ok;
    int16_t lo, hi;             /* the room's limits for camera 2, eased */
    int16_t min, max;           /* the same as its last run left them */
    uint8_t spawn_end[2][SPAWN_LEN];
    struct {
        int16_t v, lo, hi;      /* camera 2's wide picture, as in Built */
        uint8_t oam[4][OAM_LEN];        /* left and right end of camera 1's, of camera 2's */
    } pend, shown;
} N;

static int s_on, s_split, s_dbg;
static int s_m;                 /* wide picture: pixels added a side */
static SIM_STATE int s_level, s_age;      /* a level is on screen; frames since its loop ran */
static int s_end;               /* extra pass for the left (0) or right (1) end; 2, 3 = camera 2's */
static SIM_STATE int s_phase;             /* 1 camera 1, 2 camera 2; 3 sprites 2; 4 spawner 2; 5 parallax after a jump;
                                 * 6 sprites and 7 spawner of the wide picture's ends */
static uint8_t s_snap[0x20000];
static SIM_STATE uint8_t s_mode;
static uint8_t s_bb, s_spawn1[SPAWN_LEN];
static uint32_t s_view1[W * H], s_view2[W * H], s_view3[W * H], s_view4[W * H], s_out[WMAX * H];
/* What an object put in the raster tables is from its turn, before the cameras
 * moved: then the cameras were this far apart. For the build now made, the one
 * waiting for the NMI and the one shown. */
static SIM_STATE struct { uint8_t on; int16_t d[2][2]; } s_wave[3];
static SIM_STATE int s_was_open;                  /* split since both players were last in one picture */
static SIM_STATE uint8_t s_raster0[RASTER_LEN];   /* before camera 1's run */
static SIM_STATE int s_hold;
static int s_views, s_near;

static inline uint16_t rd16(uint32_t a) { return (uint16_t)(g_ram[a] | g_ram[a + 1] << 8); }
static inline void wr16(uint32_t a, int v) { g_ram[a] = (uint8_t)v; g_ram[a + 1] = (uint8_t)(v >> 8); }
static inline int b16(const uint8_t *p) { return p[0] | p[1] << 8; }
static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ---- The wide window ----------------------------------------------------- */
static inline int wide(void) { return W + 2 * s_m; }
static inline int half(void) { return W / 2 + s_m; }

static int solo(void) { return s_split && Mq3Solo(); }
static int view_left(int k, int c);

/* The limits move at once when a boss locks the camera; the bars slide in from
 * the edges of the picture. (From the old limits, which can be a whole room
 * away, they would come in seconds after the fight has begun.) */
static void ease(int k, int c, int lo, int hi)
{
    int16_t *l = k ? &N.lo : &S.lo, *h = k ? &N.hi : &S.hi;
    uint8_t *ok = k ? &N.lim_ok : &S.lim_ok;
    hi += W;
    if (hi < lo + W || hi - lo > 0x2000) { lo = c; hi = c + W; }
    if (!*ok) { *l = (int16_t)lo; *h = (int16_t)hi; *ok = 1; }
    int v = view_left(k, c), e = v + wide();
    if (lo > *l && v > *l) *l = (int16_t)(v < lo ? v : lo);
    if (hi < *h && e < *h) *h = (int16_t)(e > hi ? e : hi);
    *l = (int16_t)(*l + clampi(lo - *l, -LIM_STEP, LIM_STEP));
    *h = (int16_t)(*h + clampi(hi - *h, -LIM_STEP, LIM_STEP));
    if (*l > c) *l = (int16_t)c;
    if (*h < c + W) *h = (int16_t)(c + W);
}
static void ease_limits(void) { ease(0, rd16(CAMX), rd16(BMINX), rd16(BMAXX)); }

/* Camera k (0 = the game's, 1 = camera 2) has a wide picture of its own. */
static int is_wide(int k) { return s_m && (k ? N.lim_ok : S.lim_ok) && (!S.open || solo()); }

/* Left edge of the wide picture for camera k at c. */
static int view_left(int k, int c)
{
    if (!is_wide(k)) return c - s_m;
    int lo = k ? N.lo : S.lo, hi = k ? N.hi : S.hi;
    if (hi - lo <= wide()) return lo - (wide() - (hi - lo)) / 2;
    return clampi(c - s_m, lo, hi - wide());
}

/* How far the wide picture goes past the game's: left (a) and right (b). */
static void view_ends(int k, int c, int *a, int *b)
{
    *a = *b = 0;
    if (!is_wide(k)) return;
    *a = clampi(c - view_left(k, c), 0, 2 * s_m);
    *b = 2 * s_m - *a;
}

/* ---- Free passes: CPU time the beam does not see ------------------------ */
static uint64_t s_fp_t0;
static void fp_begin(void)
{
    s_fp_t0 = g_cpu.master_cycles;
    snes_sync_master_clock(g_snes, g_cpu.master_cycles);
    snes_beam_hold(1);
    interp_bridge_set_master_deadline(0);
}
static void fp_end(void)
{
    if (g_cpu.master_cycles > s_fp_t0) g_cpu.master_cycles = s_fp_t0;
    snes_beam_hold(0);
    uint32_t to_vb = snes_master_clocks_until_line(g_snes, 225);
    interp_bridge_set_master_deadline(g_snes->beamMasterLast + (to_vb ? to_vb : 357368u));
}

/* ---- Which camera is in $71-$7C ----------------------------------------- */
static void sel(int k)
{
    if (!S.open) k = 0;
    if (S.sel == k) return;
    uint8_t t[CAM_LEN];
    memcpy(t, g_ram + CAMX, CAM_LEN);
    memcpy(g_ram + CAMX, S.other, CAM_LEN);
    memcpy(S.other, t, CAM_LEN);
    S.sel = (uint8_t)k;
}

static void sel_object(uint32_t obj)
{
    if (!S.open) return;
    int x = rd16(obj + 5), y = rd16(obj + 8), d[2];
    for (int k = 0; k < 2; k++) {
        const uint8_t *c = k == S.sel ? g_ram + CAMX : S.other;
        d[k] = abs(x - b16(c) - W / 2) + abs(y - b16(c + 3) - H / 2);
    }
    sel(d[1] < d[0]);
}

/* ---- Tilemaps from the level map ----------------------------------------
 * Page map $7E:3B00 (BG1) / $7E:3E00 (BG2), 32 pages a row; a page is 16x16
 * block ids at $7E:8000 + page * $200; a block is 4 tile words at
 * $7E:5000 + id * 8: top left, top right, bottom left, bottom right. */
static int s_extend;             /* go on past the ends of the far layer */

/* The far layer's map is only as long as the game's picture needs. Its pages
 * repeat (one or two in a row, or all of them), so past an end they just go on: the wide picture
 * shows some of that, and so do foreground lines that scroll faster. */
static uint32_t map_page(uint32_t pages, int x, int y)
{
    const uint8_t *row = g_ram + pages + y * 32;
    if (row[x] || !s_extend) return row[x];
    int a = 0, b = 31;
    while (a < 32 && !row[a]) a++;
    while (b > a && !row[b]) b--;
    if (a >= 32 || (x > a && x < b)) return 0;
    for (int k = 1; k <= 2 && a + k <= b; k++) {
        int same = x < a ? row[a] == row[a + k] : row[b] == row[b - k];
        if (same && b - a > k) same = x < a ? row[a + 1] == row[a + 1 + k > b ? b : a + 1 + k] : row[b - 1] == row[b - 1 - k < a ? a : b - 1 - k];
        if (!same) continue;
        while (x < a) x += k;
        while (x > b) x -= k;
        return row[x];
    }
    int all = b - a + 1;        /* no such pair: start over */
    return row[a + ((x - a) % all + all) % all];
}

static uint16_t map_tile(uint32_t pages, int px, int py)
{
    uint32_t page = map_page(pages, px >> 8, py >> 8);
    uint32_t blk = rd16((0x8000 + page * 0x200 + ((py & 0xF0) | (px >> 4 & 15)) * 2) & 0xFFFF);
    return rd16((0x5000 + blk * 8 + (px & 8 ? 2 : 0) + (py & 8 ? 4 : 0)) & 0xFFFF);
}

static uint32_t map_vram(int bg, int px, int py)
{
    int tx = (px >> 3) & 63, ty = (py >> 3) & 31;
    return (((g_ppu->bgXsc[bg] & 0xFC) << 8) + ty * 32 + (tx & 31) + (tx & 32 ? 0x400 : 0)) & 0x7FFF;
}

/* Tiles of the picture at cx, cy that are not the level map's (every step-th). */
static int tile_errors(int bg, uint32_t pages, int cx, int cy, int step, int *bx, int *by)
{
    int bad = 0;
    for (int py = cy & ~7; py < cy + H; py += 8 * step)
        for (int px = cx & ~7; px < cx + W; px += 8 * step)
            if (px < 0 || py < 0 || g_ppu->vram[map_vram(bg, px, py)] != map_tile(pages, px, py)) { if (!bad++) { *bx = px; *by = py; } }
    return bad;
}

/* BG2 shows the level's far layer, or in some rooms something put there by
 * hand (a boss): then it stays as it is. */
static int bg2_is_map(int x, int y)
{
    int a, b;
    return tile_errors(1, 0x3E00, x, y, 3, &a, &b) < 40;         /* of ~110 */
}

/* MQ3_SPLIT_DBG: camera 1's picture against the level map. */
static void check_tilemap(const int16_t *cam)
{
    int x, y, n;
    if ((n = tile_errors(0, 0x3B00, cam[0], cam[1], 1, &x, &y)))
        fprintf(stderr, "tiles: f=%u BG1 bad=%d first=%d,%d cam=%d,%d open=%d\n", snes_frame_counter, n, x, y, cam[0], cam[1], S.open);
    if ((n = tile_errors(1, 0x3E00, cam[2], cam[3], 1, &x, &y)))
        fprintf(stderr, "tile2: f=%u BG2 bad=%d first=%d,%d cam=%d,%d open=%d\n", snes_frame_counter, n, x, y, cam[2], cam[3], S.open);
}

static void fill_tilemap(int bg, uint32_t pages, int cx, int cy)
{
    int x0 = (cx - 128) & ~15, y0 = (cy - 16) & ~15;   /* whole blocks, as the streamer */
    s_extend = bg == 1;
    for (int r = 0; r < 32; r++) {
        int py = y0 + r * 8;
        for (int c = 0; c < 64; c++) {
            int px = x0 + c * 8;
            if (px < 0 || py < 0 || px > 0x1FFF || py > 0x17FF) continue;
            g_ppu->vram[map_vram(bg, px, py)] = map_tile(pages, px, py);
        }
    }
    s_extend = 0;
}

static SIM_STATE int s_bg2map;

/* The game adds one column or row as the camera crosses a block; after a
 * camera jump the whole map is put in place, and the streamer told so. */
static void refill_now(void)
{
    int x = rd16(CAMX), y = rd16(CAMY);
    fill_tilemap(0, 0x3B00, x, y);
    g_ram[0x1DE8] = x & 0x10; g_ram[0x1DE9] = y & 0x10;
    wr16(0x1DEE, x); wr16(0x1DF0, y);
    if (s_bg2map) fill_tilemap(1, 0x3E00, rd16(BG2X), rd16(BG2Y));
    g_ram[0x1DF4] = g_ram[BG2X] & 0x10; g_ram[0x1DF5] = g_ram[BG2Y] & 0x10;
    wr16(0x1DFA, rd16(BG2X)); wr16(0x1DFC, rd16(BG2Y));
    Mq3RegionsScan();
    Mq3RegionsTiles(x, y);
    S.refill = 0;
    s_hold = 2;                 /* the old scroll stays until the next NMI */
}

/* ---- Open and close ------------------------------------------------------ */
/* In play; a dying one shows in the camera mode, which turns to the other. */
static int player_ok(uint32_t p) { return g_ram[p] != 0; }

/* Left edge of the half picture centred on player p, inside the room. */
static int half_x(uint32_t p) { return clampi(rd16(p + 5) - half() / 2, rd16(BMINX), rd16(BMAXX) + W - half()); }
static int want_y(uint32_t p) { return clampi(rd16(p + 8) - 0x80, rd16(BMINY), rd16(BMAXY)); }
/* The limits belong to the page a camera is on ($80:FABF), so in a room with
 * corners or steps the two cameras have different ones: each player's place
 * from those of their own camera. m = the RAM after that camera's run. */
static int half_x_in(const uint8_t *m, uint32_t p) { return clampi(rd16(p + 5) - half() / 2, b16(m + BMINX), b16(m + BMAXX) + W - half()); }
static int want_y_in(const uint8_t *m, uint32_t p) { return clampi(rd16(p + 8) - 0x80, b16(m + BMINY), b16(m + BMAXY)); }

/* Left edges in the room of the left and the right half, for the cameras c and
 * the players at x. Each is centred on its player as far as its camera's
 * picture goes. At the end of a room the halves would show a part twice; when
 * the players are far apart they are put side by side, like the undivided wide
 * picture, so there it opens and closes without a jump. */
static void halves(const int c[2], const int x[2], int o[2])
{
    const int h = half(), room = W - h, edge = 24;
    for (int i = 0; i < 2; i++) o[i] = c[i] + clampi(x[i] - c[i] - h / 2, 0, room);
    int twice = clampi(o[0] + h - o[1], 0, clampi((x[1] - x[0] - (CLOSE_FAR - 24)) * 2, 0, h));
    int k = clampi((c[1] + room < x[1] - edge ? c[1] + room : x[1] - edge) - o[1], 0, twice);
    o[1] += k;
    twice -= k;
    int lo = x[0] + edge - h > c[0] ? x[0] + edge - h : c[0];
    o[0] -= clampi(o[0] - lo, 0, twice);
}

static void set_open(int on, const char *why)
{
    if (s_dbg) fprintf(stderr, "split: f=%u %s (%s) p1=%d,%d p2=%d,%d cam=%d,%d other=%d,%d\n", snes_frame_counter,
                       on ? "open" : "close", why, rd16(P1 + 5), rd16(P1 + 8), rd16(P2 + 5), rd16(P2 + 8),
                       rd16(CAMX), rd16(CAMY), b16(S.other), b16(S.other + 3));
    S.open = (uint8_t)on;
}

static void close_to(int x, int y, const char *why)
{
    sel(0);
    set_open(0, why);
    wr16(CAMX, clampi(x, rd16(BMINX), rd16(BMAXX)));
    wr16(CAMY, clampi(y, rd16(BMINY), rd16(BMAXY)));
    S.refill = 1;
}

/* Before the main loop's camera update. */
/* The room shut its camera in on one picture, as every boss does: script waits
 * for $71 to pass a place, then makes the limits equal. The game takes it that
 * both players are there, for one camera holds them together. */
static int locked_x(void) { return rd16(BMINX) == rd16(BMAXX); }
static int locked(void) { return locked_x() && rd16(BMINY) == rd16(BMAXY); }
static int outside(uint32_t p)
{
    int x = rd16(p + 5) - rd16(BMINX);
    return x < -LEFT_OUT || x > W + LEFT_OUT;
}
/* A script set limits player p is not in: one camera started it (room 9, the
 * way up that scrolls by itself) and it takes the other one along. */
static int cut_off(uint32_t p)
{
    int x = rd16(p + 5);
    return x < rd16(BMINX) - LEFT_OUT || x > rd16(BMAXX) + W + LEFT_OUT;
}
/* Player p was left behind by the split: put them with the other one. */
static void bring(uint32_t p)
{
    uint32_t to = p == P1 ? P2 : P1;
    if (s_dbg) fprintf(stderr, "split: f=%u player %d brought from %d,%d to %d,%d\n", snes_frame_counter, p == P2 ? 2 : 1,
                       rd16(p + 5), rd16(p + 8), rd16(to + 5), rd16(to + 8));
    wr16(p + 5, rd16(to + 5));
    wr16(p + 8, rd16(to + 8));
    wr16(p + 0x20, 0);
    if (g_ram[p + 0x1A] < BRING_BLINK) g_ram[p + 0x1A] = BRING_BLINK;
}

static void on_camera(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    if (s_phase == 2 || s_phase == 5) return;
    { static int lo = -1, hi; if (lo < 0) { const char *t = getenv("MQ3_TRACE"); lo = 0; if (t) sscanf(t, "%d-%d", &lo, &hi); }
      if (hi && (int)snes_frame_counter >= lo && (int)snes_frame_counter <= hi)
        fprintf(stderr, "tr: f=%u ph=%d sel=%d open=%d mode=%d,%d b9=%d bb=%d 96=%02x cam=%d,%d bg2=%d,%d prev=%d,%d o=%d,%d obg2=%d p=%02x,%02x\n", snes_frame_counter, s_phase, S.sel, S.open, g_ram[CAMMODE], g_ram[0x9D], g_ram[0xB9], g_ram[0xBB], g_ram[0x96],
                rd16(CAMX), rd16(CAMY), rd16(BG2X), rd16(BG2Y), rd16(0x1DD0), rd16(0x1DD2), b16(S.other), b16(S.other + 3), b16(S.other + 6), g_ram[P1 + 0x2A], g_ram[P2 + 0x2A]); }
    if (s_dbg && snes_frame_counter % 10 == 0)
        for (uint32_t p = P1; p <= P2; p += 0x100)
            fprintf(stderr, "pl%d f=%u xy=%d,%d f0=%02x vis=%d away=%d hid=%d,%d st=%02x scr=%d,%d t6c=%02x hp=%02x%02x mode=%d cam=%d,%d sel=%d\n", p == P2 ? 2 : 1, snes_frame_counter,
                    rd16(p + 5), rd16(p + 8), g_ram[p], g_ram[p + 1], g_ram[p + 0x17], g_ram[p + 0x19], g_ram[p + 0x1A], g_ram[p + 0x2A],
                    (int16_t)rd16(p + 0x1C), (int16_t)rd16(p + 0x1E), g_ram[p + 0x6C], g_ram[p + 0x86], g_ram[p + 0x9A], g_ram[CAMMODE], rd16(CAMX), rd16(CAMY), S.sel);
    sel(0);
    if (S.refill) refill_now();
    int mode = g_ram[CAMMODE];
    int can = s_split && mode == 6 && player_ok(P1) && player_ok(P2) && !g_ram[0xBB] && !(g_ram[0x96] & 0x80);   /* $BB: the room moves the camera */
    if (S.open && (!can || S.zone != g_ram[0x8E])) {
        /* one of them left: the picture stays with the other */
        if (mode == 4) {
            sel(1);
            memcpy(g_ram + SPAWN, S.spawn2, SPAWN_LEN);
            if (solo() && N.lim_ok) { S.lo = N.lo; S.hi = N.hi; }
            if (solo() && N.ends_ok) memcpy(S.spawn_end, N.spawn_end, sizeof S.spawn_end);
        }
        S.sel = 0;
        close_to(rd16(CAMX), rd16(CAMY), mode == 4 ? "follow P2" : mode == 2 ? "follow P1" : "one player");
        wr16(0x1DD0, rd16(CAMX)); wr16(0x1DD2, rd16(CAMY));
        refill_now();
    }
    if (g_ram[0xB9] || g_ram[0xBB]) return;
    if (S.open) s_was_open = 1;
    if (s_was_open && can && (locked_x() || g_ram[LIM_KEEP])) {
        int o1 = cut_off(P1), o2 = cut_off(P2), was = rd16(CAMX), wasy = rd16(CAMY);
        if (o1 && !o2) {
            if (S.open) { sel(1); memcpy(g_ram + SPAWN, S.spawn2, SPAWN_LEN); S.sel = 0; was = rd16(CAMX); wasy = rd16(CAMY); }
            bring(P1);
        }
        if (o2 && !o1) bring(P2);
        if (S.open && (locked() || o1 != o2)) {
            wr16(0x1DD0, was); wr16(0x1DD2, wasy);
            close_to(was, wasy, "room shut in");
            s_bb = g_ram[0xBB];         /* only the far layer's part, as in on_camera_done */
            g_ram[0xBB] = 1;
            s_phase = 5;
            fp_begin();
            s_was_open = 0;
            return;
        }
    }
    if (!S.open && can) {
        if (!outside(P1) && !outside(P2)) s_was_open = 0;
        int r2 = rd16(P2 + 5) >= rd16(P1 + 5);
        int dx = r2 ? half_x(P2) - half_x(P1) : half_x(P1) - half_x(P2);
        int dy = abs(want_y(P2) - want_y(P1));
        /* a boss fight stays on one picture: its far layer is the boss */
        /* at the end of a room dx stays small, and the game lets them go no further */
        int far = s_m && abs(rd16(P2 + 5) - rd16(P1 + 5)) >= OPEN_FAR && rd16(BMAXX) - rd16(BMINX) >= 2 * s_m && rd16(BMAXX) < 0x2000;
        int parted = dx >= half() + OPEN_MORE || dy >= OPEN_Y || far;
        if (solo()) parted = !locked_x() && !g_ram[LIM_KEEP];   /* a camera each wherever the room allows it */
        if (parted && bg2_is_map(rd16(BG2X), rd16(BG2Y))) {
            memcpy(S.other, g_ram + CAMX, CAM_LEN);
            memcpy(S.spawn2, g_ram + SPAWN, SPAWN_LEN);
            memset(S.own2, 0, sizeof S.own2);
            memcpy(S.raster2, g_ram + RASTER, RASTER_LEN);
            S.right_is_p2 = (uint8_t)r2;
            S.zone = g_ram[0x8E];
            N.lim_ok = S.lim_ok; N.lo = S.lo; N.hi = S.hi;
            N.min = (int16_t)rd16(BMINX); N.max = (int16_t)rd16(BMAXX);
            N.ends_ok = 0;
            set_open(1, solo() ? "a view each" : dx >= half() + OPEN_MORE ? "x" : far ? "far" : "y");
        }
    }
    if (!S.open) return;
    int past = S.right_is_p2 ? rd16(P1 + 5) - rd16(P2 + 5) : rd16(P2 + 5) - rd16(P1 + 5);
    if (past >= CROSSED) {      /* they passed each other at different heights */
        S.right_is_p2 = !S.right_is_p2;
        if (s_dbg) fprintf(stderr, "split: f=%u halves changed\n", snes_frame_counter);
    }
    s_mode = (uint8_t)mode;
    memcpy(s_raster0, g_ram + RASTER, RASTER_LEN);
    g_ram[CAMMODE] = 2;
    s_phase = 1;
}

/* In the camera routine, before the far layer follows the step: when the
 * players are near again, camera 2 goes to camera 1's height. */
static void on_camera_step(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    if (s_phase != 2 || solo()) return;     /* two whole views never join */
    uint32_t l = S.right_is_p2 ? P1 : P2, r = S.right_is_p2 ? P2 : P1;
    const uint8_t *ml = l == P1 ? s_snap : g_ram, *mr = r == P1 ? s_snap : g_ram;      /* s_snap: camera 1's run */
    s_near = half_x_in(mr, r) - half_x_in(ml, l) <= half() && abs(rd16(P2 + 5) - rd16(P1 + 5)) <= CLOSE_FAR
        && abs(want_y_in(g_ram, P2) - want_y_in(s_snap, P1)) <= CLOSE_Y;
    int old = rd16(0x1DD2);
    if (s_near) wr16(CAMY, clampi(b16(s_snap + CAMY), old - 3, old + 3));
}

static void on_camera_done(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    if (s_phase == 1) {
        g_ram[CAMMODE] = s_mode;
        memcpy(s_snap, g_ram, sizeof s_snap);
        memcpy(g_ram + CAMX, S.other, CAM_LEN);
        for (int i = 0; i < RASTER_LEN; i++)        /* what the camera's run changes, with the other byte of a word */
            if (g_ram[RASTER + i] != s_raster0[i])
                S.own2[i ? i - 1 : 0] = S.own2[i] = S.own2[i < RASTER_LEN - 1 ? i + 1 : i] = 1;
        for (int i = 0; i < RASTER_LEN; i++) if (S.own2[i]) g_ram[RASTER + i] = S.raster2[i];
        g_ram[CAMMODE] = 4;
        s_near = 0;
        s_phase = 2;
        fp_begin();
        interp_bridge_pre_opcode_redirect(0x80BD28);
        return;
    }
    if (s_phase == 5) {
        fp_end();
        s_phase = 0;
        g_ram[0xBB] = s_bb;
        wr16(0x1DD0, rd16(CAMX)); wr16(0x1DD2, rd16(CAMY));
        refill_now();
        return;
    }
    if (s_phase != 2) return;
    fp_end();
    s_phase = 0;
    memcpy(S.other, g_ram + CAMX, CAM_LEN);
    memcpy(S.raster2, g_ram + RASTER, RASTER_LEN);
    N.min = (int16_t)rd16(BMINX); N.max = (int16_t)rd16(BMAXX);
    memcpy(g_ram, s_snap, sizeof s_snap);

    /* near again, and at the same height: join them */
    if (!s_near) return;
    uint32_t l = S.right_is_p2 ? P1 : P2, r = S.right_is_p2 ? P2 : P1;
    const uint8_t *cl = S.right_is_p2 ? g_ram + CAMX : S.other, *cr = S.right_is_p2 ? S.other : g_ram + CAMX;
    int y1 = rd16(CAMY), y2 = b16(S.other + 3);
    const int c2[2] = { b16(cl), b16(cr) }, x2[2] = { rd16(l + 5), rd16(r + 5) };
    int o[2];
    halves(c2, x2, o);
    int hl = o[0], hr = o[1];
    if (y2 != y1 || hr - hl > half() + 8) return;
    wr16(0x1DD0, rd16(CAMX)); wr16(0x1DD2, rd16(CAMY));
    close_to(abs(hr - hl - half()) <= 8 ? hl + s_m : (rd16(P1 + 5) + rd16(P2 + 5)) / 2 - W / 2, y1, "near");
    /* The far layer moves by the camera's step ($71 - $1DD0), added up frame by
     * frame: let the game's routine add this jump too ($BB = that part only). */
    s_bb = g_ram[0xBB];
    g_ram[0xBB] = 1;
    s_phase = 5;
    fp_begin();
    interp_bridge_pre_opcode_redirect(0x80BD28);
}

/* The game's other camera calls (room start, cutscenes, transitions). */
static void on_other_camera(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    if (!S.open) return;
    sel(0);
    set_open(0, "other camera");
}

/* ---- Turns --------------------------------------------------------------- */
static void on_turn_p2(CpuState *c, uint32_t pc) { (void)c; (void)pc; sel(1); }
static void on_turn_1(CpuState *c, uint32_t pc) { (void)c; (void)pc; sel(0); }
static void grab_cam(int16_t o[4], const uint8_t *c);
static void on_turn_dp(CpuState *c, uint32_t pc) {
    (void)pc;
    if (c->D < 0x600) return;
    /* VRAM and the raster tables ($7E:2800) are camera 1's; shift_line makes camera 2's lines from them */
    if (S.open && Mq3RegionsIsRaster(c->D)) {
        int16_t a[4], b[4];
        sel(0);
        grab_cam(a, g_ram + CAMX);
        grab_cam(b, S.other);
        s_wave[0].on = 1;
        for (int i = 0; i < 4; i++) s_wave[0].d[i / 2][i % 2] = (int16_t)(b[i] - a[i]);
    } else if (S.open && Mq3RegionsIsWatcher(c->D)) sel(0);
    else sel_object(c->D);
}
static void on_turn_x(CpuState *c, uint32_t pc) { (void)pc; sel_object(c->X); }

/* ---- Spawner ------------------------------------------------------------- */
static SIM_STATE int s_sweep;
static int s_cam;               /* the game's camera during a pass for an end */

static uint8_t *end_state(int k) { return k < 2 ? S.spawn_end[k] : N.spawn_end[k - 2]; }

static void spawn_end(int k)
{
    int a, b;
    if (k >= 2) sel(1);
    s_cam = rd16(CAMX);
    view_ends(k >> 1, s_cam, &a, &b);
    uint8_t *ok = k < 2 ? &S.ends_ok : &N.ends_ok;
    if (!*ok) {
        for (int i = 0; i < 2; i++) memcpy(end_state(k & 2 | i), k < 2 ? g_ram + SPAWN : S.spawn2, SPAWN_LEN);
        *ok = 1;
    }
    memcpy(s_spawn1, g_ram + SPAWN, SPAWN_LEN);
    memcpy(g_ram + SPAWN, end_state(k), SPAWN_LEN);
    wr16(CAMX, k & 1 ? s_cam + b : s_cam - a);
    s_end = k;
    s_phase = 7;
    fp_begin();
    interp_bridge_pre_opcode_redirect(0x80BE26);
}

/* An entry is used when it is just outside the picture: X - $11F >= camera on
 * the right ($C1:F4EC), X + $20 < camera on the left ($C1:F4F9). */
static void on_spawn_edge(CpuState *c, uint32_t pc)
{
    int a, b, now = rd16(CAMX), cam = s_phase == 7 ? s_cam : now;
    if (s_sweep) return;        /* the room's first spawn: the sweep brings them in */
    view_ends(S.sel, cam, &a, &b);
    if (!(a | b)) return;
    int v = (int16_t)c->A + ((pc & 0xFFFF) == 0xF4EC ? now - (cam + b) : now - (cam - a));
    c->A = (uint16_t)(v < 0 ? 0 : v);
}

/* An object is removed when camera + k - X is not in 0 .. range ($C1:F77A,
 * $C1:F7C0): the range grows by both ends. */
static void on_far_away(CpuState *c, uint32_t pc)
{
    int a, b;
    view_ends(S.sel, rd16(CAMX), &a, &b);
    if (!(a | b)) return;
    int range = (pc & 0xFFFF) == 0xF77A ? 0x1A0 : g_rom[0x09B745 + c->X] | g_rom[0x09B746 + c->X] << 8;
    c->A = (uint16_t)(c->A + b) < range + a + b ? 0 : 0xFFFF;
}

/* The first spawn of a room, a sweep of the camera over it. */
static void on_room_spawn(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    S.lim_ok = S.ends_ok = 0;
    s_sweep = 1;
    ease_limits();
}

static void on_spawned(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    if (s_phase == 4) {
        fp_end();
        s_phase = 0;
        memcpy(S.spawn2, g_ram + SPAWN, SPAWN_LEN);
        memcpy(g_ram + SPAWN, s_spawn1, SPAWN_LEN);
        sel(0);
        if (is_wide(0)) spawn_end(0);
        return;
    }
    if (s_phase == 7) {
        fp_end();
        s_phase = 0;
        memcpy(end_state(s_end), g_ram + SPAWN, SPAWN_LEN);
        memcpy(g_ram + SPAWN, s_spawn1, SPAWN_LEN);
        wr16(CAMX, s_cam);
        sel(0);
        if (s_end < (S.open ? 3 : 1)) spawn_end(s_end + 1);
        return;
    }
    if (s_phase) return;
    if (!S.open) { if (s_m && S.lim_ok) spawn_end(0); return; }
    memcpy(s_spawn1, g_ram + SPAWN, SPAWN_LEN);
    memcpy(g_ram + SPAWN, S.spawn2, SPAWN_LEN);
    sel(1);
    s_phase = 4;
    fp_begin();
    interp_bridge_pre_opcode_redirect(0x80BE26);
}

/* ---- Sprites ------------------------------------------------------------- */
static void grab_cam(int16_t o[4], const uint8_t *c)
{
    o[0] = (int16_t)b16(c); o[1] = (int16_t)b16(c + 3);
    o[2] = (int16_t)b16(c + 6); o[3] = (int16_t)b16(c + 9);
}

/* +$0A: 1-$7F = the place is on the screen; from $80 it is in the room, with an
 * offset (a player on some floors, among others). */
static int on_glass(const uint8_t *o) { return o[0x0A] && o[0x0A] < 0x80; }

/* What the two sprite passes leave in the objects. The build also runs an
 * object's own drawing counters (the blink after a hit, +$1A), so an object
 * seen only by camera 2 takes its whole record from that pass. Player 2's
 * screen place (+$1C/+$1E) is always the one in player 2's picture. */
static void merge_seen(const uint8_t *v2, int ends)
{
    for (uint32_t o = P1; o < 0x1A40; o += o < 0x600 ? 0x100 : o < 0x1900 ? 0x80 : 0x20) {
        uint32_t len = o < 0x1900 ? 0x80 : 0x20;
        if (!g_ram[o] || on_glass(g_ram + o)) continue;
        if (v2[o + 1] && !g_ram[o + 1]) {
            uint8_t away = (uint8_t)(g_ram[o + 0x17] - 1);   /* camera 1's pass counted it as away */
            uint8_t place[4];
            memcpy(place, g_ram + o + 0x1C, 4);
            memcpy(g_ram + o, v2 + o, len);
            g_ram[o + 0x17] = away;
            if (ends && o < 0x1900) memcpy(g_ram + o + 0x1C, place, 4);  /* its place in the game's own picture */
        } else if (o == P2 && !ends) memcpy(g_ram + o + 0x1C, v2 + o + 0x1C, 4);
    }
}

/* A sprite pass for one end of the wide picture; what is fixed on the screen
 * ($0A) moves against the camera, so it stays where it is. */
static void sprites_end(int k)
{
    int a, b;
    memcpy(s_snap, g_ram, sizeof s_snap);
    if (k >= 2) memcpy(g_ram + CAMX, S.other, CAM_LEN);
    view_ends(k >> 1, rd16(CAMX), &a, &b);
    int d = k & 1 ? b : -a;
    wr16(CAMX, rd16(CAMX) + d);
    for (uint32_t o = P1; o < 0x1A40; o += o < 0x600 ? 0x100 : o < 0x1900 ? 0x80 : 0x20)
        if (g_ram[o] && on_glass(g_ram + o)) wr16(o + 5, rd16(o + 5) - d);
    s_end = k;
    s_phase = 6;
    fp_begin();
    interp_bridge_pre_opcode_redirect(0x80BD8F);
}

static void show_built(void)
{
    S.shown = S.pend;
    N.shown = N.pend;
    s_wave[2] = s_wave[1];
    Mq3BlocksShown();
}

static void on_loop_top(CpuState *c, uint32_t pc) { (void)c; (void)pc; s_age = s_sweep = 0; }

static void on_built(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    if (s_phase == 6) {
        static uint8_t v2[0x2000];
        fp_end();
        s_phase = 0;
        memcpy(v2, g_ram, sizeof v2);
        memcpy(g_ram, s_snap, sizeof s_snap);
        Mq3BlocksBuilt(S.open ? MQ3_VIEW_ENDS + s_end : s_end ? MQ3_VIEW_B : MQ3_VIEW_A, v2 + OAMBUF);
        memcpy(S.open ? N.pend.oam[s_end] : s_end ? S.pend.oam2 : S.pend.oam1, v2 + OAMBUF, OAM_LEN);
        merge_seen(v2, 1);
        if (s_end < (S.open ? 3 : 1)) sprites_end(s_end + 1);
        return;
    }
    if (s_phase == 3) {
        static uint8_t v2[0x2000];
        fp_end();
        s_phase = 0;
        memcpy(v2, g_ram, sizeof v2);
        memcpy(g_ram, s_snap, sizeof s_snap);
        Mq3BlocksBuilt(MQ3_VIEW_B, v2 + OAMBUF);
        memcpy(S.pend.oam2, v2 + OAMBUF, OAM_LEN);
        merge_seen(v2, 0);
        if (is_wide(0)) sprites_end(0);
        return;
    }
    if (s_phase) return;
    if (S.pend.valid) show_built();     /* the NMI took it: $68 was 0 */
    Mq3BlocksUploads();
    Mq3BlocksBuilt(MQ3_VIEW_GAME, g_ram + OAMBUF);
    S.pend.valid = 1;
    S.pend.split = S.open;
    s_wave[1] = s_wave[0];
    s_wave[0].on = 0;
    sel(0);
    grab_cam(S.pend.cam[0], g_ram + CAMX);
    s_level = 1;
    ease_limits();
    S.pend.m = (uint8_t)s_m;
    S.pend.v = (int16_t)view_left(0, rd16(CAMX));
    S.pend.lo = S.lo; S.pend.hi = S.hi;
    if (!S.open) { if (s_m) sprites_end(0); return; }
    S.pend.right_is_p2 = S.right_is_p2;
    if (solo()) {
        ease(1, b16(S.other), (uint16_t)N.min, (uint16_t)N.max);
        N.pend.v = (int16_t)view_left(1, b16(S.other));
        N.pend.lo = N.lo; N.pend.hi = N.hi;
    }
    for (int i = 0; i < RASTER_LEN; i++) S.pend.raster2[i] = S.own2[i] ? S.raster2[i] : g_ram[RASTER + i];
    grab_cam(S.pend.cam[1], S.other);
    S.pend.sx[0] = (int16_t)(rd16(P1 + 5) - S.pend.cam[0][0]);
    S.pend.sx[1] = (int16_t)(rd16(P2 + 5) - S.pend.cam[1][0]);
    memcpy(S.pend.oam1, g_ram + OAMBUF, OAM_LEN);
    memcpy(s_snap, g_ram, sizeof s_snap);
    memcpy(g_ram + CAMX, S.other, CAM_LEN);
    s_phase = 3;
    fp_begin();
    interp_bridge_pre_opcode_redirect(0x80BD8F);
}

static void load_oam(const uint8_t *b)
{
    for (int i = 0; i < 0x100; i++) g_ppu->oam[i] = (uint16_t)(b[0x2FF - i * 2] | b[0x2FE - i * 2] << 8);
    memcpy(g_ppu->highOam, b, 0x20);
}

/* A block changed in the level map is also queued for VRAM ($7E:2F80), after a
 * test of its height only: the stock camera is always near. The tilemap holds
 * the part around camera 1, so with the split open a block outside it is left
 * out (the streamer brings it from the map when the camera gets there). */
static void on_block_queue(CpuState *c, uint32_t pc)
{
    static const uint32_t k[4][3] = {     /* test, queue it, leave it out */
        { 0x7E3F, 0xC17E53, 0xC17DE0 }, { 0x7FD2, 0xC17FE6, 0xC17F73 },
        { 0x8A0B, 0x818A1D, 0x818A30 }, { 0x903C, 0x81904E, 0x819065 } };
    if (!S.open) return;
    const uint8_t *cam = S.sel ? S.other : g_ram + CAMX;
    int x = rd16((uint32_t)c->D + 0x38) & ~15, y = rd16((uint32_t)c->D + 0x3A) & ~15;
    int near = x > b16(cam) - 32 && x < b16(cam) + W + 32 && y > b16(cam + 3) - 32 && y < b16(cam + 3) + 240;
    for (int i = 0; i < 4; i++) if (k[i][0] == (pc & 0xFFFF)) interp_bridge_pre_opcode_redirect(k[i][near ? 1 : 2]);
}

/* Dev aid: MQ3_ROOM=n starts the game in room n. */
static void on_first_room(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    static SIM_STATE int done;
    if (done++) return;
    g_ram[0x8E] = g_ram[0xBC] = (uint8_t)atoi(getenv("MQ3_ROOM"));
}

/* ---- The second picture -------------------------------------------------- */
static uint8_t s_mask;
static int s_d[3][2];                        /* BG1, BG2, BG3: moved by this */

/* The registers of one line, moved for the camera drawn, and put back after it
 * (the raster writes the game's own values in between). */
typedef struct { uint16_t h[3], v[3]; uint8_t w[4]; } LineRegs;
static LineRegs s_line1[H + 1];              /* camera 1's */

static int s_side;                           /* the whole picture moved sideways by this */

static uint8_t win_edge(int x, int d, int end) { return (uint8_t)(x == end ? end : clampi(x - d, 0, 255)); }

static void shift_line(LineRegs *o, int line, int shift)
{
    for (int b = 0; b < 3; b++) {
        o->h[b] = g_ppu->hScroll[b]; o->v[b] = g_ppu->vScroll[b];
        if (b == 2 && line <= HUD_H) continue;
        /* a scroll from the raster tables that is already the other camera's stays */
        int h = shift & 2 ? s_side : 0, v = 0;
        if (shift & 1 && o->h[b] == s_line1[line].h[b]) h += s_d[b][0];
        if (shift & 1 && o->v[b] == s_line1[line].v[b]) v = s_d[b][1];
        g_ppu->hScroll[b] = (uint16_t)((o->h[b] + h) & 0x3FF);
        g_ppu->vScroll[b] = (uint16_t)((o->v[b] + v) & 0x3FF);
    }
    uint8_t *w[4] = { &g_ppu->window1left, &g_ppu->window1right, &g_ppu->window2left, &g_ppu->window2right };
    for (int i = 0; i < 4; i++) o->w[i] = *w[i];
    if (!(shift & 2)) return;
    int d = s_side;
    for (int i = 0; i < 4; i += 2) {
        int l = o->w[i], r = o->w[i + 1];
        if (l > r) continue;
        if ((r != 255 && r - d < 0) || (l && l - d > 255)) { *w[i] = 1; *w[i + 1] = 0; continue; }
        *w[i] = win_edge(l, d, 0); *w[i + 1] = win_edge(r, d, 255);
    }
}

static void unshift_line(const LineRegs *o)
{
    for (int b = 0; b < 3; b++) { g_ppu->hScroll[b] = o->h[b]; g_ppu->vScroll[b] = o->v[b]; }
    g_ppu->window1left = o->w[0]; g_ppu->window1right = o->w[1];
    g_ppu->window2left = o->w[2]; g_ppu->window2right = o->w[3];
}

/* The field drawn again, BG3 (the HUD) left out on its lines. shift: 0 as it was
 * (only `lines` of it, but the registers of all are kept), 1 another camera,
 * 2 the same picture moved sideways (windows go along), 3 both. */
static void render(uint32_t *buf, int lines, int shift)
{
    uint8_t flags = g_ppu->renderFlags;
    PpuBeginDrawing(g_ppu, (uint8_t *)buf, W * 4, flags);
    snes_set_hdma_beam_enabled(g_snes, false);
    ppu_rasterRenderBegin(g_ppu);
    dma_initHdma(g_snes->dma);
    dma_primeHdmaFirstLine(g_snes->dma);
    for (int line = 1; line <= H; line++) {
        uint8_t en;
        ppu_rasterApplyLine(g_ppu, line - 1);
        if (ppu_rasterTakeHdmaen(&en)) dma_startDma(g_snes->dma, en, true);
        LineRegs regs;
        if (shift) shift_line(&regs, line, shift);
        else for (int b = 0; b < 3; b++) { s_line1[line].h[b] = g_ppu->hScroll[b]; s_line1[line].v[b] = g_ppu->vScroll[b]; }
        g_snes_ppu_dbg_layer_mask = line <= HUD_H ? (uint8_t)(s_mask & ~4) : s_mask;
        if (line <= lines) ppu_runLine(g_ppu, line);
        if (shift) unshift_line(&regs);
        dma_doHdma(g_snes->dma);
    }
    ppu_rasterRenderEnd(g_ppu);
    g_snes_ppu_dbg_layer_mask = s_mask;
}

/* The HUD is what the field has and the same draw without BG3 has not; it stays
 * in the middle of the picture. */
static void put_hud(uint32_t *o, const uint32_t *f, int y)
{
    if (y >= HUD_H) return;
    const uint32_t *row = f + y * W, *bare = s_view1 + y * W;
    for (int x = 0; x < W; x++) if (row[x] != bare[x]) o[s_m + x] = row[x];
}

static int pane_off(const Built *b, int p)
{
    int l = b->right_is_p2 ? 0 : 1, o[2];
    const int c[2] = { b->cam[l][0], b->cam[!l][0] }, x[2] = { c[0] + b->sx[l], c[1] + b->sx[!l] };
    halves(c, x, o);
    return o[p != l] - c[p != l];
}

static void compose(const uint32_t *f)
{
    const Built *b = &S.shown;
    const int w = wide(), h = half(), off[2] = { pane_off(b, 0), pane_off(b, 1) };
    int lp = b->right_is_p2 ? 0 : 1;
    for (int y = 0; y < H; y++) {
        const uint32_t *n1 = (y < HUD_H ? s_view1 : f) + y * W, *n2 = s_view2 + y * W;
        const uint32_t *l = lp ? n2 + off[1] : n1 + off[0], *r = lp ? n1 + off[0] : n2 + off[1];
        uint32_t *o = s_out + y * w;
        memcpy(o, l, h * 4);
        memcpy(o + h, r, h * 4);
        o[h - 2] = o[h + 1] = 0xFF101010u;
        o[h - 1] = o[h] = 0xFFE8E8E8u;
        put_hud(o, f, y);
    }
}

/* One picture with its two ends: s_view2 is the left one, s_view3 the right.
 * mid: the picture between them, NULL = the game's own; v, lo, hi as in Built. */
static void compose_wide(const uint32_t *f, const uint32_t *mid, int a, int b, int v, int lo, int hi)
{
    const int w = wide(), x0 = clampi(lo - v, 0, w), x1 = clampi(hi - v, 0, w);
    for (int y = 0; y < H; y++) {
        uint32_t *o = s_out + y * w;
        memcpy(o, s_view2 + y * W, a * 4);
        memcpy(o + a, (mid ? mid : y < HUD_H ? s_view1 : f) + y * W, W * 4);
        memcpy(o + a + W, s_view3 + y * W + W - b, b * 4);
        for (int x = 0; x < x0; x++) o[x] = 0xFF000000u;
        for (int x = x1; x < w; x++) o[x] = 0xFF000000u;
        put_hud(o, f, y);
    }
}

static Mq3Pane s_pane;                      /* the camera of a picture that is not divided */

static void draw_wide(const uint8_t *field, const Ppu *save, const uint8_t *dsave)
{
    const Built *b = &S.shown;
    int a = clampi(b->cam[0][0] - b->v, 0, 2 * s_m), z = 2 * s_m - a;
    int map2 = bg2_is_map(b->cam[0][2], b->cam[0][3]);
    for (int k = 0; k < 2; k++) {
        int d = k ? z : -a;
        if (!d) continue;
        s_side = d;
        fill_tilemap(0, 0x3B00, b->v, b->cam[0][1]);
        if (map2) fill_tilemap(1, 0x3E00, b->cam[0][2] - a, b->cam[0][3]);
        Mq3RegionsTiles(b->cam[0][0] + d, b->cam[0][1]);
        Mq3RegionsColours(b->cam[0][0] + d, b->cam[0][0]);
        load_oam(b->split ? N.shown.oam[k] : k ? b->oam2 : b->oam1);
        Mq3BlocksUse(b->split ? MQ3_VIEW_ENDS + k : k ? MQ3_VIEW_B : MQ3_VIEW_A);
        if (k) ppu_setRenderClip(W - z, W); else ppu_setRenderClip(0, a);
        render(k ? s_view3 : s_view2, H, 2);
        ppu_setRenderClip(0, W);
        memcpy(g_ppu, save, sizeof *save);
        memcpy(g_snes->dma, dsave, sizeof(Dma));
    }
    compose_wide((const uint32_t *)field, NULL, a, z, b->v, b->lo, b->hi);
    s_pane = (Mq3Pane){ 0, wide(), b->cam[0][0] - b->v, b->cam[0][0], b->cam[0][1] };
    s_views = 3;
}

/* s_d: how far camera 2's layers are from camera 1's. */
static void camera2_distance(const Built *b)
{
    s_d[2][0] = s_d[2][1] = 0;
    for (int i = 0; i < 2; i++) {
        s_d[i][0] = b->cam[1][i * 2] - b->cam[0][i * 2];
        s_d[i][1] = b->cam[1][i * 2 + 1] - b->cam[0][i * 2 + 1];
        /* a layer in waves has lines that are not at the camera's place */
        for (int k = 0, l = HUD_H + 1; s_wave[2].on && l <= H; l++)
            if (((s_line1[l].h[i] - b->cam[0][i * 2]) & 0x3FF) && ++k == 16) { s_d[i][0] = s_wave[2].d[i][0]; break; }
    }
}

/* What camera 2's run made different in the raster tables (a water line,
 * layers at their own speed) is camera 2's; the rest is common to both. */
static void raster_camera2(const Built *b, int on)
{
    static uint8_t keep[RASTER_LEN];
    if (!on) { memcpy(g_ram + RASTER, keep, RASTER_LEN); return; }
    memcpy(keep, g_ram + RASTER, RASTER_LEN);
    for (int i = 0; i < RASTER_LEN; i++) if (S.own2[i]) g_ram[RASTER + i] = b->raster2[i];
}

/* Camera 2's whole wide picture: the part a console would show, then its ends. */
static void draw_second(const uint8_t *field, const Ppu *save, const uint8_t *dsave)
{
    const Built *b = &S.shown;
    const int x = b->cam[1][0], y = b->cam[1][1], v = s_m ? N.shown.v : x;
    const int a = clampi(x - v, 0, 2 * s_m), z = 2 * s_m - a;
    camera2_distance(b);
    raster_camera2(b, 1);
    for (int i = 0; i < 3; i++) {
        int d = i == 0 ? 0 : i == 1 ? -a : z;
        if (i && !d) continue;
        Mq3RegionsTiles(x + d, y);
        Mq3RegionsColours(x + d, b->cam[0][0]);
        fill_tilemap(0, 0x3B00, i ? v : x, y);
        if (s_bg2map) fill_tilemap(1, 0x3E00, b->cam[1][2] - (i ? a : 0), b->cam[1][3]);
        load_oam(i ? N.shown.oam[1 + i] : b->oam2);
        Mq3BlocksUse(i ? MQ3_VIEW_ENDS + 1 + i : MQ3_VIEW_B);
        if (i) ppu_setRenderClip(i == 1 ? 0 : W - z, i == 1 ? a : W);
        s_side = d;
        render(i == 0 ? s_view4 : i == 1 ? s_view2 : s_view3, H, i ? 3 : 1);
        ppu_setRenderClip(0, W);
        memcpy(g_ppu, save, sizeof *save);
        memcpy(g_snes->dma, dsave, sizeof(Dma));
    }
    raster_camera2(b, 0);
    compose_wide((const uint32_t *)field, s_view4, a, z, v, s_m ? N.shown.lo : x, s_m ? N.shown.hi : x + W);
    s_pane = (Mq3Pane){ 0, wide(), x - v, x, y };
    s_views = 3;
}

/* The game's picture alone, black at the sides. */
static void centre(uint8_t *dst, size_t pitch, const uint8_t *field, int fw, int fh)
{
    for (int y = 0; y < fh; y++) {
        uint32_t *o = (uint32_t *)(dst + (size_t)y * pitch);
        for (int x = 0; x < fw; x++) o[x] = 0xFF000000u;
        memcpy(o + (fw - W) / 2, field + y * W * 4, W * 4);
    }
}

/* The NMI took the frame that was built: it is the one drawn now. */
static void take_built(void)
{
    if (S.pend.valid && !g_ram[0x68]) { show_built(); S.pend.valid = 0; }
}

void Mq3SplitBeginField(void)
{
    if (!s_on || !g_ppu) return;
    take_built();
    int dark = !(g_ram[0x66] & 0x0F) || (g_ram[0x66] & 0x80);
    if (!S.shown.valid || !s_level || dark) return;
    Mq3BlocksUse(MQ3_VIEW_GAME);
    Mq3RegionsGameTiles(S.shown.cam[0][0], S.shown.cam[0][1]);
}

static void shot(const uint8_t *field);
static void end_frame(const uint8_t *field)
{
    if (!s_on || !g_ppu || !field) return;
    take_built();
    if (s_dbg && !s_hold && S.shown.valid && g_ram[CAMMODE]) check_tilemap(S.shown.cam[0]);
    if (s_age < 1000) s_age++;
    int dark = !(g_ram[0x66] & 0x0F) || (g_ram[0x66] & 0x80);
    if (dark && s_age > 3) s_level = 0;
    if (s_hold) {                       /* the camera jumped: the last picture stays */
        s_hold--;
        s_views = 2;
        return;
    }
    if (dark || S.shown.m != s_m || !(s_level && S.shown.valid && (S.shown.split || s_m))) {
        centre((uint8_t *)s_out, (size_t)wide() * 4, field, wide(), H);
        s_views = 0;
        return;
    }
    if (S.shown.split) s_bg2map = bg2_is_map(S.shown.cam[0][2], S.shown.cam[0][3]);     /* refill_now asks too */
    if (Mq3Replaying()) return;         /* below is only the picture */

    static Ppu save;
    static uint8_t dsave[sizeof(Dma)];
    memcpy(&save, g_ppu, sizeof save);
    memcpy(dsave, g_snes->dma, sizeof dsave);
    s_mask = g_snes_ppu_dbg_layer_mask;
    Mq3RegionsScan();

    Mq3BlocksUse(MQ3_VIEW_GAME);
    render(s_view1, HUD_H, 0);
    memcpy(g_ppu, &save, sizeof save);
    memcpy(g_snes->dma, dsave, sizeof dsave);

    if (!S.shown.split || (solo() && !Mq3SoloPlayer())) { draw_wide(field, &save, dsave); return; }
    if (solo()) { draw_second(field, &save, dsave); return; }

    const Built *b = &S.shown;
    camera2_distance(b);
    Mq3RegionsTiles(b->cam[1][0], b->cam[1][1]);
    Mq3RegionsColours(b->cam[1][0], b->cam[0][0]);
    fill_tilemap(0, 0x3B00, b->cam[1][0], b->cam[1][1]);
    if (s_bg2map) fill_tilemap(1, 0x3E00, b->cam[1][2], b->cam[1][3]);
    if (s_dbg) {
        static uint16_t was[0x100]; static int n;
        memcpy(was, g_ppu->oam, sizeof was);
        load_oam(b->oam1);
        if (memcmp(was, g_ppu->oam, sizeof was) && n++ < 20) fprintf(stderr, "split: f=%u OAM is not the build shown\n", snes_frame_counter);
    }
    load_oam(b->oam2);
    Mq3BlocksUse(MQ3_VIEW_B);
    raster_camera2(b, 1);
    ppu_setRenderClip(pane_off(b, 1), pane_off(b, 1) + half());
    render(s_view2, H, 1);
    ppu_setRenderClip(0, W);
    raster_camera2(b, 0);
    memcpy(g_ppu, &save, sizeof save);
    memcpy(g_snes->dma, dsave, sizeof dsave);
    compose((const uint32_t *)field);
    s_views = 1;
}

void Mq3SplitEndSimFrame(const uint8_t *field, unsigned number)
{
    (void)number;
    end_frame(field);
    Mq3CheatsEndFrame();
    shot(field);
}

/* Dev aid: MQ3_SHOT=dir writes the composed picture every MQ3_SHOT_EVERY frames. */
static void shot(const uint8_t *field)
{
    const int w = wide();
    static const char *dir; static int every, init;
    if (!init) { init = 1; dir = getenv("MQ3_SHOT"); const char *e = getenv("MQ3_SHOT_EVERY"); every = e ? atoi(e) : 30; }
    if (!dir || every < 1 || snes_frame_counter % every) return;
    char path[512];
    snprintf(path, sizeof path, "%s/f%06u.fb.bmp", dir, snes_frame_counter);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    static uint32_t pic[WMAX * H];
    memcpy(pic, s_on ? (const uint8_t *)s_out : field, (size_t)w * H * 4);
    const int top = Mq3FillTop(), h = Mq3FillLines();   /* as the window shows it */
    Mq3CheatsDraw((uint8_t *)(pic + top * w), w * 4, w, h, top);
    uint8_t head[54] = { 'B', 'M' };
    uint32_t v[] = { (uint32_t)(54 + w * h * 4), 0, 54, 40, (uint32_t)w, (uint32_t)-h, 1 | 32 << 16 };
    memcpy(head + 2, v, sizeof v);
    fwrite(head, 1, 54, f); fwrite(pic + top * w, 4, (size_t)w * h, f); fclose(f);
}

int Mq3SplitDrawFrame(uint8_t *dst, size_t pitch, const uint8_t *field, int fw, int fh, double alpha)
{
    (void)alpha;
    if (fw == W && !s_views) return 0;
    if (fw != wide() || fh > H) { centre(dst, pitch, field, fw, fh); return 1; }
    for (int y = 0; y < fh; y++) memcpy(dst + (size_t)y * pitch, s_out + y * fw, fw * 4);
    return 1;
}

/* The cameras on screen, pane[0] = player 1's (or the one of both). */
int Mq3SplitPanes(Mq3Pane pane[2])
{
    const Built *b = &S.shown;
    if (s_views == 3) {
        pane[0] = s_pane;
        return 1;
    }
    if (s_views != 1) return 0;
    for (int p = 0; p < 2; p++) {
        int x0 = p == (b->right_is_p2 ? 1 : 0) ? half() : 0;
        pane[p] = (Mq3Pane){ x0, half(), x0 - pane_off(b, p), b->cam[p][0], b->cam[p][1] };
    }
    return 2;
}

/* The picture's size for this window: the lines shown, of 8:7 pixels. */
void Mq3PrepareFrame(int drawable_w, int drawable_h, int *fw, int *fh)
{
    static int force = -2, on;
    if (force == -2) {
        const char *v = getenv("MQ3_WS");
        force = v && *v ? atoi(v) : -1;
        on = snes_mod_runtime_feature_enabled_c(PKG_WIDE, "wide");
    }
    int m = 0;
    if (force >= 0) m = force;
    else if (Mq3Netplay()) m = !on ? 0 : Mq3FillOn() ? 34 : 46;     /* 16:9 for both: enemies depend on it */
    else if (on && drawable_w > 0 && drawable_h > 0) m = (int)(((double)Mq3FillLines() * drawable_w / drawable_h * 7 / 8 - W) / 2);
    if (m < 8 || !s_on) m = 0;
    s_m = (m > M_MAX ? M_MAX : m) & ~1;
    *fw = wide();
    *fh = Mq3FillLines();
}

/* ---- Set-up -------------------------------------------------------------- */
void Mq3SplitReset(void) { memset(&S, 0, sizeof S); memset(&N, 0, sizeof N); Mq3BlocksReset(); s_bg2map = s_sweep = s_age = s_phase = s_views = s_hold = s_level = s_was_open = 0; memset(s_wave, 0, sizeof s_wave); }

/* Always BLOB_LEN bytes in a save state, so a later version can still read it;
 * SAVE_VERSION changes with the layout of S (another version = split closed). */
#define BLOB_LEN     0x4000
#define SAVE_VERSION 0x33515334u
_Static_assert(sizeof S <= BLOB_LEN - MQ3_COOP_STATE_LEN, "split state block");

void Mq3SplitSaveLoad(struct SaveLoadInfo *sli)
{
    static uint8_t blob[BLOB_LEN];
    S.magic = SAVE_VERSION;
    memset(blob, 0, sizeof blob);
    memcpy(blob, &S, sizeof S);
    Mq3CoopStateSave(blob + BLOB_LEN - MQ3_COOP_STATE_LEN);     /* the end of the block is src/coop.c's */
    sli->func(sli, blob, sizeof blob);
    memcpy(&S, blob, sizeof S);
    Mq3CoopStateLoad(blob + BLOB_LEN - MQ3_COOP_STATE_LEN);
    if (S.magic != SAVE_VERSION) memset(&S, 0, sizeof S);
}

/* A save file has not the tiles of src/blocks.c, and asking the game for them
 * writes to its RAM. A rollback has them (netstate.c), and its RAM must stay as
 * it is; it says so in Mq3SplitRewound, before a frame runs. */
static int s_loaded;
void Mq3SplitStateLoaded(void) { s_phase = s_views = s_hold = 0; Mq3ViewReset(); s_loaded = 1; }
void Mq3SplitRewound(void) { s_loaded = 0; }
void Mq3SplitBeforeRun(void)
{
    if (s_loaded && s_on) { Mq3BlocksStateLoaded(); memset(&N, 0, sizeof N); }
    s_loaded = 0;
}

static int more_blocks(void) { return S.open || s_m; }

static int wanted(void)
{
    const char *v = getenv("MQ3_SPLIT");
    if (v && *v) return v[0] == '1';
    return snes_mod_runtime_feature_enabled_c(PKG, "split");
}

static void activated(void) {}
SNES_MOD_CONSTRUCTOR(register_split_mod)
{
    snes_mod_register_activation_plugin(PKG, activated);
    snes_mod_register_activation_plugin(PKG_WIDE, activated);
}

/* MQ3_SPLIT_DBG: no sprite tiles free ($1DE0-$1DE7) for something to appear. */
static void on_no_tiles(CpuState *c, uint32_t pc)
{
    static unsigned n;
    if (n++ < 400) fprintf(stderr, "notiles: f=%u pc=%06X class=%04X size=%d used=%02X%02X%02X%02X%02X%02X%02X%02X open=%d room=%d sel=%d\n", snes_frame_counter, pc, rd16(c->D + 2), g_ram[c->D + 0x5E] / 2,
                          g_ram[0x1DE0], g_ram[0x1DE1], g_ram[0x1DE2], g_ram[0x1DE3], g_ram[0x1DE4], g_ram[0x1DE5], g_ram[0x1DE6], g_ram[0x1DE7], S.open, g_ram[0x8E], S.sel);
}

/* Dev aid: MQ3_VTRACE=1 prints the uploads to the layers' tiles. */
static void vtrace(uint8_t bank, uint16_t adr, uint16_t dest, uint16_t size)
{
    if ((dest & 0x7FFF) < 0x6000)
        fprintf(stderr, "vup: f=%u %02X:%04X -> %04X size %04X  cam=%d,%d sel=%d p1=%d,%d p2=%d,%d\n", snes_frame_counter, bank, adr, dest,
                size, rd16(CAMX), rd16(CAMY), S.sel, rd16(P1 + 5), rd16(P1 + 8), rd16(P2 + 5), rd16(P2 + 8));
}

void Mq3SplitOnRomLoaded(const uint8_t *rom, size_t size)
{
    const char *d = getenv("MQ3_SPLIT_DBG");
    s_dbg = d && *d == '1';
    if (getenv("MQ3_VTRACE")) dma_set_vram_notify_hook(vtrace);
    Mq3SplitReset();
    if (!s_on && getenv("MQ3_ROOM")) interp_bridge_add_pre_opcode_hook(0x80BC6B, on_first_room);
    if (s_on) return;
    Mq3RegionsOnRomLoaded(rom, size);
    s_split = wanted();
    const char *ws = getenv("MQ3_WS");
    if (!s_split && !(ws && atoi(ws)) && !snes_mod_runtime_feature_enabled_c(PKG_WIDE, "wide")) return;
    static const struct { uint32_t pc; InterpPreOpcodeHook fn; } k[] = {
        { 0x80BD28, on_camera }, { 0x80EE9F, on_camera_step }, { 0x80BD2B, on_camera_done },
        { 0x80BC9B, on_other_camera }, { 0x80D314, on_other_camera }, { 0x80D981, on_other_camera },
        { 0x80E691, on_other_camera }, { 0x80E748, on_other_camera },
        { 0xC10DAE, on_turn_p2 }, { 0x80BCFF, on_turn_1 },
        { 0xC1A9F9, on_turn_dp }, { 0xC1AABA, on_turn_dp }, { 0x80BD17, on_turn_1 },
        { 0xC10F59, on_turn_p2 }, { 0xC10F97, on_turn_1 },
        { 0xC1856A, on_turn_dp }, { 0xC1F751, on_turn_dp }, { 0x80BD43, on_turn_1 },
        { 0xC1FD70, on_turn_x }, { 0x80BD5B, on_turn_1 },
        { 0x80BE2A, on_spawned }, { 0x80BDA9, on_built },
        { 0x80BCC1, on_loop_top }, { 0x80BCBD, on_room_spawn }, { 0xC1F4EC, on_spawn_edge }, { 0xC1F4F9, on_spawn_edge },
        { 0xC1F77A, on_far_away }, { 0xC1F7C0, on_far_away },
        { 0xC17E3F, on_block_queue }, { 0xC17FD2, on_block_queue }, { 0x818A0B, on_block_queue }, { 0x81903C, on_block_queue },
    };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++)
        if (!interp_bridge_add_pre_opcode_hook(k[i].pc, k[i].fn)) { fprintf(stderr, "split: no hook slot\n"); return; }
    Mq3BlocksInstall(more_blocks, s_dbg);
    if (s_dbg) { interp_bridge_add_pre_opcode_hook(0xC1F563, on_no_tiles); interp_bridge_add_pre_opcode_hook(0xC1BB7A, on_no_tiles); }
    s_on = 1;
    fprintf(stderr, "split: split screen %s\n", s_split ? "on" : "off");
}
