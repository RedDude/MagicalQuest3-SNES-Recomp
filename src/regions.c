/* Tiles and colours by part of the room, for more than one camera.
 *
 * A room has more tiles than VRAM holds. The game changes some of them as the
 * camera passes certain places: an invisible object per place (a "watcher", a
 * script in bank $8B or $8C) compares the camera's X, $71, with its limit and
 * then uploads a block from $7F, where all of the room's tiles are, and copies
 * a palette. With one camera there is always one right set. With the split
 * screen the two cameras can need different ones, and the ends of the wide
 * picture can lie past a limit.
 *
 * So the watchers follow camera 1 only, whose picture is the game's own, and
 * for every other picture the set that belongs to its camera is put in VRAM
 * and CGRAM just while it is drawn (src/split.c restores both).
 *
 * The limits, uploads and palettes are read from the watchers' code in the
 * ROM. All but one have the same shape:
 *     LDA #$FF : STA $55
 *     LDY $0071 : CPY #limit : BCS below
 *     wait until X >= limit : uploads and palettes for X >= limit
 *   below:
 *     wait until X < limit : uploads and palettes for X < limit : BRA */
#include "regions.h"

#include <stdio.h>
#include <string.h>

#include "common_rtl.h"
#include "snes/ppu.h"

enum { MAXW = 40, MAXA = 4, SETTLE = 40 };

enum { TILES, COLOURS, MOVING };
/* dst: VRAM word or colour; len: words. MOVING: src = a colour animation */
typedef struct { uint8_t kind; uint32_t src; uint16_t dst, len; } Act;
typedef struct {
    uint32_t start, end;        /* its code, bank:address */
    uint16_t from, to;          /* side 1 is from <= X < to */
    uint8_t n[2];
    Act act[2][MAXA];           /* X outside, X inside */
} Watcher;

static Watcher s_w[MAXW];
static int s_n;
static uint8_t s_alive[MAXW];

static unsigned b16(const uint8_t *p) { return p[0] | p[1] << 8; }

static int is_wait(const uint8_t *p, unsigned lim, uint8_t branch)
{
    static const uint8_t t[] = { 0x08, 0x22, 0x00, 0x80, 0x8D, 0x80, 0x1F, 0x80, 0xF0 };
    return p[0] == 0xAC && p[1] == 0x71 && !p[2] && p[3] == 0xC0 && b16(p + 4) == lim && p[6] == branch && !memcmp(p + 7, t, sizeof t);
}

/* The code from p up to the other side's wait or the closing BRA: collects
 * what it loads. NULL = something unknown in it. */
static const uint8_t *side(const uint8_t *p, unsigned lim, Watcher *w, int k)
{
    int script = 0, m16 = 0;
    for (int guard = 0; guard < 80; guard++) {
        Act *a = &w->act[k][w->n[k]];
        if (script) {
            if (*p == 0x1F) { script = 0; p++; }
            else if (*p == 0x5C || *p == 0x5D) p += 3;
            else if (*p == 0x27) {                          /* upload: from, to, bytes */
                if (w->n[k] == MAXA || p[3] != 0x7F || b16(p + 4) + b16(p + 6) / 2 > 0x6000) return NULL;
                *a = (Act){ TILES, 0x10000 + b16(p + 1), (uint16_t)b16(p + 4), (uint16_t)(b16(p + 6) / 2) };
                w->n[k]++;
                p += 8;
            } else return NULL;
            continue;
        }
        if (k == 1 && is_wait(p, lim, 0x90)) return p;
        switch (*p) {
        case 0x80: return k == 0 ? p + 2 : NULL;
        case 0x22:
            if (p[1] == 0x00 && p[2] == 0x80 && p[3] == 0x8D) { script = 1; p += 4; break; }
            if (p[1] != 0xC0 || p[2] != 0xFE || p[3] != 0x80) return NULL;   /* $80:FEC0, copy: from, to, bytes */
            if (w->n[k] == MAXA || p[9] != 0x7E || b16(p + 7) < 0x2000 || b16(p + 7) + b16(p + 10) > 0x2200) return NULL;
            *a = (Act){ COLOURS, (uint32_t)(p[6] & 0x3F) << 16 | b16(p + 4), (uint16_t)((b16(p + 7) - 0x2000) / 2), (uint16_t)(b16(p + 10) / 2) };
            w->n[k]++;
            p += 12;
            break;
        case 0xC2: m16 |= p[1] & 0x20; p += 2; break;
        case 0xE2: m16 &= ~p[1]; p += 2; break;
        case 0xA9:
            if (m16 && p[3] == 0x9D && p[4] == 0x07 && !p[5]) {     /* another colour animation: STA $0007,X */
                if (w->n[k] == MAXA) return NULL;
                *a = (Act){ MOVING, 0x0E0000 | b16(p + 1), 0, 0 };
                w->n[k]++;
            }
            p += m16 ? 3 : 2;
            break;
        case 0xD0: p += 2; break;
        case 0xA2: case 0xAD: case 0x0D: case 0x8D: case 0x9C: case 0x9D: case 0xEE: p += 3; break;
        default: return NULL;
        }
    }
    return NULL;
}

/* ---- Shutters -------------------------------------------------------------
 * Objects of type $A0 (windows that open, and the like) bring their own tiles:
 * script $8D:A1DD loads them when it starts, and when the object has left the
 * picture ($8D:A655) loads what was there before, by room. With more than one
 * camera one picture can need the shutter's tiles and another the old ones
 * (room 56: a pumpkin), so every picture gets its own, like the watchers'. */
enum { SHUTTER = 0xA0, ROOMS = 0x48, ST_IN = 0x0DA1F1, ST_OUT = 0x0DA67D };
static Act s_shut[ROOMS][2];    /* [room][in the picture]; len 0 = none */

static void shutters_from_rom(const uint8_t *rom)
{
    static const uint8_t jin[] = { 0x7C, 0xF1, 0xA1 }, jout[] = { 0x7C, 0x7D, 0xA6 }, up[] = { 0x22, 0x00, 0x80, 0x8D, 0x27 };
    memset(s_shut, 0, sizeof s_shut);
    if (memcmp(rom + ST_IN - 3, jin, 3) || memcmp(rom + ST_OUT - 3, jout, 3)) { fprintf(stderr, "regions: no shutter tables\n"); return; }
    for (int r = 0; r < ROOMS; r++) {
        Act a[2] = { { 0 }, { 0 } };
        for (int k = 0; k < 2; k++) {
            unsigned at = b16(rom + (k ? ST_IN : ST_OUT) + r * 2);
            if (at == (k ? 0xA2B3 : 0xA73F)) continue;          /* nothing in this room */
            const uint8_t *p = rom + (0x0D0000 | at), *e = p + 32;
            while (p < e && memcmp(p, up, sizeof up)) p++;
            if (p == e) continue;
            p += sizeof up;
            unsigned dst = b16(p + 3), len = b16(p + 5) / 2;
            if ((p[2] & 0xFE) != 0x7E || dst + len > 0x6000) continue;
            a[k] = (Act){ TILES, (uint32_t)(p[2] & 1) << 16 | b16(p), (uint16_t)dst, (uint16_t)len };
        }
        if (a[0].len && a[1].len && a[0].dst == a[1].dst) memcpy(s_shut[r], a, sizeof a);
    }
}

/* What the shutters of the room want in the picture at x, y: 1 their tiles,
 * 0 those from before, -1 there are none. The limits are $8D:A656's. */
static int shutters(int x, int y)
{
    int r = g_ram[0x8E], any = -1;
    if (r >= ROOMS || !s_shut[r][0].len) return -1;
    for (uint32_t o = 0x600; o < 0x1900; o += 0x80) {
        if (!g_ram[o] || b16(g_ram + o + 2) != SHUTTER) continue;
        int dx = (int)b16(g_ram + o + 5) - x, dy = (int)b16(g_ram + o + 8) - y;
        if (dx >= -32 && dx < 288 && dy >= -32 && dy < 288) return 1;
        any = 0;
    }
    return any;
}

void Mq3RegionsOnRomLoaded(const uint8_t *rom, size_t size)
{
    static const uint8_t head[] = { 0xA9, 0xFF, 0x85, 0x55 }, blend[] = { 0xA9, 0x08, 0x85, 0x6E };
    s_n = 0;
    if (size < 0x200000) return;
    for (uint32_t o = 0x0B8000; o < 0x0CFF00 && s_n < MAXW - 1; o++) {
        const uint8_t *p = rom + o;
        if ((o & 0xFFFF) < 0x8000 || memcmp(p, head, sizeof head)) continue;
        p += sizeof head;
        if (!memcmp(p, blend, sizeof blend)) p += sizeof blend;
        unsigned lim = b16(p + 4);
        if (p[0] != 0xAC || p[6] != 0xB0 || !is_wait(p + 8, lim, 0xB0)) continue;
        Watcher *w = &s_w[s_n];
        memset(w, 0, sizeof *w);
        const uint8_t *q = side(p + 8 + 16, lim, w, 1);
        if (q) q = side(q + 16, lim, w, 0);
        if (!q) { fprintf(stderr, "regions: unknown code at %06X\n", (unsigned)o); continue; }
        w->start = 0x800000 | o;
        w->end = 0x800000 | (uint32_t)(q - rom);
        w->from = (uint16_t)lim;
        w->to = 0xFFFF;
        s_n++;
    }
    /* $8B:8934 is the odd one: a block for $780 <= X < $A00, nothing outside. */
    static const uint8_t odd[] = { 0x27, 0x00, 0x38, 0x7F, 0x00, 0x50, 0x00, 0x08 };
    if (!memcmp(rom + 0x0B8978, odd, sizeof odd)) {
        Watcher *w = &s_w[s_n++];
        memset(w, 0, sizeof *w);
        w->start = 0x8B8931; w->end = 0x8B8A0E; w->from = 0x780; w->to = 0xA00;
        w->n[1] = 1;
        w->act[1][0] = (Act){ TILES, 0x13800, 0x5000, 0x400 };
    }
    fprintf(stderr, "regions: %d places where tiles change\n", s_n);
    shutters_from_rom(rom);
}

/* The place in the script of the object. */
static uint32_t script_pc(uint32_t obj)
{
    unsigned r = b16(g_ram + obj + 0x66);
    return b16(g_ram + r + 5) | (uint32_t)(g_ram[r + 7] | 0x80) << 16;
}

/* Objects that only fill the tables of scrolls and windows per line, from the
 * camera in $71: waves of water, heat, fog. */
int Mq3RegionsIsRaster(uint32_t obj)
{
    if (!g_ram[obj]) return 0;
    uint32_t pc = script_pc(obj);
    return (pc >= 0x8DCFBC && pc < 0x8DDBA9) || (pc >= 0x8C83B9 && pc < 0x8C84A6);
}

static int watcher_of(uint32_t obj)
{
    if (!g_ram[obj]) return -1;
    uint32_t pc = script_pc(obj);
    for (int i = 0; i < s_n; i++) if (pc >= s_w[i].start && pc < s_w[i].end) return i;
    return -1;
}

int Mq3RegionsIsWatcher(uint32_t obj) { return watcher_of(obj) >= 0; }

/* Which watchers the room has now. One not made yet has changed nothing. */
void Mq3RegionsScan(void)
{
    memset(s_alive, 0, sizeof s_alive);
    for (uint32_t o = 0x600; o < 0x1900; o += 0x80) {
        int i = watcher_of(o);
        if (i >= 0) s_alive[i] = 1;
    }
}

/* The loads for a camera at x, in the order a camera that comes from the
 * nearest side would do them, so the last one is right where they overlap:
 * limits still ahead, the farthest first, then those passed, nearest last. */
static int loads(int x, int kind, const Act *out[MAXW * MAXA])
{
    int n = 0;
    for (int k = 0; k < 2; k++) {
        uint8_t done[MAXW] = { 0 };
        for (;;) {
            int best = -1;
            for (int i = 0; i < s_n; i++) {
                if (!s_alive[i] || done[i] || (x >= s_w[i].from && x < s_w[i].to) != k) continue;
                if (best < 0 || (k ? s_w[i].from < s_w[best].from : s_w[i].from > s_w[best].from)) best = i;
            }
            if (best < 0) break;
            done[best] = 1;
            for (int a = 0; a < s_w[best].n[k]; a++) if (s_w[best].act[k][a].kind == kind) out[n++] = &s_w[best].act[k][a];
        }
    }
    return n;
}

static void put(const Act *a)
{
    for (unsigned w = 0; w < a->len; w++)
        g_ppu->vram[a->dst + w] = (uint16_t)b16(g_ram + ((a->src + w * 2) & 0x1FFFF));
}

void Mq3RegionsTiles(int camx, int camy)
{
    const Act *a[MAXW * MAXA];
    int n = loads(camx, TILES, a), s = shutters(camx, camy);
    if (s == 0) put(&s_shut[g_ram[0x8E]][0]);
    for (int i = 0; i < n; i++) put(a[i]);
    if (s == 1) put(&s_shut[g_ram[0x8E]][1]);
}

/* The game's own picture: only the shutters' part, for a shutter that lives
 * for another picture has put its tiles in VRAM. */
void Mq3RegionsGameTiles(int camx, int camy)
{
    int s = shutters(camx, camy);
    if (s < 0) return;
    const Act *t = &s_shut[g_ram[0x8E]][s], *a[MAXW * MAXA];
    put(t);
    if (s) return;
    Mq3RegionsScan();
    int n = loads(camx, TILES, a);
    for (int i = 0; i < n; i++)
        if (a[i]->dst < t->dst + t->len && t->dst < a[i]->dst + a[i]->len) put(a[i]);
}

/* A colour animation: first colour, colours, steps; 0 = not one. */
static unsigned moving(const Act *a, unsigned *to, unsigned *len)
{
    const uint8_t *h = g_rom + a->src - 4;
    unsigned steps = 0;
    while (steps < 32 && h[4 + steps * 3] == 0x07) steps++;
    *to = (b16(h) - 0x2000) / 2;
    *len = h[3] / 2;
    return b16(h) < 0x2000 || *to + *len > 256 || !h[2] ? 0 : steps;
}

static int covers(const Act *a, int c)
{
    unsigned to = a->dst, len = a->len;
    if (a->kind == MOVING && !moving(a, &to, &len)) return 0;
    return (unsigned)c >= to && (unsigned)c < to + len;
}

/* v is what the load puts in colour c, at any step of an animation. */
static int has_colour(const Act *a, int c, unsigned v)
{
    unsigned to, len, steps;
    if (a->kind != MOVING) return (b16(g_rom + a->src + (c - a->dst) * 2) & 0x7FFF) == (v & 0x7FFF);
    steps = moving(a, &to, &len);
    for (unsigned s = 0; s < steps; s++)
        if ((b16(g_rom + (0x0E0000 | b16(g_rom + a->src + 1 + s * 3)) + (c - to) * 2) & 0x7FFF) == (v & 0x7FFF)) return 1;
    return 0;
}

/* Where the colours of a camera at x come from. An animation in bank $8E is
 * a list of $07, address of its colours; before it: to, frames each, bytes. */
static void colours_from(int x, uint32_t from[256])
{
    const Act *a[MAXW * MAXA];
    int n = loads(x, COLOURS, a);
    memset(from, 0, 256 * sizeof *from);
    for (int i = 0; i < n; i++)
        for (unsigned c = 0; c < a[i]->len; c++) from[a[i]->dst + c] = a[i]->src + c * 2;
    n = loads(x, MOVING, a);
    for (int i = 0; i < n; i++) {
        const uint8_t *h = g_rom + a[i]->src - 4;
        unsigned to, len, steps = moving(a[i], &to, &len);
        if (!steps) continue;
        uint32_t src = 0x0E0000 | b16(h + 5 + (unsigned)snes_frame_counter / h[2] % steps * 3);
        for (unsigned c = 0; c < len; c++) from[to + c] = src + c * 2;
    }
}

/* Colour c in CGRAM is from another load of the room than the one a camera at
 * x needs. Between two limits the game's colours depend on the side it came
 * from (room 56, $7A0-$860), so camera 1's place does not always tell. */
static int is_other(int c, int x)
{
    const Act *a[MAXW * MAXA], *mine = NULL;
    uint16_t now = g_ppu->cgram[c];
    for (int kind = COLOURS; kind <= MOVING; kind++) {
        int n = loads(x, kind, a);
        for (int i = 0; i < n; i++) if (covers(a[i], c)) mine = a[i];
    }
    if (!mine || has_colour(mine, c, now)) return 0;
    for (int i = 0; i < s_n; i++)
        for (int k = 0; s_alive[i] && k < 2; k++)
            for (int j = 0; j < s_w[i].n[k]; j++)
                if (s_w[i].act[k][j].kind != TILES && covers(&s_w[i].act[k][j], c) && has_colour(&s_w[i].act[k][j], c, now)) return 1;
    return 0;
}

/* A limit lies between the two places. */
static int parted(int x, int y)
{
    for (int i = 0; i < s_n; i++)
        if (s_alive[i] && (x >= s_w[i].from && x < s_w[i].to) != (y >= s_w[i].from && y < s_w[i].to)) return 1;
    return 0;
}

/* Only the colours that differ from camera 1's: the game changes others for
 * its effects. Its own take a while to settle after a limit. */
void Mq3RegionsColours(int camx, int cam1x)
{
    static uint32_t was[256];
    static uint8_t hold[256];
    static int frame;
    uint32_t mine[256], cam1[256];
    int next = snes_frame_counter != frame, far = parted(camx, cam1x);
    frame = snes_frame_counter;
    colours_from(camx, mine);
    colours_from(cam1x, cam1);
    for (int c = 0; c < 256; c++) {
        if (next && hold[c]) hold[c]--;
        if (cam1[c] != was[c]) { was[c] = cam1[c]; if (next) hold[c] = SETTLE; }
        if (mine[c] && (mine[c] != cam1[c] || hold[c] || (far && is_other(c, camx)))) g_ppu->cgram[c] = (uint16_t)b16(g_rom + mine[c]);
    }
}
