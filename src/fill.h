#ifndef MQ3_FILL_H
#define MQ3_FILL_H
#include <stddef.h>
#include <stdint.h>
void Mq3FillOnRomLoaded(const uint8_t *rom, size_t size);
void Mq3FillReset(void);
void Mq3FillEndFrame(const uint8_t *field);     /* the game's own 256 x 224 picture */
int  Mq3FillOn(void);
int  Mq3FillTop(void);                          /* lines cut now at the top, 0 = none */
int  Mq3FillLines(void);                        /* lines shown now, 224 = all */
#endif
