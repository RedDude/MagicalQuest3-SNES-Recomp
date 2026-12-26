#ifndef MQ3_NETSTATE_H
#define MQ3_NETSTATE_H
#include <stddef.h>

/* SIM_STATE marks a host variable that a later frame reads back (hooks that
 * remember something between calls). Rollback rewinds the guest's RAM, not our
 * variables, so the marked ones share one section of the executable, which
 * src/netstate.c copies into every rollback snapshot.
 *
 * Mark a new variable when its value can change what a frame writes to RAM or
 * VRAM. Not: options, what is filled once at ROM load, pixels, pointers, and
 * anything that depends on whose PC this is. (The struct S of split.c and the
 * purse of coop.c are in every state already, through Mq3SplitSaveLoad.) */
#if defined(_WIN32) && defined(__GNUC__)
#define SIM_STATE __attribute__((section(".mqsim$m")))
#elif defined(__ELF__) && defined(__GNUC__)
#define SIM_STATE __attribute__((section("mqsim")))
#else
#define SIM_STATE                      /* no section: this build can not do rollback */
#endif

size_t Mq3SimStateBound(void);
size_t Mq3SimStateSave(void *out, size_t capacity);
int    Mq3SimStateLoad(const void *in, size_t size);

/* 1 during an online match: nothing read from this machine alone (keyboard,
 * stick, window size) may reach the simulation. */
int Mq3Netplay(void);
/* The rollback runs this frame again: its picture will not be seen. */
int Mq3Replaying(void);
/* One whole view per player in place of two halves: online, or MQ3_SOLO=1|2. */
int Mq3Solo(void);
/* Whose view this PC shows: 0 player 1, 1 player 2. For drawing only. */
int Mq3SoloPlayer(void);
/* Dev aid MQ3_BOT, see netstate.c. */
void Mq3BotFrame(void);
#endif
