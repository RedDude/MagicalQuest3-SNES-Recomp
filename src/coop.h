#ifndef MQ3_COOP_H
#define MQ3_COOP_H
#include <stddef.h>
#include <stdint.h>
enum { MQ3_COOP_STATE_LEN = 16 };
void Mq3CoopOnRomLoaded(const uint8_t *rom, size_t size);
void Mq3CoopReset(void);
void Mq3CoopHudBegin(void);             /* around the drawing of a field */
void Mq3CoopHudEnd(void);
void Mq3CoopStateSave(uint8_t *b);      /* MQ3_COOP_STATE_LEN bytes of a save state */
void Mq3CoopStateLoad(const uint8_t *b);
int  Mq3CoopShared(void);               /* the coins are one purse now */
int  Mq3CoopCoinMax(void);
void Mq3CoopCoinsSet(int v);
#endif
