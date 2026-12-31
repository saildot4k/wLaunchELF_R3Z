#ifndef HDD_FORMAT_PSX_H
#define HDD_FORMAT_PSX_H

#include <stdint.h>

typedef enum {
    PSX_LAYOUT_UNFORMATTED,
    PSX_LAYOUT_REBUILD_ONLY,
    PSX_LAYOUT_PRESERVABLE
} PsxLayout;

typedef enum { PSX_KEEP_SYSTEM, PSX_REBUILD } PsxFormatMode;

typedef struct {
    uint32_t max_sectors;
    int max_gb;
    int lba48;
    PsxLayout layout;
    int min_keep_gb;
    int remove_count;
} PsxFormatLimits;

int psxFormatProbe(PsxFormatLimits *limits);
uint32_t psxFormatTarget(const PsxFormatLimits *limits, int gb);
int psxFormatExecute(const PsxFormatLimits *limits, int gb, PsxFormatMode mode,
                     int *started, const char **stage);

#endif
