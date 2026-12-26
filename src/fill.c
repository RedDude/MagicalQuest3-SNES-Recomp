/* Full height (mod "mq3.fill"): in a level the game keeps 10 lines at the top
 * and 5 at the bottom blank, for time to upload tiles. They are cut off and the
 * host enlarges what is left. Menus, the title and the map use all 224 lines.
 *
 * The cut starts when the level's main loop runs ($80:BCC1) and ends when the
 * screen goes dark without it, so both changes fall in a black picture. A room
 * that does draw on those lines keeps them until the next dark screen.
 * MQ3_FILL=0/1 overrides the mod's switch. */
#include "fill.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "common_rtl.h"
#include "cpu_state.h"
#include "mod_runtime.h"
#include "netstate.h"
#include "snes/interp_bridge.h"
#include "desktop/sdl_compat.h"

#define PKG_FILL "mq3.fill"
enum { W = 256, H = 224, TOP = 10, BOTTOM = 5 };

static int s_on, s_level, s_age, s_drawn;

static void on_loop_top(CpuState *c, uint32_t pc) { (void)c; (void)pc; s_level = 1; s_age = 0; }

static int blank(const uint32_t *px, int n)
{
    uint32_t any = 0;
    for (int i = 0; i < n; i++) any |= px[i];
    return !(any & 0xFFFFFF);
}

void Mq3FillEndFrame(const uint8_t *field)
{
    if (!s_on || !field || Mq3Replaying()) return;
    const uint32_t *px = (const uint32_t *)field;
    int dark = !(g_ram[0x66] & 0x0F) || (g_ram[0x66] & 0x80);
    if (s_age < 1000) s_age++;
    if (dark) {
        s_drawn = 0;
        if (s_age > 3) s_level = 0;
    } else if (!blank(px, TOP * W) || !blank(px + (H - BOTTOM) * W, BOTTOM * W)) s_drawn = 1;
}

static int cut(void) { return s_on && s_level && !s_drawn; }
int Mq3FillOn(void) { return s_on; }
int Mq3FillTop(void) { return cut() ? TOP : 0; }
int Mq3FillLines(void) { return cut() ? H - TOP - BOTTOM : H; }
void Mq3FillReset(void) { s_level = s_drawn = 0; }

static void activated(void) {}
SNES_MOD_CONSTRUCTOR(register_fill_mod) { snes_mod_register_activation_plugin(PKG_FILL, activated); }

void Mq3FillOnRomLoaded(const uint8_t *rom, size_t size)
{
    (void)rom; (void)size;
    Mq3FillReset();
    if (s_on) return;
    const char *v = getenv("MQ3_FILL");
    if (v && *v ? v[0] != '1' : !snes_mod_runtime_feature_enabled_c(PKG_FILL, "fill")) return;
    s_on = interp_bridge_add_pre_opcode_hook(0x80BCC1, on_loop_top);
    fprintf(stderr, "fill: black lines cut %s\n", s_on ? "on" : "off: no hook slot");
}
