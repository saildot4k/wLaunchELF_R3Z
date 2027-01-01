#ifndef HDD_SYSTEM_PASSWORDS_H
#define HDD_SYSTEM_PASSWORDS_H

#include <stdint.h>

#define HDD_DEVCTL_SYSTEM_PASSWORDS 0x4c530102
enum { HDD_PW_NET, HDD_PW_SYSTEM, HDD_PW_COUNT };

/* A zero mask queries missing password pairs. Only the exact mask returned
 * by that query authorizes a repair of the same two main partitions. */
typedef struct {
    uint32_t sector[HDD_PW_COUNT];
    uint32_t repair;
} HddSystemPasswords;

#endif
