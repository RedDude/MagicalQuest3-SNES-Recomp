/*
 * Translations as mods: a package holding translation.bps (or .ips), made
 * from a translated ROM by tools/make_translation.py. When the mod is on, the
 * patch is applied to the cartridge in memory before the first frame.
 *
 * The recompiled functions (src/gen) are the Japanese ROM's. That is safe as
 * long as the patch leaves their bytes alone; the interpreter runs the rest
 * from the patched image. Check that for a new translation. The English patch
 * changes one, the reset stub at $80:B338 (its own title comes first), and
 * the interpreter is what runs that at power-on.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common_cpu_infra.h"
#include "common_rtl.h"
#include "mod_runtime.h"
#include "rom_patch.h"
#include "snes/cart.h"
#include "snes/snes.h"

/* LDA $4210 / AND #$80 / BEQ back: a wait for vblank with the NMI on. The NMI
 * reads $4210 too, which clears the bit, so the loop only ends when its read
 * falls in the few clocks before the NMI is taken. This machine takes the NMI
 * first, always. $4212 has the same bit and reading does not clear it. */
static void mend_waits(uint8_t *rom, size_t size, const uint8_t *was, size_t was_size)
{
    static const uint8_t loop[] = { 0xAD, 0x10, 0x42, 0x29, 0x80, 0xF0, 0xF9 };
    for (size_t i = 0; i + sizeof loop <= size; i++)
        if (!memcmp(rom + i, loop, sizeof loop) && (i + sizeof loop > was_size || memcmp(was + i, loop, sizeof loop)))
            rom[i + 1] = 0x12;
}

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *d = NULL;
    long n = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (n > 0 && fseek(f, 0, SEEK_SET) == 0 && (d = malloc((size_t)n)) && fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); d = NULL; }
    fclose(f);
    *size = (size_t)n;
    return d;
}

static void apply(const char *package)
{
    static const char *applied;
    if (!snes_mod_runtime_feature_enabled_c(package, "translation")) return;
    if (applied) { fprintf(stderr, "translation: %s is on already, %s left out\n", applied, package); return; }

    char dir[1024], path[1100];
    uint8_t *patch = NULL, *rom = NULL, *full;
    size_t patch_size = 0, size = 0, top = 0x400000;
    if (!snes_mod_runtime_package_root_c(package, NULL, dir, sizeof dir)) dir[0] = 0;
    static const char *const names[] = { "translation.bps", "translation.ips" };
    for (int i = 0; i < 2 && !patch; i++) {
        snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        patch = read_file(path, &patch_size);
    }
    if (!patch) { fprintf(stderr, "translation: no patch file in %s\n", dir); return; }

    Cart *cart = g_snes->cart;
    RomPatchStatus st = snes_rom_patch_apply(cart->rom, cart->romImageSize, patch, patch_size, top, &rom, &size);
    free(patch);
    if (st != kRomPatch_Ok) { fprintf(stderr, "translation: %s: %s\n", path, snes_rom_patch_status_text(st)); return; }

    mend_waits(rom, size, cart->rom, cart->romImageSize);

    /* 4 MB, the whole HiROM space: past 2 MB the rest repeats to the end. */
    full = size >= 0x200000 ? malloc(top) : NULL;
    if (!full) { free(rom); fprintf(stderr, "translation: bad image\n"); return; }
    memcpy(full, rom, size);
    for (size_t part = size > 0x200000 ? size - 0x200000 : size, at = size; at < top; at++) full[at] = full[at - part];
    free(rom);
    free(cart->rom);
    cart->rom = full;
    cart->romSize = (uint32_t)top;
    g_rom = full;
    applied = package;
    fprintf(stderr, "translation: %s on\n", package);
}

static void english(void) { apply("mq3.english"); }
static void ptbr(void) { apply("mq3.ptbr"); }

SNES_MOD_CONSTRUCTOR(register_translation_mods)
{
    snes_mod_register_activation_plugin("mq3.english", english);
    snes_mod_register_activation_plugin("mq3.ptbr", ptbr);
}
