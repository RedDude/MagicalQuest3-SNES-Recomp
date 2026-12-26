#ifndef MQ3_CHEATS_H
#define MQ3_CHEATS_H
#include <stddef.h>
#include <stdint.h>
/* One camera's part of the picture: columns x0 .. x0+w-1 show the world from
 * (camx, camy), whose picture starts at column org. */
typedef struct { int x0, w, org, camx, camy; } Mq3Pane;

void Mq3CheatsOnRomLoaded(const uint8_t *rom, size_t size);
void Mq3CheatsBeforeFrame(void);        /* once per simulated frame: keys and cheats */
void Mq3CheatsEndFrame(void);
int  Mq3CheatsVisible(void);            /* something to draw over the picture */
/* dst: the first line shown; top: lines of the game's picture before it. */
void Mq3CheatsDraw(uint8_t *dst, size_t pitch, int fw, int fh, int top);

/* src/debug_view.c */
enum { MQ3_VIEW_TILES = 1, MQ3_VIEW_BODIES = 2, MQ3_VIEW_CAMERA = 4, MQ3_VIEW_SPAWNS = 8 };
void Mq3ViewOnRomLoaded(const uint8_t *rom, size_t size);
void Mq3ViewEndFrame(void);
void Mq3ViewReset(void);
void Mq3ViewDraw(uint32_t *px, int stride, int fw, int fh, unsigned what);
#endif
