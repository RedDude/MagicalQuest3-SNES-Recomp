/* Two-player game: one purse and its HUD (mod "mq3.coop").
 *
 * The purse. The game keeps a coin count for each player, a word at $0484 and
 * $0584, 0-999. Here both words always hold the same count, up to 9999: a coin
 * goes to both, and what one player buys is paid out of both. It starts when
 * both players are first in a level (their coins are added up) and lasts until
 * a new game, also while one of them is out. With one player nothing changes.
 * Every place that changes a count (all found by the operand $84):
 *   $81:F8E2 $81:F938 $81:F9CF $81:FA0E  a price is taken (Y = player)
 *   $81:FB74  a coin is picked up, stops at 999
 *   $8D:9446  the bonus game's coins, $7E:2590 / $7E:2592, stops at 999
 *   $8D:E8E1-$EAA3  the count at the end of a stage: fruit, then coins, go
 *             over one by one into $0470 / $0570, which is the new count
 *   $80:BBA0 $80:E8A0 new game, $80:BEEC continue: 0
 *
 * The HUD. The game builds it at $7E:2700 and sends it to the BG3 map, row 1
 * at $7020. Nothing of that is touched: the map in VRAM is rearranged for the
 * time the field is drawn, and put back. In tiles, rows 1-5:
 *   the game's    P1 frame 1-4, hearts and power 5-11, coins 13-15;
 *                 P2 coins 17-19, frame 20-23, hearts and power 24-30
 *   here          coins 14-17, in the middle; P2 as it was; P1 as it was, or
 *                 mirrored: frame 8-11, hearts and power from 7 to the left
 *
 * MQ3_COOP=0/1 and MQ3_COOP_HUD=mirror/classic override the mod's switches. */
#include "coop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common_cpu_infra.h"
#include "common_rtl.h"
#include "cpu_state.h"
#include "mod_runtime.h"
#include "netstate.h"
#include "snes/interp_bridge.h"
#include "snes/ppu.h"

#define PKG "mq3.coop"

enum { P1 = 0x0400, P2 = 0x0500, COINS = 0x84, LIVES = 0x86, TOTAL = 0x70,
       PURSE_MAX = 9999, STOCK_MAX = 999,
       MAP = 0x7000, ROWS = 5, MAP_LEN = (ROWS + 1) * 32 };

static int s_on, s_mirror = 1;
static struct {
    uint8_t shared, counting;   /* counting: the end of a stage moves the coins to $0470 and back */
    int purse;
} C;

static uint16_t rd16(uint32_t a) { return (uint16_t)(g_ram[a] | g_ram[a + 1] << 8); }
static void wr16(uint32_t a, int v) { g_ram[a] = (uint8_t)v; g_ram[a + 1] = (uint8_t)(v >> 8); }

/* ---- The purse ------------------------------------------------------------ */
int Mq3CoopShared(void) { return s_on && C.shared; }
int Mq3CoopCoinMax(void) { return Mq3CoopShared() ? PURSE_MAX : STOCK_MAX; }

void Mq3CoopCoinsSet(int v)
{
    C.purse = v < 0 ? 0 : v > PURSE_MAX ? PURSE_MAX : v;
    wr16(P1 + COINS, C.purse);
    wr16(P2 + COINS, C.purse);
}

/* The same in both: the game set them (0, or the end of a stage). Otherwise
 * one of them changed since the last time, and the other follows. */
static void settle(void)
{
    if (!C.shared) return;
    int a = rd16(P1 + COINS), b = rd16(P2 + COINS);
    Mq3CoopCoinsSet(a == b ? a : a + b - C.purse);
}

static void on_level_loop(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    if (!C.shared && g_ram[P1] && g_ram[P2]) {
        C.shared = 1;
        Mq3CoopCoinsSet(rd16(P1 + COINS) + rd16(P2 + COINS));
    }
    settle();
}

static void on_new_game(CpuState *c, uint32_t pc) { (void)c; (void)pc; Mq3CoopReset(); }
static void on_price(CpuState *c, uint32_t pc) { (void)c; (void)pc; settle(); }

static void on_coin(CpuState *c, uint32_t pc)
{
    (void)c;
    if (!C.shared) return;
    settle();
    Mq3CoopCoinsSet(C.purse + 1);
    interp_bridge_pre_opcode_redirect((pc & 0xFF0000) | 0xFB80);
}

static void on_bonus(CpuState *c, uint32_t pc)
{
    (void)c;
    if (!C.shared) return;
    settle();
    Mq3CoopCoinsSet(C.purse + rd16(0x2590) + rd16(0x2592));
    interp_bridge_pre_opcode_redirect((pc & 0xFF0000) | 0x946B);
}

/* ---- The count at the end of a stage --------------------------------------
 * Both columns count the same purse: the fruit of both, then the coins. */
static void on_count_begins(CpuState *c, uint32_t pc) { (void)c; (void)pc; settle(); C.counting = C.shared; }
static void on_count_ends(CpuState *c, uint32_t pc) { (void)c; (void)pc; settle(); C.counting = 0; }

static void on_fruit_counted(CpuState *c, uint32_t pc)
{
    (void)c; (void)pc;
    if (!C.shared) return;
    int a = rd16(P1 + TOTAL), b = rd16(P2 + TOTAL);     /* the same before; one or both got 1 */
    int v = a == b ? a + 1 : a > b ? a : b;
    wr16(P1 + TOTAL, v);
    wr16(P2 + TOTAL, v);
}

/* Y, right-aligned at $7F:0000 + a cell, in place of the game's three digits.
 * The fourth goes over the cell to their left, which gets back what it had. */
static SIM_STATE uint16_t s_left[4];
static void on_print(CpuState *c, uint32_t pc)
{
    static const struct { uint16_t pc, cell, next; } k[] = {
        { 0xEB7C, 0x05D2, 0xEB94 }, { 0xEBFB, 0x05EE, 0xEC13 },
        { 0xEB97, 0x0692, 0xEBBA }, { 0xEC16, 0x06AE, 0xEC39 } };
    if (!C.shared) return;
    int v = c->Y > PURSE_MAX ? PURSE_MAX : c->Y;
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
        if (k[i].pc != (pc & 0xFFFF)) continue;
        uint32_t at = 0x10000u + k[i].cell + 4, more = at - 6;
        int digit = g_ram[more] >= 0x30 && g_ram[more] <= 0x39;
        if (v >= 1000 && !digit) s_left[i] = rd16(more);
        if (v < 1000 && digit) wr16(more, s_left[i]);
        uint8_t look = g_ram[at + 1];
        do { g_ram[at] = (uint8_t)(0x30 + v % 10); g_ram[at + 1] = look; at -= 2; v /= 10; } while (v);
        interp_bridge_pre_opcode_redirect((pc & 0xFF0000) | k[i].next);
    }
}

/* ---- The HUD --------------------------------------------------------------- */
static uint16_t s_was[MAP_LEN];
static int s_swapped;

/* Told by its frames: in some rooms BG3 shows another map below the HUD, so the
 * register at the end of the field says nothing. */
static int hud_is_up(const uint16_t *m)
{
    enum { CORNER = 0x21E0, FOOT = 0x21F1 };
    return m[2 * 32 + 1] == CORNER && m[2 * 32 + 20] == CORNER
        && m[4 * 32 + 1] == FOOT && m[4 * 32 + 20] == FOOT;
}

static void mirror_p1(uint16_t *m, const uint16_t *w)
{
    int plays = g_ram[P1] && g_ram[P1 + LIVES];     /* else there is text by the frame */
    for (int r = 1; r <= ROWS; r++) {
        const uint16_t *s = w + r * 32;
        uint16_t *d = m + r * 32;
        for (int c = 1; c <= 11; c++) d[c] = 0;
        for (int c = 1; c <= 4; c++) d[c + 7] = s[c];
        if (r == 2 || r == 3) {                     /* the face looks to the middle */
            d[9] = s[3] ^ 0x4000; d[10] = s[2] ^ 0x4000;
        }
        for (int c = 5; c <= 11; c++) {
            if (!plays) d[c - 4] = s[c];
            else d[12 - c] = r >= 4 && s[c] ? s[c] ^ 0x4000 : s[c];   /* the power bar fills to the left */
        }
    }
}

void Mq3CoopHudBegin(void)
{
    s_swapped = 0;
    if (!Mq3CoopShared() || !g_ppu) return;
    uint16_t *m = g_ppu->vram + MAP;
    if (!hud_is_up(m)) return;
    memcpy(s_was, m, sizeof s_was);
    s_swapped = 1;
    for (int r = 2; r <= 4; r++)
        for (int c = 13; c <= 19; c++) m[r * 32 + c] = 0;
    static const uint16_t icon[2][2] = { { 0x21EE, 0x21EF }, { 0x21FE, 0x21FF } };
    for (int r = 0; r < 2; r++)
        for (int c = 0; c < 2; c++) m[(2 + r) * 32 + 15 + c] = icon[r][c];
    int v = rd16(P1 + COINS) + (C.counting ? rd16(P1 + TOTAL) : 0);
    for (int c = 17; c >= 14; c--, v /= 10) m[4 * 32 + c] = (uint16_t)(0x21B0 + v % 10);
    if (s_mirror) mirror_p1(m, s_was);
}

void Mq3CoopHudEnd(void)
{
    if (s_swapped) memcpy(g_ppu->vram + MAP, s_was, sizeof s_was);
    s_swapped = 0;
}

/* ---- Set-up ----------------------------------------------------------------- */
void Mq3CoopReset(void) { memset(&C, 0, sizeof C); }

void Mq3CoopStateSave(uint8_t *b)
{
    memset(b, 0, MQ3_COOP_STATE_LEN);
    memcpy(b, "COOP", 4);
    b[4] = C.shared; b[7] = C.counting; b[5] = (uint8_t)C.purse; b[6] = (uint8_t)(C.purse >> 8);
}

/* A state from before this mod starts the purse in the next frame. */
void Mq3CoopStateLoad(const uint8_t *b)
{
    Mq3CoopReset();
    if (memcmp(b, "COOP", 4)) return;
    C.shared = b[4]; C.counting = b[7]; C.purse = b[5] | b[6] << 8;
}

static void activated(void) {}
SNES_MOD_CONSTRUCTOR(register_coop_mod) { snes_mod_register_activation_plugin(PKG, activated); }

void Mq3CoopOnRomLoaded(const uint8_t *rom, size_t size)
{
    Mq3CoopReset();
    if (s_on) return;
    const char *v = getenv("MQ3_COOP");
    if (!(v && *v ? v[0] == '1' : snes_mod_runtime_feature_enabled_c(PKG, "coop"))) return;
    char opt[16];
    v = getenv("MQ3_COOP_HUD");
    if (v && *v) s_mirror = strcmp(v, "classic") != 0;
    else if (snes_mod_runtime_feature_option_value_c(PKG, "coop", "hud", opt, sizeof opt)) s_mirror = strcmp(opt, "classic") != 0;

    static const struct { uint32_t pc; uint8_t code[3]; InterpPreOpcodeHook fn; } k[] = {
        { 0x80BCC5, { 0xA5, 0xFE, 0 }, on_level_loop },
        { 0x80BBA0, { 0x9C, 0x84, 0x04 }, on_new_game }, { 0x80E8A0, { 0x9C, 0x84, 0x04 }, on_new_game },
        { 0x81F8E2, { 0xB9, 0x84, 0x00 }, on_price }, { 0x81F938, { 0xB9, 0x84, 0x00 }, on_price },
        { 0x81F9CF, { 0xB9, 0x84, 0x00 }, on_price }, { 0x81FA0E, { 0xB9, 0x84, 0x00 }, on_price },
        { 0x81FB74, { 0xB9, 0x84, 0x00 }, on_coin }, { 0x8D9446, { 0xAD, 0x84, 0x04 }, on_bonus },
        { 0x8DE8E1, { 0xA0, 0x00, 0x00 }, on_count_begins }, { 0x8DEAA3, { 0x22, 0x00, 0x80 }, on_count_ends },
        { 0x8DE99D, { 0x22, 0xBB, 0x82 }, on_fruit_counted },
        { 0x8DEB7C, { 0x20, 0x67, 0xEC }, on_print }, { 0x8DEBFB, { 0x20, 0x67, 0xEC }, on_print },
        { 0x8DEB97, { 0xC0, 0xE8, 0x03 }, on_print }, { 0x8DEC16, { 0xC0, 0xE8, 0x03 }, on_print },
    };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
        size_t at = k[i].pc & 0x3FFFFF;
        if (at + 3 > size || memcmp(rom + at, k[i].code, k[i].pc == 0x80BCC5 ? 2 : 3)) {
            fprintf(stderr, "coop: unexpected code at $%06X, mod off\n", (unsigned)k[i].pc);
            return;
        }
    }
    /* the same code is also seen, and run, 64 banks up */
    for (size_t i = 0; i < sizeof k / sizeof *k; i++)
        if (!interp_bridge_add_pre_opcode_hook(k[i].pc, k[i].fn) || !interp_bridge_add_pre_opcode_hook(k[i].pc | 0x400000, k[i].fn)) {
            fprintf(stderr, "coop: no hook slot\n");
            return;
        }
    s_on = 1;
    fprintf(stderr, "coop: one purse, player 1's HUD %s\n", s_mirror ? "mirrored" : "classic");
}
