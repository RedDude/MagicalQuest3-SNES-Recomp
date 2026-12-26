#ifndef MQ3_REGIONS_H
#define MQ3_REGIONS_H
#include <stddef.h>
#include <stdint.h>
void Mq3RegionsOnRomLoaded(const uint8_t *rom, size_t size);
void Mq3RegionsScan(void);
int  Mq3RegionsIsWatcher(uint32_t obj);
int  Mq3RegionsIsRaster(uint32_t obj);
void Mq3RegionsTiles(int camx, int camy);
void Mq3RegionsGameTiles(int camx, int camy);
void Mq3RegionsColours(int camx, int cam1x);
#endif
