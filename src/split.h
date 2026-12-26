#ifndef MQ3_SPLIT_H
#define MQ3_SPLIT_H
#include <stddef.h>
#include <stdint.h>
#include "cheats.h"
struct SaveLoadInfo;
void Mq3SplitOnRomLoaded(const uint8_t *rom, size_t size);
void Mq3SplitBeginField(void);
void Mq3SplitEndSimFrame(const uint8_t *field, unsigned number);
int  Mq3SplitDrawFrame(uint8_t *dst, size_t pitch, const uint8_t *field, int fw, int fh, double alpha);
void Mq3SplitReset(void);
void Mq3SplitStateLoaded(void);
void Mq3SplitRewound(void);             /* it was a rollback, not a save state */
void Mq3SplitBeforeRun(void);
void Mq3SplitSaveLoad(struct SaveLoadInfo *sli);
void Mq3PrepareFrame(int drawable_w, int drawable_h, int *fw, int *fh);
int  Mq3SplitPanes(Mq3Pane pane[2]);
#endif
