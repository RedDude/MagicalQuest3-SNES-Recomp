/* More sprite tiles than VRAM has, for more than one camera.
 *
 * Enemies get their tiles from eight pieces of $100 words at VRAM $5000, taken
 * when they appear ($C1:E099, in use = $1DE0-$1DE7) and given back when they
 * go. With none free the enemy does not appear. That is enough for one
 * picture; with the split screen, enemies around both cameras share it.
 *
 * So when none is free an object gets a block of ours:
 *  - its tile address +$59 becomes $8000 + block * $800, which no real one is,
 *    and its first tile +$0E that of $5000;
 *  - its uploads ($C1:0595, list at $1D00) go to that address: they are taken
 *    out of the list and copied to our memory;
 *  - its sprites are found while the game builds the sprite table, hidden in
 *    it and drawn by the PPU as extra objects, with our tiles, in each of the
 *    pictures.
 * Which blocks are in use is seen from the objects themselves, so nothing has
 * to be kept in a save state; after loading one the tiles are uploaded again.
 * (The same idea as src/coop_vblk.c of the first Magical Quest.) */
#include "blocks.h"

#include <stdio.h>
#include <string.h>

#include "common_rtl.h"
#include "netstate.h"
#include "cpu_state.h"
#include "snes/interp_bridge.h"
#include "snes/ppu.h"

enum { BLOCKS = 16, WORDS = 0x800, MAXS = 64, BIG = 32,
       FIRST = 0x600, LAST = 0x1900, STEP = 0x80, UPLOADS = 0x1D00, UPLOADS_END = 0x1D60 };

typedef struct { int n; PpuExtraObject o[MAXS]; uint16_t px[MAXS][BIG * BIG]; } List;

static int (*s_wanted)(void);
static int s_dbg;
static SIM_STATE uint16_t s_tiles[BLOCKS][WORDS];
static List s_list[2][MQ3_VIEWS];           /* [s_new]: being built */
static SIM_STATE int s_new;
static SIM_STATE struct { uint16_t obj, from, to; } s_seg[48];    /* stack pointer before and after its sprites */
static SIM_STATE int s_nseg, s_open;

static inline unsigned rd16(uint32_t a) { return g_ram[a] | g_ram[a + 1] << 8; }
static inline void wr16(uint32_t a, unsigned v) { g_ram[a] = (uint8_t)v; g_ram[a + 1] = (uint8_t)(v >> 8); }

static int block_of(uint32_t o) { return g_ram[o + 0x5A] & 0x80 ? g_ram[o + 0x5A] >> 3 & 15 : -1; }

/* SEC : RTS at the end of the search: nothing free. */
static void on_full(CpuState *c, uint32_t pc)
{
    (void)pc;
    uint32_t d = c->D;
    if (d < FIRST || d >= LAST || !s_wanted()) return;
    unsigned used = 0;
    for (uint32_t o = FIRST; o < LAST; o += STEP) if (o != d && g_ram[o] && block_of(o) >= 0) used |= 1u << block_of(o);
    int b = 0;
    while (b < BLOCKS && used >> b & 1) b++;
    if (b == BLOCKS) return;
    memset(s_tiles[b], 0, sizeof s_tiles[b]);
    wr16(d + 0x59, 0x8000u | (unsigned)b * WORDS);
    g_ram[d + 0x0E] = 0;
    if (s_dbg) fprintf(stderr, "blocks: f=%u object %04X type %04X gets block %d\n", snes_frame_counter, (unsigned)d, rd16(d + 2), b);
    interp_bridge_pre_opcode_redirect(0xC1E176);        /* CLC : RTS */
}

/* $C1:E02C, an object gives its tiles back. */
static void on_free(CpuState *c, uint32_t pc)
{
    (void)pc;
    uint32_t d = c->D;
    if (d < FIRST || d >= LAST || g_ram[d + 0x15] != 5 || block_of(d) < 0) return;
    wr16(d + 0x59, 0);
    interp_bridge_pre_opcode_redirect(0xC1E032);        /* RTS */
}

/* ---- Sprites ------------------------------------------------------------- */
static void close_seg(CpuState *c)
{
    if (!s_open) return;
    s_open = 0;
    s_seg[s_nseg].to = c->S;
    if (s_seg[s_nseg].to != s_seg[s_nseg].from) s_nseg++;
}

/* $80:AFDF: the build comes to object X. It pushes four bytes a sprite, from
 * $03FF down. */
static void on_object(CpuState *c, uint32_t pc)
{
    (void)pc;
    close_seg(c);
    uint32_t o = c->X;
    if (o < FIRST || o >= LAST || block_of(o) < 0 || s_nseg == (int)(sizeof s_seg / sizeof *s_seg)) return;
    s_seg[s_nseg].obj = (uint16_t)o;
    s_seg[s_nseg].from = c->S;
    s_open = 1;
}
static void on_build_end(CpuState *c, uint32_t pc) { (void)pc; close_seg(c); }

static void draw(PpuExtraObject *e, uint16_t *px, const uint16_t *tiles, const uint8_t *s, int hi, int slot)
{
    static const uint8_t sizes[8][2] = { {8,16},{8,32},{8,64},{16,32},{16,64},{32,64},{16,32},{16,32} };
    int sz = sizes[g_ppu->obsel >> 5 & 7][hi >> 1 & 1], attr = s[-3], tile = s[-2];
    if (sz > BIG) sz = BIG;
    for (int y = 0; y < sz; y++)
        for (int x = 0; x < sz; x++) {
            int u = attr & 0x40 ? sz - 1 - x : x, v = attr & 0x80 ? sz - 1 - y : y;
            unsigned t = ((tile & 0xF0) + (v >> 3 << 4)) | ((tile + (u >> 3)) & 15);
            unsigned a = t * 16 + (v & 7), b = 7 - (u & 7), ci = 0;
            if (a + 8 < WORDS) {
                unsigned p = tiles[a], q = tiles[a + 8];
                ci = (p >> b & 1) | (p >> (b + 8) & 1) << 1 | (q >> b & 1) << 2 | (q >> (b + 8) & 1) << 3;
            }
            px[y * sz + x] = ci ? (uint16_t)(0x8000 | (g_ppu->cgram[0x80 + (attr >> 1 & 7) * 16 + ci] & 0x7FFF)) : 0;
        }
    memset(e, 0, sizeof *e);
    e->x = s[0] | (hi & 1) << 8;
    if (e->x >= 256) e->x -= 512;
    e->y = s[-1] >= 0xF0 ? s[-1] - 256 : s[-1];
    e->width = e->height = e->stride = (uint16_t)sz;
    e->priority = (uint8_t)(attr >> 4 & 3);
    e->oamSlot = (uint8_t)slot;
    e->order = 1;
    e->pixels = px;
}

void Mq3BlocksBuilt(int view, uint8_t *oam)
{
    List *l = &s_list[s_new][view];
    l->n = 0;
    for (int k = 0; k < s_nseg; k++) {
        const uint16_t *tiles = s_tiles[block_of(s_seg[k].obj) & 15];
        for (int a = s_seg[k].from; a - 3 > s_seg[k].to && a <= 0x3FF && a >= 0x203 && l->n < MAXS; a -= 4) {
            uint8_t *s = oam + a - 0x100;
            int slot = (0x3FF - a) / 4;
            if (!(s[-3] & 1)) continue;             /* not in the second half of the tiles */
            draw(&l->o[l->n], l->px[l->n], tiles, s, oam[slot >> 2] >> (slot & 3) * 2, slot);
            l->n++;
            s[-1] = 0xE0;
        }
    }
    s_nseg = s_open = 0;
}

/* ---- Uploads ------------------------------------------------------------- */
static uint8_t bus(unsigned bank, unsigned a)
{
    if (bank == 0x7E || bank == 0x7F) return g_ram[(bank & 1) << 16 | (a & 0xFFFF)];
    return g_rom[(bank & 0x1F) << 16 | (a & 0xFFFF)];
}

void Mq3BlocksUploads(void)
{
    for (uint32_t e = UPLOADS; e < UPLOADS_END; e += 8) {
        unsigned to = rd16(e + 4), len = rd16(e + 6) / 2;
        if (!g_ram[e] || !(to & 0x8000)) continue;
        for (unsigned w = 0; w < len && (to & (WORDS - 1)) + w < WORDS; w++)
            s_tiles[to >> 11 & 15][(to & (WORDS - 1)) + w] =
                (uint16_t)(bus(g_ram[e + 3], rd16(e + 1) + w * 2) | bus(g_ram[e + 3], rd16(e + 1) + w * 2 + 1) << 8);
        g_ram[e] = 0;
    }
    for (uint32_t o = FIRST; o < LAST; o += STEP) if (!g_ram[o] && block_of(o) >= 0) wr16(o + 0x59, 0);
}

/* ---- Pictures ------------------------------------------------------------ */
void Mq3BlocksShown(void)
{
    s_new ^= 1;
    for (int v = 0; v < MQ3_VIEWS; v++) s_list[s_new][v].n = 0;
}

static void use(const List *l) { PpuSetExtraObjects(g_ppu, l->n ? l->o : NULL, (size_t)l->n); }
void Mq3BlocksUse(int view) { use(&s_list[s_new ^ 1][view]); }
void Mq3BlocksEndField(void) { if (g_ppu) PpuSetExtraObjects(g_ppu, NULL, 0); }

void Mq3BlocksReset(void)
{
    memset(s_tiles, 0, sizeof s_tiles);
    for (int i = 0; i < 2; i++) for (int v = 0; v < MQ3_VIEWS; v++) s_list[i][v].n = 0;
    s_nseg = s_open = 0;
}

/* Only the entries in use: the lists are large and nearly always empty. */
size_t Mq3BlocksListsBound(void) { return 2 * MQ3_VIEWS * sizeof(List); }

size_t Mq3BlocksListsSave(uint8_t *out)
{
    uint8_t *p = out;
    for (int i = 0; i < 2 * MQ3_VIEWS; i++) {
        const List *l = &s_list[i / MQ3_VIEWS][i % MQ3_VIEWS];
        memcpy(p, &l->n, sizeof l->n); p += sizeof l->n;
        for (int k = 0; k < l->n; k++) {
            size_t px = (size_t)l->o[k].width * l->o[k].height * 2;
            PpuExtraObject o;
            memcpy(&o, &l->o[k], sizeof o);
            o.pixels = NULL;            /* an address says nothing on another PC */
            memcpy(p, &o, sizeof o); p += sizeof o;
            memcpy(p, l->px[k], px); p += px;
        }
    }
    return (size_t)(p - out);
}

int Mq3BlocksListsLoad(const uint8_t *in, size_t size)
{
    const uint8_t *p = in, *end = in + size;
    for (int i = 0; i < 2 * MQ3_VIEWS; i++) {
        List *l = &s_list[i / MQ3_VIEWS][i % MQ3_VIEWS];
        int n;
        l->n = 0;
        if ((size_t)(end - p) < sizeof n) return 0;
        memcpy(&n, p, sizeof n); p += sizeof n;
        if (n < 0 || n > MAXS) return 0;
        for (int k = 0; k < n; k++) {
            if ((size_t)(end - p) < sizeof l->o[k]) return 0;
            memcpy(&l->o[k], p, sizeof l->o[k]); p += sizeof l->o[k];
            size_t px = (size_t)l->o[k].width * l->o[k].height * 2;
            if (px > sizeof l->px[k] || (size_t)(end - p) < px) return 0;
            memcpy(l->px[k], p, px); p += px;
            l->o[k].pixels = l->px[k];
        }
        l->n = n;
    }
    return p == end;
}

/* The next step of its animation uploads all of its tiles. */
void Mq3BlocksStateLoaded(void)
{
    Mq3BlocksReset();
    for (uint32_t o = FIRST; o < LAST; o += STEP)
        if (g_ram[o] && block_of(o) >= 0) { wr16(o + 0x5B, 0xFFFF); g_ram[o + 0x11] = 1; }
}

void Mq3BlocksInstall(int (*wanted)(void), int debug)
{
    static const struct { uint32_t pc; InterpPreOpcodeHook fn; } k[] = {
        { 0xC1E0CA, on_full }, { 0xC1E106, on_full }, { 0xC1E136, on_full }, { 0xC1E15A, on_full },
        { 0xC1E02C, on_free }, { 0x80AFDF, on_object }, { 0x80AF50, on_build_end }, { 0x80B147, on_build_end },
    };
    s_wanted = wanted;
    s_dbg = debug;
    for (size_t i = 0; i < sizeof k / sizeof *k; i++)
        if (!interp_bridge_add_pre_opcode_hook(k[i].pc, k[i].fn)) fprintf(stderr, "blocks: no hook slot\n");
}
