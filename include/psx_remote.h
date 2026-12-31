#ifndef PSX_REMOTE_H
#define PSX_REMOTE_H

#include <tamtypes.h>

#ifdef DVRP
void psxRemoteStart(void);
void psxRemoteStop(void);
void psxRemoteClear(void);
int psxRemotePowerPressed(void);
u32 psxRemoteHeld(void);
int psxRemoteMerge(u32 *held, u32 *pressed, int repeat);
#else
#define psxRemoteStart() ((void)0)
#define psxRemoteStop() ((void)0)
#define psxRemoteClear() ((void)0)
#define psxRemotePowerPressed() 0
#define psxRemoteHeld() 0u
#define psxRemoteMerge(held, pressed, repeat) 0
#endif

#endif
