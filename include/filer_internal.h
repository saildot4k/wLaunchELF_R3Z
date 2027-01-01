#ifndef FILER_INTERNAL_H
#define FILER_INTERNAL_H

#include "filer_shared.h"

#ifdef ULE_DEBUG_BUILD
#ifndef FILEOP_TRACE
#define FILEOP_TRACE 1
#endif
#else
#undef FILEOP_TRACE
#define FILEOP_TRACE 0
#endif

#define MC_ATTR_norm_folder 0x8427  //Normal folder on PS2 MC
#define MC_ATTR_norm_file 0x8497    //file (PS2/PS1) on PS2 MC

#ifdef DVRP
extern int latestDVRPMount;
#endif

#if defined(ETH) || defined(UDPFS)
extern int host_error;
extern int host_ready;
extern int host_use_Bsl;
#endif

void unmountHddPartiesNotNeededByClipboard(void);

#endif
