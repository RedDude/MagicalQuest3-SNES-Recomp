/* Two extras after the ones of the Magical Quest 1 project, for both players:
 * the run button (mod "mq3.run") and the quick costume change ("mq3.suit").
 *
 * $C1:0D69 copies each player's pad into the record (D = $0400 / $0500): +$90
 * held, +$92 new; +$94, +$96, +$98 are the buttons set for jump, action and
 * costume. The hooks at $C1:0D85 and $C1:0DC2 come right after that.
 *
 * Run. The speed +$20 climbs to a limit, $0180 on flat ground ($89:97C3, and
 * $97D3 for the armour), which $C1:39D2 and, on ice, $C1:4070 compare with it
 * on the ground and in the air. Above $0220 the walk (state 2) becomes the
 * game's own run (state 4), which the original only reaches downhill. While X
 * is held the limit is RUN_SPEED; the hooks sit on the compares, A = limit.
 * A jump keeps the run it began with, as long as X is held; a jump from a walk
 * does not become a run in the air. X does nothing if it is one of the three
 * buttons above (they can be changed in the game's options).
 *
 * Costume. +$9D = costume chosen in the bar (0, 2, 4, 6), +$9A = costumes
 * owned; the costume button puts the chosen one on (+$02 = 4 or $0C + +$9D)
 * where the game allows it. A new press of a direction with that button held
 * sets +$9D and presses the button for the game, until it takes it or a second
 * has gone by, so it can be asked for in the middle of a jump.
 *
 * MQ3_RUN=0/1 and MQ3_SUIT=0/1 override the mods' switches. */
#include "moves.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common_rtl.h"
#include "cpu_state.h"
#include "mod_runtime.h"
#include "netstate.h"
#include "snes/interp_bridge.h"

#define SDL_MAIN_HANDLED 1
#include "desktop/sdl_compat.h"

#define PKG_RUN  "mq3.run"
#define PKG_SUIT "mq3.suit"

enum { B_X = 0x0040, B_SELECT = 0x2000, B_UP = 0x0800, B_DOWN = 0x0400, B_LEFT = 0x0200, B_RIGHT = 0x0100,
       B_DIRS = 0x0F00 };
enum { FORM = 0x02, SPEED = 0x20, STATE = 0x2A, HELD = 0x90, NEW = 0x92, JUMP = 0x94, ACTION = 0x96,
       COSTUME = 0x98, OWNED = 0x9A, CHOSEN = 0x9D };
enum { FLAT_LIMIT = 0x0180, RUN_SPEED = 0x0240, ASK_FRAMES = 60 };

static int s_run, s_suit, s_stick;
static uint16_t s_hold;                         /* button of the costume change, 0 = the game's */
static SIM_STATE uint8_t s_running[2];                    /* this jump began with a run */
static SIM_STATE uint8_t s_ask[2], s_left[2];             /* costume asked for + 1, frames left */
static uint16_t s_stick_was[2];

static uint16_t rd16(uint32_t a) { return (uint16_t)(g_ram[a] | g_ram[a + 1] << 8); }
static void wr16(uint32_t a, unsigned v) { g_ram[a] = (uint8_t)v; g_ram[a + 1] = (uint8_t)(v >> 8); }
static int player(const CpuState *c) { return c->D == 0x0400 ? 0 : c->D == 0x0500 ? 1 : -1; }

/* ---- Run -------------------------------------------------------------------- */
static int run_held(uint32_t r)
{
    return (rd16(r + HELD) & B_X) && !((rd16(r + JUMP) | rd16(r + ACTION) | rd16(r + COSTUME)) & B_X);
}
static int walks(uint8_t state) { return state == 0x02 || state == 0x04; }

static void run_turn(int p, uint32_t r)
{
    int v = (int16_t)rd16(r + SPEED);
    if (!run_held(r) || !g_ram[r + STATE]) s_running[p] = 0;
    else if (walks(g_ram[r + STATE])) s_running[p] = abs(v) > FLAT_LIMIT;
}

static void on_limit(CpuState *c, uint32_t pc)
{
    (void)pc;
    int p = player(c);
    if (p < 0 || (c->A != FLAT_LIMIT && c->A != (uint16_t)-FLAT_LIMIT) || !run_held(c->D)) return;
    if (!walks(g_ram[c->D + STATE]) && !s_running[p]) return;
    c->A = c->A == FLAT_LIMIT ? RUN_SPEED : (uint16_t)-RUN_SPEED;
}

/* ---- Costume ------------------------------------------------------------------ */
/* Right stick of the p-th open controller as a direction, 0 near the middle. */
static uint16_t stick_dir(int p)
{
    int x = 0, y = 0;
#if SDL_MAJOR_VERSION >= 3
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    SDL_Gamepad *g = ids && p < n ? SDL_GetGamepadFromID(ids[p]) : NULL;
    SDL_free(ids);
    if (!g) return 0;
    x = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX); y = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTY);
#else
    SDL_GameController *g = NULL;
    for (int i = 0, seen = 0; i < SDL_NumJoysticks() && !g; i++) {
        if (!SDL_IsGameController(i)) continue;
        SDL_GameController *o = SDL_GameControllerFromInstanceID(SDL_JoystickGetDeviceInstanceID(i));
        if (o && seen++ == p) g = o;
    }
    if (!g) return 0;
    x = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_RIGHTX); y = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_RIGHTY);
#endif
    if (abs(x) < 16000 && abs(y) < 16000) return 0;
    if (abs(x) > abs(y)) return x < 0 ? B_LEFT : B_RIGHT;
    return y < 0 ? B_UP : B_DOWN;
}

static void suit_turn(int p, uint32_t r)
{
    static const struct { uint16_t dir; uint8_t chosen, owned; } k[] = {
        { B_UP, 0, 1 }, { B_LEFT, 2, 2 }, { B_DOWN, 4, 4 }, { B_RIGHT, 6, 8 } };
    uint16_t button = s_hold ? s_hold : rd16(r + COSTUME), dir = 0;
    if (rd16(r + HELD) & button) dir = rd16(r + NEW) & B_DIRS;
    if (s_stick && !Mq3Netplay()) {     /* the stick is not sent to the other PC */
        uint16_t d = stick_dir(p);
        dir |= d & ~s_stick_was[p];
        s_stick_was[p] = d;
    }
    for (size_t i = 0; dir && i < sizeof k / sizeof *k; i++)
        if ((dir & k[i].dir) && (g_ram[r + OWNED] & k[i].owned)) {
            s_ask[p] = k[i].chosen + 1;
            s_left[p] = ASK_FRAMES;
            break;
        }
    if (!s_ask[p]) return;
    int chosen = s_ask[p] - 1, form = g_ram[r + FORM], state = g_ram[r + STATE];
    if (form < 4 || form >= 0x14 || form == (form < 0x0C ? 4 : 0x0C) + chosen || !s_left[p]--
        || state == 0x6E || state == 0x82 || state == 0x84 || state == 0x90) {   /* done, or changing */
        s_ask[p] = 0;
        return;
    }
    g_ram[r + CHOSEN] = (uint8_t)chosen;
    wr16(r + HELD, rd16(r + HELD) & ~B_DOWN);                  /* not into a crouch, where it can't change */
    wr16(r + NEW, (rd16(r + NEW) & ~B_DOWN) | rd16(r + COSTUME));
}

static void on_pad(CpuState *c, uint32_t pc)
{
    (void)pc;
    int p = player(c);
    if (p < 0) return;
    if (s_run) run_turn(p, c->D);
    if (s_suit) suit_turn(p, c->D);
}

/* ---- Set-up ------------------------------------------------------------------- */
void Mq3MovesReset(void)
{
    memset(s_running, 0, sizeof s_running);
    memset(s_ask, 0, sizeof s_ask);
}

static void activated(void) {}
SNES_MOD_CONSTRUCTOR(register_moves_mods)
{
    snes_mod_register_activation_plugin(PKG_RUN, activated);
    snes_mod_register_activation_plugin(PKG_SUIT, activated);
}

static int wanted(const char *env, const char *pkg, const char *feature)
{
    const char *v = getenv(env);
    return v && *v ? v[0] == '1' : snes_mod_runtime_feature_enabled_c(pkg, feature);
}

void Mq3MovesOnRomLoaded(const uint8_t *rom, size_t size)
{
    static int hooked;
    Mq3MovesReset();
    if (hooked) return;
    s_run = wanted("MQ3_RUN", PKG_RUN, "run");
    s_suit = wanted("MQ3_SUIT", PKG_SUIT, "suit");
    if (!s_run && !s_suit) return;
    char v[16];
    if (snes_mod_runtime_feature_option_value_c(PKG_SUIT, "suit", "button", v, sizeof v) && !strcmp(v, "select")) s_hold = B_SELECT;
    if (snes_mod_runtime_feature_option_value_c(PKG_SUIT, "suit", "stick", v, sizeof v)) s_stick = !strcmp(v, "on");

    static const struct { uint32_t pc; uint8_t code[2]; InterpPreOpcodeHook fn; } k[] = {
        { 0xC10D85, { 0xAD, 0xB9 }, on_pad }, { 0xC10DC2, { 0xA5, 0x2A }, on_pad },
        { 0xC13A48, { 0xC5, 0x20 }, on_limit }, { 0xC13A68, { 0xC5, 0x20 }, on_limit },     /* right, left */
        { 0xC13AB6, { 0xC5, 0x20 }, on_limit }, { 0xC13AD8, { 0xC5, 0x20 }, on_limit },
        { 0xC13B2A, { 0xC5, 0x20 }, on_limit }, { 0xC13B4A, { 0xC5, 0x20 }, on_limit },     /* armour */
        { 0xC13B98, { 0xC5, 0x20 }, on_limit }, { 0xC13BBA, { 0xC5, 0x20 }, on_limit },
        { 0xC14089, { 0xC5, 0x20 }, on_limit }, { 0xC1409B, { 0xC5, 0x20 }, on_limit },     /* ice */
        { 0xC140C6, { 0xC5, 0x20 }, on_limit }, { 0xC140D8, { 0xC5, 0x20 }, on_limit },
    };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
        size_t at = k[i].pc & 0x3FFFFF;
        if (at + 2 > size || memcmp(rom + at, k[i].code, 2)) {
            fprintf(stderr, "moves: unexpected code at $%06X, off\n", (unsigned)k[i].pc);
            return;
        }
    }
    hooked = 1;
    for (size_t i = 0; i < sizeof k / sizeof *k; i++)
        if ((k[i].fn != on_limit || s_run) && !interp_bridge_add_pre_opcode_hook(k[i].pc, k[i].fn))
            fprintf(stderr, "moves: no hook slot\n");
    fprintf(stderr, "moves: run %s, quick costume %s\n", s_run ? "on" : "off", s_suit ? "on" : "off");
}
