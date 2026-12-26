/*
 * Magical Quest 3 (Mickey to Donald: Magical Adventure 3) - desktop host shim.
 * Identity and hooks only; the host is the framework's
 * (snesrecomp/runner/src/desktop/host_main.h).
 */
#include <string.h>
#include "host_main.h"
#include "game_rtl.h"
#include "common_rtl.h"
#include "split.h"
#include "cheats.h"
#include "coop.h"
#include "moves.h"
#include "fill.h"
#include "snesrecomp_rom_identity.h"  /* generated from rom_identity.txt */

#ifndef __ANDROID__
#define SDL_MAIN_HANDLED 1
#endif
#include "desktop/sdl_compat.h"

#ifndef SNES_GAME_VERSION
#define SNES_GAME_VERSION "dev"
#endif

static void on_rom_loaded(const uint8_t *rom, size_t size)
{
    Mq3SplitOnRomLoaded(rom, size);
    Mq3CheatsOnRomLoaded(rom, size);
    Mq3CoopOnRomLoaded(rom, size);
    Mq3MovesOnRomLoaded(rom, size);
    Mq3FillOnRomLoaded(rom, size);
}

static int draw_frame(uint8_t *dst, size_t pitch, const uint8_t *field, int fw, int fh, double alpha)
{
    static uint32_t whole[512 * 224];
    const int top = fh < 224 ? (224 - fh) * 2 / 3 : 0;  /* cut above and below, 10 : 5 (src/fill.c) */
    uint8_t *to = dst;
    size_t pt = pitch;
    if (top) { to = (uint8_t *)whole; pt = (size_t)fw * 4; }
    int drawn = Mq3SplitDrawFrame(to, pt, field, fw, top ? 224 : fh, alpha);
    if (!top && !Mq3CheatsVisible()) return drawn;
    if (!drawn)
        for (int y = 0; y < (top ? 224 : fh); y++) memcpy(to + (size_t)y * pt, field + (size_t)y * 256 * 4, 256 * 4);
    to += (size_t)top * pt;
    if (Mq3CheatsVisible()) Mq3CheatsDraw(to, pt, fw, fh, top);
    if (top)
        for (int y = 0; y < fh; y++) memcpy(dst + (size_t)y * pitch, to + (size_t)y * pt, (size_t)fw * 4);
    return 1;
}

static void end_sim_frame(const uint8_t *field, unsigned number)
{
    Mq3FillEndFrame(field);
    Mq3SplitEndSimFrame(field, number);
}

static const SnesDesktopHostGame kGameHost = {
    .on_rom_loaded       = on_rom_loaded,
    .before_run_frame    = Mq3CheatsBeforeFrame,
    .end_sim_frame       = end_sim_frame,
    .prepare_frame       = Mq3PrepareFrame,
    .draw_frame          = draw_frame,
    .display_name        = "Magical Quest 3",
    .window_title        = "Magical Quest 3",
    .region              = SNESRECOMP_ROM_REGION,
    .rom_file            = SNESRECOMP_ROM_FILE,
    .expected_sha256_hex = SNESRECOMP_ROM_EXPECTED_SHA256,
    .expected_crc32_hex  = SNESRECOMP_ROM_EXPECTED_CRC32,
    .game_id             = SNESRECOMP_ROM_GAME_ID,
    .build_version       = SNES_GAME_VERSION,
    .game_info           = &kGameInfo,
    .num_players         = 2,
    .sram_path           = "saves/save.srm",
};

#ifndef __ANDROID__
#undef main
#endif
int main(int argc, char **argv)
{
    return snesrecomp_desktop_main(&kGameHost, argc, argv);
}
