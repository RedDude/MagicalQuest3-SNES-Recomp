#ifndef MQ3_BLOCKS_H
#define MQ3_BLOCKS_H
#include <stddef.h>
#include <stdint.h>
/* The pictures a sprite pass is made for. */
enum { MQ3_VIEW_GAME, MQ3_VIEW_A, MQ3_VIEW_B,
       MQ3_VIEW_ENDS, MQ3_VIEWS = MQ3_VIEW_ENDS + 4 };    /* with one view per player: the ends of both */
void Mq3BlocksInstall(int (*wanted)(void), int debug);
void Mq3BlocksBuilt(int view, uint8_t *oam);    /* a pass is done; oam = $7E:0100 as it left it */
void Mq3BlocksUploads(void);                    /* before the NMI may take the upload list */
void Mq3BlocksShown(void);                      /* the last passes are now the ones on screen */
void Mq3BlocksUse(int view);                    /* add this picture's sprites to the PPU */
void Mq3BlocksEndField(void);
void Mq3BlocksReset(void);
void Mq3BlocksStateLoaded(void);
/* The sprites found, for a rollback snapshot. */
size_t Mq3BlocksListsBound(void);
size_t Mq3BlocksListsSave(uint8_t *out);
int  Mq3BlocksListsLoad(const uint8_t *in, size_t size);
#endif
