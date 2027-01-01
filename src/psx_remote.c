#include "launchelf.h"
#include "init.h"
#include "psx_remote.h"
#include <librm.h>

// RMMANX alternates between two 128-byte DMA samples.
static u8 remoteBuffer[256] __attribute__((aligned(64)));
static int remoteOpen;
static int powerHeld;
static u32 previousCommand;
static u64 repeatAt;
static int repeats;

void psxRemoteClear(void)
{
	previousCommand = 0;
	repeatAt = 0;
	repeats = 0;
}

void psxRemoteStart(void)
{
	if (!console_is_PSX || remoteOpen || !loadPsxRemoteModules())
		return;
	if (RMMan_Init() <= 0)
		return;

	memset(remoteBuffer, 0, sizeof(remoteBuffer));
	SyncDCache(remoteBuffer, remoteBuffer + sizeof(remoteBuffer));
	if (RMMan_Open(1, 0, remoteBuffer) <= 0) {
		RMMan_End();
		return;
	}
	remoteOpen = 1;
}

void psxRemoteStop(void)
{
	if (remoteOpen) {
		RMMan_Close(1, 0);
		RMMan_End();
		remoteOpen = 0;
	}
	powerHeld = 0;
	psxRemoteClear();
}

static u32 readRemoteCommand(void)
{
	struct remote_data data = {0};
	u32 key;

	if (!remoteOpen)
		return 0;
	RMMan_Read(1, 0, &data);
	if (data.status != RM_KEYPRESSED)
		return 0;
	key = data.button;
	// DESR modes 1, 2 and 3 differ only in the device byte.
	if ((key & 0xff) == RM_DESR_MODE_2 || (key & 0xff) == RM_DESR_MODE_3)
		key = (key & ~0xffu) | RM_DESR_MODE_1;
	return key;
}

int psxRemotePowerPressed(void)
{
	u32 key = readRemoteCommand();
	int down = key == RM_DESR_POWER || key == RM_DESR_POWER_OFF ||
	           key == RM_PS2_POWER || key == RM_PS2_POWEROFF || key == RM_DVD_POWER;
	int pressed = down && !powerHeld;

	powerHeld = down;
	return pressed;
}

static u32 remoteButton(u32 key)
{
	// The 16 pad commands encode the PAD bit index in bits 20..23.
	// Pass Cross/Back and Circle through so the UI applies swapKeys once.
	if ((key & ~0x00f00000u) == RM_DESR_SELECT ||
	    (key & ~0x00f00000u) == RM_PS2_SELECT)
		return 1u << (key >> 20);

	switch (key) {
		case RM_DESR_ENTER:
		case RM_DVD_ENTER:
			return swapKeys ? PAD_CROSS : PAD_CIRCLE;
		case RM_DESR_RETURN:
		case RM_DVD_RETURN:
			return swapKeys ? PAD_CIRCLE : PAD_CROSS;
		case RM_DVD_UP:    return PAD_UP;
		case RM_DVD_RIGHT: return PAD_RIGHT;
		case RM_DVD_DOWN:  return PAD_DOWN;
		case RM_DVD_LEFT:  return PAD_LEFT;
		default:           return 0;
	}
}

u32 psxRemoteHeld(void)
{
	return remoteButton(readRemoteCommand());
}

// Only the UI thread consumes remote samples, including in DS34 builds.
int psxRemoteMerge(u32 *held, u32 *pressed, int repeat)
{
	u32 command = readRemoteCommand();
	u32 key = remoteButton(command);

	*held |= key;
	// Saving a new button mapping while Enter is held is not a second press.
	if (command != previousCommand) {
		*pressed |= key;
		previousCommand = command;
		repeats = 0;
		repeatAt = Timer() + 400;
	} else if (key && repeat && Timer() > repeatAt) {
		*pressed |= key;
		repeatAt = Timer() + (repeats++ < 20 ? 83 : 40);
	}
	return key != 0;
}
