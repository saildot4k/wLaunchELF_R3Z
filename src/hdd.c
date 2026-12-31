//--------------------------------------------------------------
//File name:    hdd.c
//--------------------------------------------------------------
#include "launchelf.h"
#include "hdd_header_injector.h"
#include "hdd_format.h"
#include "hdd_system_passwords.h"
#include "init.h"

#define MAX_PARTGB 128                  //Partition MAX in GB
#define MAX_PARTMB (MAX_PARTGB * 1024)  //Partition MAX in MB
#define MIN_PARTMB 8                    //Smallest APA extent in MiB
#define PART_STEP_MB 128                //Picker increment above the mini partition

typedef struct
{
	char Name[MAX_PART_NAME + 1];
	u64 RawSize;
	u64 FreeSize;
	u64 RetryAt;
	int Usage;  // 0 pending, 1 valid, negative I/O error
	GameInfo Game;  //Intended for HDL game info, implemented through IRX module
	int Count;
	int Treatment;
} PARTYINFO;

enum {               //For Treatment codes
	TREAT_PFS = 0,   //PFS partition for normal file access
	TREAT_HDL_RAW,   //HDL game partition before reading GameInfo data
	TREAT_HDL_GAME,  //HDL game partition after reading GameInfo data
	TREAT_SYSTEM,    //System partition that must never be modified (__mbr)
	TREAT_NOACCESS   //Inaccessible partition, in fact all other partitions
};

enum {  //For menu commands
	CREATE = 0,
	REMOVE,
	RENAME,
	INJECT_HEADER,
	REPAIR_PASSWORDS,
	VIEW_SYSTEM_CNF,
	EXPAND,
	FORMAT,
	ENABLE_HDD_BOOT,
	NUM_MENU
};

enum {
	HEADER_INJECT_THIS_PARTITION = 0,
	HEADER_INJECT_MATCHING_PARTITIONS,
	HEADER_INJECT_MATCHING_CREATE_MISSING,
	HEADER_INJECT_CANCEL
};

enum {
	HEADER_CREATE_PROMPT_CANCEL = -1,
	HEADER_CREATE_PROMPT_SKIP = 0,
	HEADER_CREATE_PROMPT_CREATE = 1
};

#define SECTORS_PER_MB 2048  //Divide by this to convert from sector count to MB
#define MB 1048576
#define HDD_PARTITION_CREATE_CANCELLED (-EINTR)

/* local fallback for newer SDKs that do not provide floatlib degree trig helpers */
#ifndef WLE_DEG_TO_RADF
#define WLE_DEG_TO_RADF(_deg) ((float)(_deg) * 0.01745329251994329577f)
#endif
#ifndef cosdgf
#define cosdgf(_deg) cosf(WLE_DEG_TO_RADF(_deg))
#endif
#ifndef sindgf
#define sindgf(_deg) sinf(WLE_DEG_TO_RADF(_deg))
#endif

static PARTYINFO PartyInfo[MAX_PARTITIONS];
static int numParty;
static u32 hddSize, hddApaSize, hddFree, hddFreeSpace, hddUsed;
static int hddConnected, hddRealStatus, hddProbeError;
static unsigned hddFilesystem;
static HddSystemPasswords systemPasswords;
static int bootFlag;
static HddHeaderSourcePartition hdd_header_source_partitions[MAX_PARTITIONS];

// The APA directory also needs a free handle. Do not displace the last
// active partition or a filesystem backing a mounted virtual memory card.
static int reserveHddSlot(void)
{
	int i;

	for (i = 0; i < MOUNT_LIMIT; i++)
		if (!mountedParty[i][0] && Party_vmcIndex[i] < 0)
			return i;
	for (i = 0; i < MOUNT_LIMIT; i++) {
		if (i == latestMount || Party_vmcIndex[i] >= 0)
			continue;
		unmountParty(i);
		if (!mountedParty[i][0])
			return i;
	}
	return -EBUSY;
}

static int findUsageMount(const char *party)
{
	int i;
	for (i = 0; i < MOUNT_LIMIT; i++) {
		if (!strcmp(mountedParty[i], party)) {
			latestMount = i;
			return i;
		}
	}
	return -1;
}

static int readPfsUsage(const char *party, u64 *freeMB)
{
	char pfs[] = "pfs0:";
	int slot = findUsageMount(party);
	int ret, zones, zoneSize;

	if (slot < 0) {
		slot = reserveHddSlot();
		if (slot < 0)
			return slot;
		pfs[3] = '0' + slot;
		// Retain the same access mode as the browser. A bad partition
		// must not cause retries that evict other working mounts.
		ret = fileXioMount(pfs, party, FIO_MT_RDWR);
		if (ret < 0)
			return ret;
		strcpy(mountedParty[slot], party);
		latestMount = slot;
	}
	pfs[3] = '0' + slot;
	zones = fileXioDevctl(pfs, PDIOC_ZONEFREE, NULL, 0, NULL, 0);
	if (zones < 0)
		return zones;
	zoneSize = fileXioDevctl(pfs, PDIOC_ZONESZ, NULL, 0, NULL, 0);
	if (zoneSize <= 0)
		return zoneSize < 0 ? zoneSize : -EIO;
	*freeMB = (u64)zones * zoneSize / MB;
	return 0;
}

// Only one probe may use fileXio at a time. Publish its result on the
// UI thread, against the original selection even if the cursor has moved.
static int usageThread = -1;
static struct {
	char party[sizeof("hdd0:") + MAX_PART_NAME];
	int index, result;
	u64 freeMB;
} probe;

static void probeUsage(void *arg)
{
	(void)arg;
	probe.result = readPfsUsage(probe.party, &probe.freeMB);
	ExitThread();
}

static void storeUsage(void)
{
	PARTYINFO *part = &PartyInfo[probe.index];
	int result = probe.result;

	if (result == 0 && (!part->RawSize || probe.freeMB > part->RawSize))
		result = -EIO;
	part->RetryAt = 0;
	if (result == 0) {
		part->FreeSize = probe.freeMB;
		part->Usage = 1;
	} else {
		part->Usage = result;
		if (result == -EBUSY || result == -EMFILE || result == -ENFILE || result == -EAGAIN)
			part->RetryAt = Timer() + 1000;
	}
}

static int finishUsageProbe(void)
{
	ee_thread_status_t status;

	if (usageThread < 0)
		return 0;
	if (ReferThreadStatus(usageThread, &status) >= 0 && status.status != THS_DORMANT)
		return 0;
	DeleteThread(usageThread);
	usageThread = -1;
	storeUsage();
	return 1;
}

void waitForHddUsageProbe(void)
{
	while (usageThread >= 0 && !finishUsageProbe())
		DelayThread(1000);
}

static void releaseUsageMounts(void)
{
	int i;
	waitForHddUsageProbe();
	for (i = 0; i < MOUNT_LIMIT; i++)
		if (mountedParty[i][0] && Party_vmcIndex[i] < 0)
			unmountParty(i);
}

static int pollHddUsage(int selected, u64 lastMove)
{
	static u8 stack[8192] __attribute__((aligned(16)));
	ee_thread_status_t ui;
	ee_thread_t thread = {0};
	PARTYINFO *part;
	int redraw = finishUsageProbe();
	u64 now = Timer();

	if (usageThread >= 0) {
		// Give the lower-priority worker time even when vsync busy-waits.
		DelayThread(1000);
		return 0;
	}
	if (selected < 0 || selected >= numParty || now - lastMove < 180)
		return redraw;
	part = &PartyInfo[selected];
	if (part->Treatment != TREAT_PFS)
		return redraw;
	if (part->Usage < 0 && (!part->RetryAt || now < part->RetryAt))
		return redraw;

	snprintf(probe.party, sizeof(probe.party), "hdd0:%s", part->Name);
	if (part->Usage == 1) {
		findUsageMount(probe.party);
		return redraw;
	}
	probe.index = selected;
	probe.result = -EIO;
	thread.func = (void *)probeUsage;
	thread.stack = stack;
	thread.stack_size = sizeof(stack);
	thread.gp_reg = &_gp;
	thread.initial_priority = 65;
	if (ReferThreadStatus(GetThreadId(), &ui) >= 0 && ui.current_priority < 127)
		thread.initial_priority = ui.current_priority + 1;
	usageThread = CreateThread(&thread);
	if (usageThread >= 0) {
		if (StartThread(usageThread, NULL) >= 0)
			return redraw;
		DeleteThread(usageThread);
		usageThread = -1;
	}
	// Low-memory fallback for a kernel that cannot create a worker.
	probe.result = readPfsUsage(probe.party, &probe.freeMB);
	storeUsage();
	return 1;
}

static int getCenteredListTop(int selected, int count, int rows)
{
	int top, max_top, center_row;

	if (rows <= 0 || count <= rows)
		return 0;

	if (selected < 0)
		selected = 0;
	else if (selected >= count)
		selected = count - 1;

	center_row = (rows - 1) / 2;
	max_top = count - rows;
	top = selected - center_row;

	if (top < 0)
		top = 0;
	else if (top > max_top)
		top = max_top;

	return top;
}

const char *hddManagerTitle(void)
{
	return console_is_PSX ? LNG(HDD_Manager_Title) : LNG(PS2_HDD_MANAGER);
}

int readHddPrompt(int *ready)
{
	waitPadReady(0, 0);
	return promptInputReady(ready) && readpad_noRepeat() && new_pad;
}

static int HddConfirmTwoButtonDialog(const char *message, const char *decline_label)
{
	char msg[512];
	int dh, dw, dx, dy;
	int sel = 0, a = 6, b = 4, c = 2, n, tw;
	int i, len, ret;
	int left_x, right_x, y;
	int button_width;
	int event, post_event = 0, ready = 0;

	snprintf(msg, sizeof(msg), "%s", message);
	msg[sizeof(msg) - 1] = '\0';

	for (i = 0, n = 1; msg[i] != 0; i++) {
		if (msg[i] == '\n') {
			msg[i] = 0;
			n++;
		}
	}
	for (i = len = tw = 0; i < n; i++) {
		ret = printXY(&msg[len], 0, 0, 0, FALSE, 0);
		if (ret > tw)
			tw = ret;
		len += strlen(&msg[len]) + 1;
	}

	button_width = (strlen(LNG(OK)) + strlen(decline_label) + 6) * FONT_WIDTH;
	if (tw < button_width)
		tw = button_width;

	dh = FONT_HEIGHT * (n + 1) + 2 * 2 + a + b + c;
	dw = 2 * 2 + a * 2 + tw;
	dx = (SCREEN_WIDTH - dw) / 2;
	dy = (SCREEN_HEIGHT - dh) / 2;
	left_x = dx + a + FONT_WIDTH;
	right_x = dx + dw - a - (strlen(decline_label) + 1) * FONT_WIDTH;
	y = dy + a + b + 2 + n * FONT_HEIGHT;

	event = 1;
	while (1) {
		if (readHddPrompt(&ready)) {
			if (new_pad & PAD_LEFT) {
				event |= 2;
				sel = 0;
			} else if (new_pad & PAD_RIGHT) {
				event |= 2;
				sel = 1;
			} else if ((!swapKeys && new_pad & PAD_CROSS) || (swapKeys && new_pad & PAD_CIRCLE)) {
				ret = -1;
				break;
			} else if ((swapKeys && new_pad & PAD_CROSS) || (!swapKeys && new_pad & PAD_CIRCLE)) {
				ret = (sel == 0) ? 1 : -1;
				break;
			}
		}

		if (event || post_event) {
			drawPopSprite(setting->color[COLOR_BACKGR],
			              dx, dy,
			              dx + dw, (dy + dh));
			drawFrame(dx, dy, dx + dw, (dy + dh), setting->color[COLOR_FRAME]);
			for (i = len = 0; i < n; i++) {
				printXY(&msg[len], dx + 2 + a, (dy + a + 2 + i * FONT_HEIGHT), setting->color[COLOR_TEXT], TRUE, 0);
				len += strlen(&msg[len]) + 1;
			}

			printXY(LNG(OK), left_x, y, setting->color[COLOR_TEXT], TRUE, 0);
			printXY(decline_label, right_x, y, setting->color[COLOR_TEXT], TRUE, 0);
			if (sel == 0)
				drawChar(LEFT_CUR, left_x - FONT_WIDTH, y, setting->color[COLOR_TEXT]);
			else
				drawChar(LEFT_CUR, right_x - FONT_WIDTH - 1, y, setting->color[COLOR_TEXT]);
		}
		drawMsg(hddManagerTitle());
		post_event = event;
		event = 0;
	}
	drawSprite(setting->color[COLOR_BACKGR], dx, dy, dx + dw + 1, (dy + dh) + 1);
	drawScr();
	drawSprite(setting->color[COLOR_BACKGR], dx, dy, dx + dw + 1, (dy + dh) + 1);
	drawScr();
	return ret;
}

static int hddConfirm(const char *message)
{
	return HddConfirmTwoButtonDialog(message, LNG(CANCEL));
}

static int ConfirmProtectedPartitionCreate(const char *party, int skip_instead_of_cancel)
{
	if (party == NULL || strncmp(party, "__", 2))
		return 1;

	if (skip_instead_of_cancel)
		return (HddConfirmTwoButtonDialog(LNG(Protected_Partition_Create_Warning), LNG(Skip)) == 1);

	return (hddConfirm(LNG(Protected_Partition_Create_Warning)) == 1);
}

static char DbgMsg[MAX_TEXT_LINE * 30];

typedef struct
{
	const char *ShortText;
	const char *InfoText;
} HDDSTATUSINFO;

static HDDSTATUSINFO GetHddStatusInfo(int status)
{
	switch (status) {
		case 3: return (HDDSTATUSINFO){LNG(HDD_None), LNG(HDD_Info_NO_HDD)};
		case 2: return (HDDSTATUSINFO){LNG(HDD_Locked), LNG(HDD_Info_LOCKED)};
		case 1: return (HDDSTATUSINFO){LNG(HDD_No_APA), LNG(HDD_Info_NO_APA)};
		case 0: return (HDDSTATUSINFO){LNG(HDD_Ready), LNG(HDD_Info_READY)};
		case -1: return (HDDSTATUSINFO){"EPERM", LNG(HDD_Info_EPERM)};
		case -2: return (HDDSTATUSINFO){"ENOENT", LNG(HDD_Info_ENOENT)};
		case -3: return (HDDSTATUSINFO){"ESRCH", LNG(HDD_Info_ESRCH)};
		case -5: return (HDDSTATUSINFO){"EIO", LNG(HDD_Info_EIO)};
		case -6: return (HDDSTATUSINFO){"ENXIO", LNG(HDD_Info_ENXIO)};
		case -11: return (HDDSTATUSINFO){"EAGAIN", LNG(HDD_Info_EAGAIN)};
		case -12: return (HDDSTATUSINFO){"ENOMEM", LNG(HDD_Info_ENOMEM)};
		case -13: return (HDDSTATUSINFO){"EACCES", LNG(HDD_Info_EACCES)};
		case -16: return (HDDSTATUSINFO){"EBUSY", LNG(HDD_Info_EBUSY)};
		case -19: return (HDDSTATUSINFO){"ENODEV", LNG(HDD_Info_ENODEV)};
		default: return (HDDSTATUSINFO){LNG(Unknown), LNG(HDD_No_Description)};
	}
}

static void FormatHddStatus(char *line, size_t size)
{
	const HDDSTATUSINFO info = GetHddStatusInfo(hddRealStatus);
	const char *status = info.ShortText;

	// Keep the first line short enough for the left-hand pane.
	if (hddRealStatus == 0) {
		if (hddProbeError < 0)
			status = "APA + ?";
		else
			status = hddFilesystem == HDD_FS_APA ? "APA" : "APA-Jail";
	} else if (hddRealStatus == 1 && hddFilesystem) {
		status = hddFilesystemName(hddFilesystem);
	}
	snprintf(line, size, "%s: %d %s", LNG(HDD_STATUS), hddRealStatus, status);
}

void DebugDisp(char *Message);

static void ShowHddStatusInfo(void)
{
	const HDDSTATUSINFO info = GetHddStatusInfo(hddRealStatus);
	char message[MAX_TEXT_LINE * 30], detail[256], extra[160], format[128] = "";
	const char *description = info.InfoText;

	if (hddProbeError < 0) {
		snprintf(extra, sizeof(extra), LNG(HDD_Probe_Error), hddProbeError);
		snprintf(detail, sizeof(detail), "%s\n%s",
		         hddFilesystem & HDD_FS_APA ? LNG(HDD_Probe_APA) : LNG(HDD_Probe_Unknown), extra);
		description = detail;
	} else if (hddRealStatus >= 0 && (hddFilesystem & (HDD_FS_EXFAT | HDD_FS_FAT32))) {
		description = (hddFilesystem & HDD_FS_APA) ?
		              LNG(HDD_Lists_APA) :
		              LNG(HDD_No_Partitions);
#ifdef EXFAT
		snprintf(extra, sizeof(extra), LNG(HDD_Browse), hddFilesystemName(hddFilesystem & ~HDD_FS_APA));
		snprintf(detail, sizeof(detail), "%s\n%s", description, extra);
		description = detail;
#endif
	}
	if (hddRealStatus == 0 || hddRealStatus == 1 || hddFilesystem)
		snprintf(format, sizeof(format), "\n%s: %s", LNG(HDD_Format_Label), hddFilesystem ? hddFilesystemName(hddFilesystem) : LNG(Unknown));
	snprintf(message, sizeof(message), LNG(HDD_Status_Details), LNG(HDD_STATUS),
	         hddRealStatus, info.ShortText, format, description);
	DebugDisp(message);
}

//--------------------------------------------------------------
///*
void DebugDisp(char *Message)
{
	int ready = 0;

	do {
		nonDialog(Message);
		drawLastMsg();
	} while (!readHddPrompt(&ready));
}
//*/
//------------------------------
//endfunc DebugDisp
//--------------------------------------------------------------
/*
void DebugDispStat(iox_dirent_t *p)
{
	char buf[MAX_TEXT_LINE*24]="";
	int  stp, pos, i;
	unsigned int *ip = &p->stat.private_0;
	int *cp = (int *) p->stat.ctime;
	int *ap = (int *) p->stat.atime;
	int *mp = (int *) p->stat.mtime;

	pos = 0;
	sprintf(buf+pos,"dirent.name == \"%s\"\n%n", p->name, &stp); pos+=stp;
	sprintf(buf+pos,"dirent.unknown == %d\n%n", p->unknown, &stp); pos+=stp;
	sprintf(buf+pos,"  mode == 0x%08X, attr == 0x%08X\n%n",p->stat.mode,p->stat.attr,&stp); pos+=stp;
	sprintf(buf+pos,"hisize == 0x%08X, size == 0x%08X\n%n",p->stat.hisize,p->stat.size,&stp); pos+=stp;
	sprintf(buf+pos,"ctime == 0x%08X%08X                      \n%n", cp[1],cp[0], &stp); pos+=stp;
	sprintf(buf+pos,"atime == 0x%08X%08X\n%n", ap[1],ap[0], &stp); pos+=stp;
	sprintf(buf+pos,"mtime == 0x%08X%08X\n%n", mp[1],mp[0], &stp); pos+=stp;
	for(i=0; i<6; i++){
		sprintf(buf+pos,"private_%d == 0x%08X\n%n", i, ip[i], &stp); pos+=stp;
	}
	DebugDisp(buf);
}
//*/
//------------------------------
//endfunc DebugDispStat
//--------------------------------------------------------------
static void updateHddFreeSpace(void)
{
	hddFreeSpace = hddApaSize > hddUsed ? hddApaSize - hddUsed : 0;
	hddFreeSpace -= hddFreeSpace % MIN_PARTMB;
	hddFree = hddApaSize ? (hddFreeSpace * 100) / hddApaSize : 0;
}

// Capture only the main PFS headers. Never guess an LBA from partition order.
static int systemPasswordIndex(const char *name)
{
	if (!strcmp(name, "__net")) return HDD_PW_NET;
	if (!strcmp(name, "__system")) return HDD_PW_SYSTEM;
	return -1;
}

static int systemPasswordCommand(unsigned repair)
{
	HddSystemPasswords request = systemPasswords;
	request.repair = repair;
	return fileXioDevctl("hdd0:", HDD_DEVCTL_SYSTEM_PASSWORDS, &request, sizeof(request), NULL, 0);
}

static void checkHddMaintenance(void)
{
	if (!console_is_PSX)
		bootFlag = hddReadBootFlag();
	for (int i = 0; i < HDD_PW_COUNT; i++)
		if (!systemPasswords.sector[i] || systemPasswords.sector[i] == UINT32_MAX)
			return;

	// A zero repair mask is a query. Cache only a verified set of missing pairs.
	int missing = systemPasswordCommand(0);
	if (missing > 0 && missing < (1 << HDD_PW_COUNT))
		systemPasswords.repair = missing;
}

void GetHddInfo(void)
{
	iox_dirent_t entry;
	int fd, i, ret, sectors;
	int overflow = 0, haveMbr = 0;
	char msg[MAX_PATH];
	uint32_t capacity;

	hddSize = hddApaSize = hddFree = hddFreeSpace = hddUsed = 0;
	hddConnected = numParty = hddProbeError = 0;
	hddFilesystem = HDD_FS_UNKNOWN;
	bootFlag = -ENODEV;
	memset(&systemPasswords, 0, sizeof(systemPasswords));
	memset(PartyInfo, 0, sizeof(PartyInfo));

	drawMsg(LNG(Reading_HDD_Information));
	hddRealStatus = fileXioDevctl("hdd0:", HDIOC_STATUS, NULL, 0, NULL, 0);
	hddConnected = hddRealStatus >= 0 && hddRealStatus < 3;
	if (hddRealStatus != 0 && hddRealStatus != 1)
		return;

	// HDIOC_STATUS only describes APA. Probe both APA and non-APA drives
	// once per refresh so hybrid and standalone volumes are both visible.
	if (hddRealStatus == 0)
		hddFilesystem = HDD_FS_APA;
	sectors = fileXioDevctl("hdd0:", HDIOC_TOTALSECTOR, NULL, 0, NULL, 0);
	// The RPC carries an unsigned sector count in a signed return value.
	if (sectors > 0 || sectors < -4095) {
		unsigned volumes;
		hddSize = (u32)sectors / SECTORS_PER_MB;
		hddProbeError = hddProbeFilesystem(hddReadFormatSector, "hdd0:", (u32)sectors, &volumes);
		if (!hddProbeError)
			hddFilesystem |= volumes;
		if ((hddFilesystem & HDD_FS_APA) &&
		    !hddApaLimit(hddReadFormatSector, "hdd0:", (u32)sectors, &capacity))
			hddApaSize = capacity / SECTORS_PER_MB;
	} else {
		hddProbeError = sectors ? sectors : -EIO;
	}
	if (!(hddFilesystem & HDD_FS_APA))
		return;

	fd = reserveHddSlot();
	if (fd >= 0)
		fd = fileXioDopen("hdd0:");
	if (fd < 0) {
		hddRealStatus = fd;
		return;
	}

	// The APA directory includes every segment, even for mounted PFS
	// volumes. Opening the raw partition again can fail while it is in use.
	while ((ret = fileXioDread(fd, &entry)) > 0) {
		u32 size = entry.stat.size / SECTORS_PER_MB;
		PARTYINFO *part;

		if (entry.stat.mode == APA_TYPE_FREE)
			continue;
		hddUsed += size;
		for (i = 0; i < numParty; i++)
			if (!strcmp(entry.name, PartyInfo[i].Name))
				break;
		if (i == MAX_PARTITIONS) {
			overflow = 1;
			continue;
		}

		part = &PartyInfo[i];
		part->RawSize += size;
		if (i == numParty) {
			snprintf(part->Name, sizeof(part->Name), "%.*s", MAX_PART_NAME, entry.name);
			part->Count = numParty++;
			part->Treatment = TREAT_NOACCESS;
			if ((numParty & 31) == 0) {
				snprintf(msg, sizeof(msg), "%s %d", LNG(Found), numParty);
				drawMsg(msg);
			}
		}
		if (entry.stat.attr & APA_FLAG_SUB)
			continue;
		if (entry.stat.mode == APA_TYPE_MBR && !entry.stat.private_5 && !strcmp(entry.name, "__mbr"))
			haveMbr = 1;
		int index = systemPasswordIndex(entry.name);
		if (index >= 0) {
			if (systemPasswords.sector[index] || entry.stat.mode != APA_TYPE_PFS || !entry.stat.private_5)
				systemPasswords.sector[index] = UINT32_MAX;
			else
				systemPasswords.sector[index] = entry.stat.private_5;
		}
		if (entry.stat.mode == APA_TYPE_MBR)
			part->Treatment = TREAT_SYSTEM;
		else if (entry.stat.mode == APA_TYPE_HDL)
			part->Treatment = TREAT_HDL_RAW;
		else if (entry.stat.mode == APA_TYPE_PFS)
			part->Treatment = TREAT_PFS;
	}
	fileXioDclose(fd);
	if (ret < 0) {
		hddRealStatus = ret;
		overflow = 1;
	}
	if (overflow)
		hddApaSize = 0;
	else if (haveMbr && !hddRealStatus && hddProbeError != -EIO)
		checkHddMaintenance();
	updateHddFreeSpace();
	if (overflow) {
		drawMsg(LNG(HDD_Information_Read_Overflow));
		WaitTime = Timer();
		while (Timer() < WaitTime + 1500)
			;
	}
}
//------------------------------
//endfunc GetHddInfo
//--------------------------------------------------------------
// Keep the mini size (or an existing volume's size) and offer multiples of
// 128 MiB above it. The remaining free extents can still be smaller.
static int selectablePartitionSize(int size, int minimum, int maximum)
{
	if (size > maximum)
		size = maximum;
	size -= size % PART_STEP_MB;
	return size < minimum ? minimum : size;
}

static int sizeSelector(int existingMB)
{
	int x, y;
	int minimum = existingMB ? existingMB : MIN_PARTMB;
	int maximum = existingMB + (int)hddFreeSpace;
	int size = minimum;
	if (minimum < MIN_PARTMB || minimum > MAX_PARTMB || minimum > maximum) {
		DebugDisp(LNG(HDD_No_Space));
		return -1;
	}
	maximum = selectablePartitionSize(maximum, minimum, MAX_PARTMB);
	int scrollBar;
	char c[MAX_PATH];
	int event, post_event = 0, ready = 0;

	int mSprite_X1 = SCREEN_WIDTH / 2 - 12 * FONT_WIDTH;   //Left edge of sprite
	int mSprite_Y1 = SCREEN_HEIGHT / 2 - 3 * FONT_HEIGHT;  //Top edge of sprite
	int mSprite_X2 = SCREEN_WIDTH / 2 + 12 * FONT_WIDTH;   //Right edge of sprite
	int mSprite_Y2 = SCREEN_HEIGHT / 2 + 3 * FONT_HEIGHT;  //Bottom edge of sprite

	event = 1;  //event = initial entry
	while (1) {
		//Pad response section
		if (readHddPrompt(&ready)) {
			int step = 0;
			if (new_pad & PAD_RIGHT)
				step = PART_STEP_MB;
			else if (new_pad & PAD_LEFT)
				step = -PART_STEP_MB;
			else if (new_pad & PAD_R1)
				step = 1024;
			else if (new_pad & PAD_L1)
				step = -1024;
			else if (new_pad & PAD_R2)
				step = 10240;
			else if (new_pad & PAD_L2)
				step = -10240;
			else if ((new_pad & PAD_TRIANGLE) || (!swapKeys && new_pad & PAD_CROSS) || (swapKeys && new_pad & PAD_CIRCLE)) {
				return -1;
			} else if ((swapKeys && new_pad & PAD_CROSS) || (!swapKeys && new_pad & PAD_CIRCLE)) {
				break;
			}
			if (step) {
				size = selectablePartitionSize(size + step, minimum, maximum);
				event |= 2;
			}
		}

		if (event || post_event) {  //NB: We need to update two frame buffers per event

			//Display section
			drawPopSprite(setting->color[COLOR_BACKGR],
			              mSprite_X1, mSprite_Y1,
			              mSprite_X2, mSprite_Y2);
			drawFrame(mSprite_X1, mSprite_Y1, mSprite_X2, mSprite_Y2, setting->color[COLOR_FRAME]);

			sprintf(c, "%d %s", size, LNG(MB));
			printXY(c, mSprite_X1 + 12 * FONT_WIDTH - (strlen(c) * FONT_WIDTH) / 2,
			        mSprite_Y1 + FONT_HEIGHT, setting->color[COLOR_TEXT], TRUE, 0);
			drawFrame(mSprite_X1 + 7 * FONT_WIDTH, mSprite_Y1 + FONT_HEIGHT / 2,
			          mSprite_X2 - 7 * FONT_WIDTH, mSprite_Y1 + FONT_HEIGHT * 2 + FONT_HEIGHT / 2, setting->color[COLOR_FRAME]);

			//RA NB: Next line assumes a scrollbar 19 characters wide (see below)
			snprintf(c, sizeof(c), "%3d%s       %6d%s", minimum, LNG(MB), maximum, LNG(MB));
			printXY(c, mSprite_X1 + FONT_WIDTH, mSprite_Y1 + FONT_HEIGHT * 3, setting->color[COLOR_TEXT], TRUE, 0);

			drawOpSprite(setting->color[COLOR_FRAME],
			             mSprite_X1 + 2 * FONT_WIDTH + FONT_WIDTH / 2, mSprite_Y1 + FONT_HEIGHT * 5 - LINE_THICKNESS + 1,
			             mSprite_X2 - 2 * FONT_WIDTH - FONT_WIDTH / 2, mSprite_Y1 + FONT_HEIGHT * 5);


			//RA NB: Next line sets scroll position on a bar 19 chars wide (see above)
			scrollBar = maximum > minimum ? (size - minimum) * (19 * FONT_WIDTH) / (maximum - minimum) : 0;

			drawOpSprite(setting->color[COLOR_FRAME],
			             mSprite_X1 + 2 * FONT_WIDTH + FONT_WIDTH / 2 + scrollBar - LINE_THICKNESS + 1,
			             mSprite_Y1 + FONT_HEIGHT * 5 - FONT_HEIGHT / 2,
			             mSprite_X1 + 2 * FONT_WIDTH + FONT_WIDTH / 2 + scrollBar,
			             mSprite_Y1 + FONT_HEIGHT * 5 + FONT_HEIGHT / 2);

			//Tooltip section
			x = SCREEN_MARGIN;
			y = Menu_tooltip_y;
			drawSprite(setting->color[COLOR_BACKGR],
			           0, y - 1,
			           SCREEN_WIDTH, y + 16);
			snprintf(c, sizeof(c), "\xFF%c:%s \xFF%c:%s \xFF" "3:%s",
			         swapKeys ? '1' : '0', LNG(OK), swapKeys ? '0' : '1', LNG(Cancel), LNG(Back));
			if (maximum > minimum) {
				size_t len = strlen(c);
				snprintf(c + len, sizeof(c) - len, " \xFF</\xFF::-/+%d%s L1/R1:-/+1%s L2/R2:-/+10%s",
				         PART_STEP_MB, LNG(MB), LNG(GB), LNG(GB));
			}
			printXY(c, x, y, setting->color[COLOR_SELECT], TRUE, 0);
		}  //ends if(event||post_event)
		drawScr();
		post_event = event;
		event = 0;
	}  //ends while
	return size;
}
//------------------------------
//endfunc sizeSelector
//--------------------------------------------------------------
static int canRepairPasswords(void)
{
	if (!systemPasswords.repair)
		return FALSE;
#ifdef FTP_SERVER
	if (ftpSessionActive())
		return FALSE;
#endif
	for (int i = 0; i < MOUNT_LIMIT; i++)
		if (!strcmp(mountedParty[i], "hdd0:__net") || !strcmp(mountedParty[i], "hdd0:__system"))
			return FALSE;
	return TRUE;
}

static int repairApaPasswords(void)
{
	const char *heading = LNG(HDD_Repair_Passwords);
	char message[256];
	if (!canRepairPasswords())
		return 0;
	const char *partitions = systemPasswords.repair == (1u << HDD_PW_NET) ? "__net" :
	                         systemPasswords.repair == (1u << HDD_PW_SYSTEM) ? "__system" : "__net, __system";
	snprintf(message, sizeof(message), LNG(HDD_Repair_Confirm), partitions);
	if (!hddActionConfirm(heading, message))
		return 0;

	// The driver checks both headers again under the HDD lock before writing.
	int result = systemPasswordCommand(systemPasswords.repair);
	systemPasswords.repair = 0;
	if (result == -EINPROGRESS) {
		hddActionNotice(heading, LNG(HDD_Journal_Error));
	} else if (result < 0) {
		snprintf(message, sizeof(message), LNG(Fmt_Failure), heading, result);
		hddActionNotice(heading, message);
		GetHddInfo();
	} else {
		hddActionNotice(heading, LNG(HDD_Repair_Done));
	}
	return result;
}

static void enableHddBoot(void)
{
	const char *heading = LNG(HDD_Enable_Boot);
	if (console_is_PSX || bootFlag != 0 || !hddActionConfirm(heading, LNG(HDD_Boot_Confirm)))
		return;
	int result = hddEnableBootFlag();
	bootFlag = result < 0 ? hddReadBootFlag() : 1;
	hddActionNotice(heading, result < 0 ? LNG(Fmt_Boot_Error) : LNG(HDD_Boot_Done));
}

int MenuParty(PARTYINFO Info)
{
	u64 color;
	char enable[NUM_MENU], tmp[MAX_TEXT_LINE + 1];
	const char *labels[NUM_MENU] = {
		[CREATE] = LNG(Create),
		[REMOVE] = LNG(Remove),
		[RENAME] = LNG(Rename),
		[INJECT_HEADER] = LNG(Inject_Header),
		[REPAIR_PASSWORDS] = LNG(HDD_Repair_Passwords),
		[VIEW_SYSTEM_CNF] = LNG(View_SYSTEM_CNF),
		[FORMAT] = LNG(Format),
		[ENABLE_HDD_BOOT] = LNG(HDD_Enable_Boot),
	};
	int x, y, i, sel, cmd;
	int menu_items[NUM_MENU];
	int menu_count = 0;
	int show_system_cnf = 0;
	int event, post_event = 0, ready = 0;
	int menu_ch_w, menu_ch_h;
	int mSprite_X1, mSprite_Y1, mSprite_X2, mSprite_Y2;

	int menu_len = 0;

	releaseUsageMounts();

	memset(enable, TRUE, NUM_MENU);
	enable[CREATE] = hddFreeSpace >= MIN_PARTMB;
	enable[REPAIR_PASSWORDS] = canRepairPasswords();
	enable[ENABLE_HDD_BOOT] = !console_is_PSX && bootFlag == 0;
	enable[FORMAT] = hddRealStatus == 0 || hddRealStatus == 1;
#ifdef NO_IOP_RESET
	enable[FORMAT] = FALSE;
#elif !defined(DVRP)
	if (console_is_PSX)
		enable[FORMAT] = FALSE;
#endif
	enable[VIEW_SYSTEM_CNF] = FALSE;

	if ((Info.Name[0] == '_') && (Info.Name[1] == '_')) {
		enable[REMOVE] = FALSE;
	}
	if (Info.Name[0] == '\0') {
		enable[REMOVE] = FALSE;
		enable[RENAME] = FALSE;
		enable[INJECT_HEADER] = FALSE;
		enable[VIEW_SYSTEM_CNF] = FALSE;
	}
	if (Info.Treatment == TREAT_SYSTEM) {
		enable[REMOVE] = FALSE;
		enable[RENAME] = FALSE;
		enable[INJECT_HEADER] = FALSE;
		enable[VIEW_SYSTEM_CNF] = FALSE;
	}
	if (Info.Treatment != TREAT_PFS) {
		enable[INJECT_HEADER] = FALSE;
	}
	if (Info.Name[0] != '\0' && Info.Treatment != TREAT_SYSTEM && HddPartitionHeaderSystemCnfExists(Info.Name) > 0) {
		enable[VIEW_SYSTEM_CNF] = TRUE;
		show_system_cnf = 1;
	}
	/*if (Info.Treatment == TREAT_HDL_RAW) {
		enable[EXPAND] = FALSE;
	}
	if (Info.Treatment == TREAT_HDL_GAME) {
		enable[EXPAND] = FALSE;
	}
	if (Info.Treatment == TREAT_NOACCESS) {
		enable[EXPAND] = FALSE;
	}//*/
	enable[EXPAND] = FALSE;
	menu_items[menu_count++] = CREATE;
	menu_items[menu_count++] = REMOVE;
	menu_items[menu_count++] = RENAME;
	menu_items[menu_count++] = INJECT_HEADER;
	menu_items[menu_count++] = REPAIR_PASSWORDS;
	if (show_system_cnf)
		menu_items[menu_count++] = VIEW_SYSTEM_CNF;
	menu_items[menu_count++] = ENABLE_HDD_BOOT;
	menu_items[menu_count++] = FORMAT;

	for (i = 0; i < menu_count; i++) {
		int length = strlen(labels[menu_items[i]]);
		if (length > menu_len)
			menu_len = length;
	}

	menu_ch_w = menu_len + 1;                                 //Total characters in longest menu string
	menu_ch_h = menu_count;                                   //Total number of menu lines
	mSprite_Y1 = 64;                                          //Top edge of sprite
	mSprite_X2 = SCREEN_WIDTH - 35;                           //Right edge of sprite
	mSprite_X1 = mSprite_X2 - (menu_ch_w + 3) * FONT_WIDTH;   //Left edge of sprite
	mSprite_Y2 = mSprite_Y1 + (menu_ch_h + 1) * FONT_HEIGHT;  //Bottom edge of sprite

	for (sel = 0; sel < menu_count; sel++)
		if (enable[menu_items[sel]] == TRUE)
			break;
	if (sel == menu_count)
		return -1;

	event = 1;  //event = initial entry
	while (1) {
		//Pad response section
		if (readHddPrompt(&ready)) {
			if (new_pad & PAD_UP && sel < menu_count) {
				event |= 2;  //event |= valid pad command
				do {
					sel--;
					if (sel < 0)
						sel = menu_count - 1;
				} while (!enable[menu_items[sel]]);
			} else if (new_pad & PAD_DOWN && sel < menu_count) {
				event |= 2;  //event |= valid pad command
				do {
					sel++;
					if (sel == menu_count)
						sel = 0;
				} while (!enable[menu_items[sel]]);
			} else if ((new_pad & PAD_TRIANGLE) || (!swapKeys && new_pad & PAD_CROSS) || (swapKeys && new_pad & PAD_CIRCLE)) {
				return -1;
			} else if ((swapKeys && new_pad & PAD_CROSS) || (!swapKeys && new_pad & PAD_CIRCLE)) {
				event |= 2;  //event |= valid pad command
				break;
			}
		}

		if (event || post_event) {  //NB: We need to update two frame buffers per event

			//Display section
			drawPopSprite(setting->color[COLOR_BACKGR],
			              mSprite_X1, mSprite_Y1,
			              mSprite_X2, mSprite_Y2);
			drawFrame(mSprite_X1, mSprite_Y1, mSprite_X2, mSprite_Y2, setting->color[COLOR_FRAME]);

			for (i = 0, y = mSprite_Y1 + FONT_HEIGHT / 2; i < menu_count; i++) {
				cmd = menu_items[i];
				if (enable[cmd])
					color = setting->color[COLOR_TEXT];
				else
					color = setting->color[COLOR_FRAME];

				printXY(labels[cmd], mSprite_X1 + 2 * FONT_WIDTH, y, color, TRUE, 0);
				y += FONT_HEIGHT;
			}
			if (sel < menu_count)
				drawChar(LEFT_CUR, mSprite_X1 + FONT_WIDTH, mSprite_Y1 + (FONT_HEIGHT / 2 + sel * FONT_HEIGHT), setting->color[COLOR_TEXT]);

			//Tooltip section
			x = SCREEN_MARGIN;
			y = Menu_tooltip_y;
			drawSprite(setting->color[COLOR_BACKGR],
			           0, y - 1,
			           SCREEN_WIDTH, y + 16);
			if (swapKeys)
				sprintf(tmp, "\xFF"
				             "1:%s \xFF"
				             "0:%s \xFF"
				             "3:%s",
				        LNG(OK), LNG(Cancel), LNG(Back));
			else
				sprintf(tmp, "\xFF"
				             "0:%s \xFF"
				             "1:%s \xFF"
				             "3:%s",
				        LNG(OK), LNG(Cancel), LNG(Back));
			printXY(tmp, x, y, setting->color[COLOR_SELECT], TRUE, 0);
		}  //ends if(event||post_event)
		drawScr();
		post_event = event;
		event = 0;
	}  //ends while
	// Only release VMCs for a partition operation, never just for browsing.
	if (menu_items[sel] != FORMAT && menu_items[sel] != REPAIR_PASSWORDS && menu_items[sel] != ENABLE_HDD_BOOT) {
		unmountAll();
		unmountParty(0);
		unmountParty(1);
	}
	return menu_items[sel];
}
//------------------------------
//endfunc MenuParty
//--------------------------------------------------------------
static int MenuHeaderSource(const char **source_device)
{
	const char *items[4];
	const char *title = LNG(Header_Source);
	u64 color;
	char tmp[64];
	int x, y, i, sel, count;
	int menu_len, menu_ch_w, menu_ch_h;
	int mSprite_X1, mSprite_Y1, mSprite_X2, mSprite_Y2;
	int event, post_event = 0, ready = 0;

	if (source_device == NULL)
		return -1;

	count = 0;
	items[count++] = "usb:";
#ifdef MMCE
	items[count++] = "mmce0:";
	items[count++] = "mmce1:";
#endif
#ifdef UDPFS
	items[count++] = "udpfs:";
#endif

	menu_len = strlen(title);
	for (i = 0; i < count; i++)
		menu_len = strlen(items[i]) > menu_len ? strlen(items[i]) : menu_len;

	menu_ch_w = menu_len + 1;
	menu_ch_h = count + 1;
	mSprite_Y1 = 64;
	mSprite_X2 = SCREEN_WIDTH - 35;
	mSprite_X1 = mSprite_X2 - (menu_ch_w + 3) * FONT_WIDTH;
	mSprite_Y2 = mSprite_Y1 + (menu_ch_h + 1) * FONT_HEIGHT;

	sel = 0;
	event = 1;
	while (1) {
		if (readHddPrompt(&ready)) {
			if (new_pad & PAD_UP) {
				event |= 2;
				sel--;
				if (sel < 0)
					sel = count - 1;
			} else if (new_pad & PAD_DOWN) {
				event |= 2;
				sel++;
				if (sel == count)
					sel = 0;
			} else if ((new_pad & PAD_TRIANGLE) || (!swapKeys && new_pad & PAD_CROSS) || (swapKeys && new_pad & PAD_CIRCLE)) {
				return -1;
			} else if ((swapKeys && new_pad & PAD_CROSS) || (!swapKeys && new_pad & PAD_CIRCLE)) {
				event |= 2;
				break;
			}
		}

		if (event || post_event) {
			drawPopSprite(setting->color[COLOR_BACKGR],
			              mSprite_X1, mSprite_Y1,
			              mSprite_X2, mSprite_Y2);
			drawFrame(mSprite_X1, mSprite_Y1, mSprite_X2, mSprite_Y2, setting->color[COLOR_FRAME]);

			printXY(title, mSprite_X1 + 2 * FONT_WIDTH, mSprite_Y1 + FONT_HEIGHT / 2, setting->color[COLOR_SELECT], TRUE, 0);

			for (i = 0, y = mSprite_Y1 + FONT_HEIGHT / 2 + FONT_HEIGHT; i < count; i++) {
				strcpy(tmp, items[i]);
				color = setting->color[COLOR_TEXT];
				printXY(tmp, mSprite_X1 + 2 * FONT_WIDTH, y, color, TRUE, 0);
				y += FONT_HEIGHT;
			}
			drawChar(LEFT_CUR, mSprite_X1 + FONT_WIDTH, mSprite_Y1 + (FONT_HEIGHT / 2 + (sel + 1) * FONT_HEIGHT), setting->color[COLOR_TEXT]);

			x = SCREEN_MARGIN;
			y = Menu_tooltip_y;
			drawSprite(setting->color[COLOR_BACKGR],
			           0, y - 1,
			           SCREEN_WIDTH, y + 16);
			if (swapKeys)
				sprintf(tmp, "\xFF"
				             "1:%s \xFF"
				             "0:%s \xFF"
				             "3:%s",
				        LNG(OK), LNG(Cancel), LNG(Back));
			else
				sprintf(tmp, "\xFF"
				             "0:%s \xFF"
				             "1:%s \xFF"
				             "3:%s",
				        LNG(OK), LNG(Cancel), LNG(Back));
			printXY(tmp, x, y, setting->color[COLOR_SELECT], TRUE, 0);
		}
		drawScr();
		post_event = event;
		event = 0;
	}

	*source_device = items[sel];
	return sel;
}
//------------------------------
//endfunc MenuHeaderSource
//--------------------------------------------------------------
static int MenuHeaderInjectMode(void)
{
	const char *items[4];
	const char *title = LNG(Header_Inject_Mode);
	u64 color;
	char tmp[80];
	int x, y, i, sel, count;
	int menu_len, menu_ch_w, menu_ch_h;
	int mSprite_X1, mSprite_Y1, mSprite_X2, mSprite_Y2;
	int event, post_event = 0, ready = 0;

	count = 0;
	items[count++] = LNG(Header_Inject_This_Partition);
	items[count++] = LNG(Header_Inject_Matching_Partitions);
	items[count++] = LNG(Header_Inject_Matching_Create_Missing);
	items[count++] = LNG(Cancel);

	menu_len = strlen(title);
	for (i = 0; i < count; i++)
		menu_len = strlen(items[i]) > menu_len ? strlen(items[i]) : menu_len;

	menu_ch_w = menu_len + 1;
	menu_ch_h = count + 1;
	mSprite_Y1 = 64;
	mSprite_X2 = SCREEN_WIDTH - 35;
	mSprite_X1 = mSprite_X2 - (menu_ch_w + 3) * FONT_WIDTH;
	mSprite_Y2 = mSprite_Y1 + (menu_ch_h + 1) * FONT_HEIGHT;

	sel = 0;
	event = 1;
	while (1) {
		if (readHddPrompt(&ready)) {
			if (new_pad & PAD_UP) {
				event |= 2;
				sel--;
				if (sel < 0)
					sel = count - 1;
			} else if (new_pad & PAD_DOWN) {
				event |= 2;
				sel++;
				if (sel == count)
					sel = 0;
			} else if ((new_pad & PAD_TRIANGLE) || (!swapKeys && new_pad & PAD_CROSS) || (swapKeys && new_pad & PAD_CIRCLE)) {
				return HEADER_INJECT_CANCEL;
			} else if ((swapKeys && new_pad & PAD_CROSS) || (!swapKeys && new_pad & PAD_CIRCLE)) {
				event |= 2;
				break;
			}
		}

		if (event || post_event) {
			drawPopSprite(setting->color[COLOR_BACKGR],
			              mSprite_X1, mSprite_Y1,
			              mSprite_X2, mSprite_Y2);
			drawFrame(mSprite_X1, mSprite_Y1, mSprite_X2, mSprite_Y2, setting->color[COLOR_FRAME]);

			printXY(title, mSprite_X1 + 2 * FONT_WIDTH, mSprite_Y1 + FONT_HEIGHT / 2, setting->color[COLOR_SELECT], TRUE, 0);

			for (i = 0, y = mSprite_Y1 + FONT_HEIGHT / 2 + FONT_HEIGHT; i < count; i++) {
				strcpy(tmp, items[i]);
				color = setting->color[COLOR_TEXT];
				printXY(tmp, mSprite_X1 + 2 * FONT_WIDTH, y, color, TRUE, 0);
				y += FONT_HEIGHT;
			}
			drawChar(LEFT_CUR, mSprite_X1 + FONT_WIDTH, mSprite_Y1 + (FONT_HEIGHT / 2 + (sel + 1) * FONT_HEIGHT), setting->color[COLOR_TEXT]);

			x = SCREEN_MARGIN;
			y = Menu_tooltip_y;
			drawSprite(setting->color[COLOR_BACKGR],
			           0, y - 1,
			           SCREEN_WIDTH, y + 16);
			if (swapKeys)
				sprintf(tmp, "\xFF"
				             "1:%s \xFF"
				             "0:%s \xFF"
				             "3:%s",
				        LNG(OK), LNG(Cancel), LNG(Back));
			else
				sprintf(tmp, "\xFF"
				             "0:%s \xFF"
				             "1:%s \xFF"
				             "3:%s",
				        LNG(OK), LNG(Cancel), LNG(Back));
			printXY(tmp, x, y, setting->color[COLOR_SELECT], TRUE, 0);
		}
		drawScr();
		post_event = event;
		event = 0;
	}

	return (sel == HEADER_INJECT_CANCEL) ? HEADER_INJECT_CANCEL : sel;
}
//------------------------------
//endfunc MenuHeaderInjectMode
//--------------------------------------------------------------
static int CreatePartyExact(const char *party, int size, int skip_instead_of_cancel)
{
	char party_name[MAX_PART_NAME + 1];
	int ret;

	if (party == NULL || party[0] == '\0')
		return -EINVAL;

	snprintf(party_name, sizeof(party_name), "%.*s", MAX_PART_NAME, party);
	party_name[sizeof(party_name) - 1] = '\0';

	if (!ConfirmProtectedPartitionCreate(party_name, skip_instead_of_cancel))
		return HDD_PARTITION_CREATE_CANCELLED;

	drawMsg(LNG(Creating_New_Partition));

	ret = hddMakeFilesystem(size, party_name, FS_GROUP_APPLICATION);

	if (ret > 0) {
		GetHddInfo();
		if (ret != size) {
			char warning[120];
			snprintf(warning, sizeof(warning), LNG(HDD_Allocated), ret, size);
			DebugDisp(warning);
			return -ENOSPC;
		}
		drawMsg(LNG(New_Partition_Created));
	} else {
		drawMsg(LNG(Failed_Creating_New_Partition));
	}

	WaitTime = Timer();
	while (Timer() < WaitTime + 1500)
		;  // print operation result during 1.5 sec.

	return ret;
}
//------------------------------
//endfunc CreatePartyExact

int CreateParty(char *party, int size)
{
	int i, num = 1;
	char tmpName[MAX_ENTRY];

	tmpName[0] = 0;
	sprintf(tmpName, "%s", party);
	for (i = 0; i < MAX_PARTITIONS; i++) {
		if (!strcmp(PartyInfo[i].Name, tmpName)) {
			sprintf(tmpName, "%s%d", party, num);
			num++;
		}
	}
	strcpy(party, tmpName);

	return CreatePartyExact(party, size, 0);
}
//------------------------------
//endfunc CreateParty
//--------------------------------------------------------------
int RemoveParty(PARTYINFO Info)
{
	int i, ret = 0;
	char tmpName[MAX_ENTRY];

	DPRINTF("Remove Partition: %d\n", Info.Count);

	drawMsg(LNG(Removing_Current_Partition));

	sprintf(tmpName, "hdd0:%s", Info.Name);
	ret = fileXioRemove(tmpName);

	if (ret == 0) {
		hddUsed -= Info.RawSize;
		updateHddFreeSpace();
		numParty--;
		if (Info.Count == numParty) {
			memset(&PartyInfo[numParty], 0, sizeof(PARTYINFO));
		} else {
			for (i = Info.Count; i < numParty; i++) {
				memset(&PartyInfo[i], 0, sizeof(PARTYINFO));
				memcpy(&PartyInfo[i], &PartyInfo[i + 1], sizeof(PARTYINFO));
				PartyInfo[i].Count--;
			}
			memset(&PartyInfo[numParty], 0, sizeof(PARTYINFO));
		}
		drawMsg(LNG(Partition_Removed));
	} else {
		drawMsg(LNG(Failed_Removing_Current_Partition));
	}

	WaitTime = Timer();
	while (Timer() < WaitTime + 1500)
		;  // print operation result during 1.5 sec.

	return ret;
}
//------------------------------
//endfunc RemoveParty
//--------------------------------------------------------------
int RenameParty(PARTYINFO Info, char *newName)
{
	int i, num = 1, ret = 0;
	char in[MAX_ENTRY], out[MAX_ENTRY], tmpName[MAX_ENTRY];

	drawMsg(LNG(Renaming_Partition));

	in[0] = 0;
	out[0] = 0;
	tmpName[0] = 0;
	sprintf(tmpName, "%s", newName);
	if (!strcmp(Info.Name, tmpName)) //Exactly the same name entered.
		goto end;
	//If other partitions exist with the same name, append a number to keep the name unique.
	for (i = 0; i < numParty; i++) {
		if (!strcmp(PartyInfo[i].Name, tmpName)) {
			sprintf(tmpName, "%s%d", newName, num);
			num++;
		}
	}
	strcpy(newName, tmpName);
	if (strlen(newName) >= MAX_PART_NAME) {
		ret = -ENAMETOOLONG;
		goto end2;  //For this case HDL renaming can't be done
	}

	sprintf(in, "hdd0:%s", Info.Name);
	sprintf(out, "hdd0:%s", newName);
	ret = fileXioRename(in, out);

	if (ret == 0) {
		strncpy(PartyInfo[Info.Count].Name, newName, MAX_PART_NAME);
		PartyInfo[Info.Count].Name[MAX_PART_NAME] = '\0';
		if (systemPasswordIndex(Info.Name) >= 0 || systemPasswordIndex(newName) >= 0)
			GetHddInfo();
		drawMsg(LNG(Partition_Renamed));
	} else {
	end2:
		drawMsg(LNG(Failed_Renaming_Partition));
	}

	WaitTime = Timer();
	while (Timer() < WaitTime + 1500)
		;  // print operation result during 1.5 sec.

end:
	return ret;
}
//------------------------------
//endfunc RenameParty
//--------------------------------------------------------------
int RenameGame(PARTYINFO Info, char *newName)
{
	DPRINTF("Rename Game: %d\n", Info.Count);
	//int fd;
	int i, num = 1, ret = 0;
	char tmpName[MAX_ENTRY];

	drawMsg(LNG(Renaming_Game));

	if (!strcmp(Info.Game.Name, newName))
		goto end1;

	tmpName[0] = 0;
	strcpy(tmpName, newName);
	for (i = 0; i < MAX_PARTITIONS; i++) {
		if (!strcmp(PartyInfo[i].Game.Name, tmpName)) {
			sprintf(tmpName, "%s%d", newName, num);
			num++;
		}
	}
	strcpy(newName, tmpName);
	if (strlen(newName) >= MAX_PART_NAME) {
		ret = -ENAMETOOLONG;
		goto end2;  //For this case HDL renaming can't be done
	}

	ret = HdlRenameGame(Info.Game.Name, newName);

	if (ret == 0) {
		strcpy(PartyInfo[Info.Count].Game.Name, newName);
		/*	if(mountParty("hdd0:HDLoader Settings")>=0){
			if((fd=genOpen("pfs0:/gamelist.log", FIO_O_RDONLY)) >= 0){
				genClose(fd);
				if(fileXioRemove("pfs0:/gamelist.log")!=0)
					ret=0;
			}
			unmountParty(latestMount);
		}*/
	} else {
		sprintf(DbgMsg, "HdlRenameGame(\"%s\",\n  \"%s\")\n=> %d", Info.Game.Name, newName, ret);
		DebugDisp(DbgMsg);
	}


	if (ret != 0) {
		strcpy(PartyInfo[Info.Count].Game.Name, newName);
		drawMsg(LNG(Game_Renamed));
	} else {
	end2:
		drawMsg(LNG(Failed_Renaming_Game));
	}

	WaitTime = Timer();
	while (Timer() < WaitTime + 1500)
		;  // print operation result during 1.5 sec.

end1:
	return ret;
}
//------------------------------
//endfunc RenameGame
//--------------------------------------------------------------
int ExpandParty(PARTYINFO Info, int size)
{
	int i, ret = 0;
	char tmpName[MAX_ENTRY + 5];
	t_hddFilesystem hddFs[MAX_PARTITIONS];

	drawMsg(LNG(Expanding_Current_Partition));
	//printf("Expand Partition: %d\n", Info.Count);

	sprintf(tmpName, "hdd0:%s", Info.Name);

	hddGetFilesystemList(hddFs, MAX_PARTITIONS);
	for (i = 0; i < MAX_PARTITIONS; i++) {
		if (!strcmp(hddFs[i].filename, tmpName)) {
			ret = hddExpandFilesystem(&hddFs[i], size);
		}
	}

	if (ret > 0) {
		hddUsed += size;
		updateHddFreeSpace();
		PartyInfo[Info.Count].RawSize += size;
		PartyInfo[Info.Count].Usage = 0;
		drawMsg(LNG(Partition_Expanded));
	} else {
		drawMsg(LNG(Failed_Expanding_Current_Partition));
	}

	WaitTime = Timer();
	while (Timer() < WaitTime + 1500)
		;  // print operation result during 1.5 sec.

	return ret;
}
//------------------------------
//endfunc ExpandParty
//--------------------------------------------------------------
typedef struct
{
	int Injected;
	int Created;
	int Skipped;
	int Failed;
	int Invalid;
	int PfsCopyFailed;
	int Stopped;
} HDDHEADERBULKSTATS;

static int FindPartitionIndexByName(const char *partition_name)
{
	int i;

	if (partition_name == NULL)
		return -1;

	for (i = 0; i < numParty; i++) {
		if (!strcmp(PartyInfo[i].Name, partition_name))
			return i;
	}

	return -1;
}

static int FindInjectablePartitionIndexByName(const char *partition_name)
{
	int i;

	if (partition_name == NULL)
		return -1;

	for (i = 0; i < numParty; i++) {
		if (!strcmp(PartyInfo[i].Name, partition_name) && PartyInfo[i].Treatment == TREAT_PFS)
			return i;
	}

	return -1;
}

static int HeaderCreateMissingDialog(const char *partition_name)
{
	char msg[512];
	int dh, dw, dx, dy;
	int label_x[3];
	const char *labels[3];
	int sel = 0, a = 6, b = 4, c = 2, n, tw;
	int i, y, len, ret, labels_width;
	int event, post_event = 0, ready = 0;

	snprintf(msg, sizeof(msg), "%s\nhdd0:%.*s", LNG(Header_Missing), MAX_PART_NAME, partition_name);
	msg[sizeof(msg) - 1] = '\0';

	labels[0] = LNG(OK);
	labels[1] = LNG(Skip);
	labels[2] = LNG(CANCEL);

	for (i = 0, n = 1; msg[i] != 0; i++) {
		if (msg[i] == '\n') {
			msg[i] = 0;
			n++;
		}
	}
	for (i = len = tw = 0; i < n; i++) {
		ret = printXY(&msg[len], 0, 0, 0, FALSE, 0);
		if (ret > tw)
			tw = ret;
		len += strlen(&msg[len]) + 1;
		}
		if (tw < 176)
			tw = 176;
		labels_width = (strlen(labels[0]) + strlen(labels[1]) + strlen(labels[2]) + 8) * FONT_WIDTH;
		if (tw < labels_width)
			tw = labels_width;

		dh = FONT_HEIGHT * (n + 1) + 2 * 2 + a + b + c;
	dw = 2 * 2 + a * 2 + tw;
	dx = (SCREEN_WIDTH - dw) / 2;
	dy = (SCREEN_HEIGHT - dh) / 2;

	label_x[0] = dx + a + FONT_WIDTH;
	label_x[1] = dx + (dw - strlen(labels[1]) * FONT_WIDTH) / 2;
	label_x[2] = dx + dw - a - strlen(labels[2]) * FONT_WIDTH;

	event = 1;
	while (1) {
		if (readHddPrompt(&ready)) {
			if (new_pad & PAD_LEFT) {
				event |= 2;
				sel--;
				if (sel < 0)
					sel = 2;
			} else if (new_pad & PAD_RIGHT) {
				event |= 2;
				sel++;
				if (sel > 2)
					sel = 0;
			} else if ((new_pad & PAD_TRIANGLE) || (!swapKeys && new_pad & PAD_CROSS) || (swapKeys && new_pad & PAD_CIRCLE)) {
				ret = HEADER_CREATE_PROMPT_CANCEL;
				break;
			} else if ((swapKeys && new_pad & PAD_CROSS) || (!swapKeys && new_pad & PAD_CIRCLE)) {
				ret = (sel == 0) ? HEADER_CREATE_PROMPT_CREATE : ((sel == 1) ? HEADER_CREATE_PROMPT_SKIP : HEADER_CREATE_PROMPT_CANCEL);
				break;
			}
		}

		if (event || post_event) {
			drawPopSprite(setting->color[COLOR_BACKGR],
			              dx, dy,
			              dx + dw, (dy + dh));
			drawFrame(dx, dy, dx + dw, (dy + dh), setting->color[COLOR_FRAME]);
			for (i = len = 0; i < n; i++) {
				printXY(&msg[len], dx + 2 + a, (dy + a + 2 + i * FONT_HEIGHT), setting->color[COLOR_TEXT], TRUE, 0);
				len += strlen(&msg[len]) + 1;
			}

			y = dy + a + b + 2 + n * FONT_HEIGHT;
			for (i = 0; i < 3; i++)
				printXY(labels[i], label_x[i], y, setting->color[COLOR_TEXT], TRUE, 0);
			drawChar(LEFT_CUR, label_x[sel] - FONT_WIDTH, y, setting->color[COLOR_TEXT]);
		}
		drawScr();
		post_event = event;
		event = 0;
	}

	return ret;
}

static int InjectHeaderIntoPartition(const char *partition_name, const char *source_device, HDDHEADERBULKSTATS *stats)
{
	char source_dir[MAX_PATH];
	char msg[MAX_TEXT_LINE];
	int pfs_files_copied;
	int pfs_copy_error;
	int ret;

	source_dir[0] = '\0';
	pfs_files_copied = 0;
	pfs_copy_error = 0;

	snprintf(msg, sizeof(msg), LNG(Header_Injecting), partition_name);
	drawMsg(msg);

	ret = InjectHddPartitionHeaderFromSource(partition_name, source_device, source_dir, sizeof(source_dir),
	                                         &pfs_files_copied, &pfs_copy_error);
	if (ret >= 0) {
		if (stats != NULL) {
			stats->Injected++;
			if (pfs_copy_error < 0)
				stats->PfsCopyFailed++;
		}
		return 0;
	}

	if (stats != NULL)
		stats->Failed++;
	return ret;
}

static void ShowHeaderBulkSummary(const HDDHEADERBULKSTATS *stats)
{
	if (stats == NULL)
		return;

	snprintf(DbgMsg, sizeof(DbgMsg),
	         LNG(Header_Summary),
	         stats->Injected, stats->Created,
	         stats->Skipped, stats->Failed,
	         stats->Invalid,
	         stats->PfsCopyFailed,
	         stats->Stopped ? LNG(Header_Stopped) : "");
	DebugDisp(DbgMsg);
}

static void InjectMatchingHeadersFromSource(const char *source_device, int create_missing)
{
	HDDHEADERBULKSTATS stats;
	char confirm[MAX_PATH];
	int source_count;
	int invalid_count;
	int partition_index;
	int prompt_ret;
	int party_size;
	int ret;
	int i;

	memset(&stats, 0, sizeof(stats));

	source_count = HddHeaderListSourcePartitions(source_device, hdd_header_source_partitions, MAX_PARTITIONS, &invalid_count);
	if (source_count < 0) {
		snprintf(DbgMsg, sizeof(DbgMsg), LNG(Header_Read_Error), source_device, source_count);
		DebugDisp(DbgMsg);
		return;
	}

	stats.Invalid = invalid_count;
	if (source_count == 0) {
		ShowHeaderBulkSummary(&stats);
		return;
	}

	if (create_missing) {
		snprintf(confirm, sizeof(confirm),
		         LNG(Header_Create),
		         source_device);
	} else {
		snprintf(confirm, sizeof(confirm),
		         LNG(Header_Matching),
		         source_device, source_device);
	}
	if (hddConfirm(confirm) != 1)
		return;

	unmountAll();
	unmountParty(0);
	unmountParty(1);

	for (i = 0; i < source_count; i++) {
		partition_index = FindInjectablePartitionIndexByName(hdd_header_source_partitions[i].name);
		if (partition_index >= 0) {
			InjectHeaderIntoPartition(PartyInfo[partition_index].Name, source_device, &stats);
			PartyInfo[partition_index].Usage = 0;
			continue;
		}

		if (FindPartitionIndexByName(hdd_header_source_partitions[i].name) >= 0) {
			stats.Skipped++;
			continue;
		}

		if (!create_missing) {
			stats.Skipped++;
			continue;
		}

		prompt_ret = HeaderCreateMissingDialog(hdd_header_source_partitions[i].name);
		if (prompt_ret == HEADER_CREATE_PROMPT_SKIP) {
			stats.Skipped++;
			continue;
		}
		if (prompt_ret == HEADER_CREATE_PROMPT_CANCEL) {
			stats.Stopped = 1;
			break;
		}

		drawMsg(LNG(Select_New_Partition_Size_In_MB));
		drawMsg(LNG(Select_New_Partition_Size_In_MB));
		party_size = sizeSelector(0);
		if (party_size <= 0) {
			stats.Stopped = 1;
			break;
		}

		ret = CreatePartyExact(hdd_header_source_partitions[i].name, party_size, 1);
		if (ret == HDD_PARTITION_CREATE_CANCELLED) {
			stats.Skipped++;
			continue;
		} else if (ret > 0) {
			stats.Created++;
			invalidatePartitionCaches();
			InjectHeaderIntoPartition(hdd_header_source_partitions[i].name, source_device, &stats);
		} else {
			stats.Failed++;
		}
	}

	ShowHeaderBulkSummary(&stats);
}
//------------------------------
//endfunc InjectMatchingHeadersFromSource
//--------------------------------------------------------------
void hddManager(void)
{
	char c[MAX_PATH];
	int Angle;
	int x, y, y0, y1, x2, y2;
	float x3, y3;
	int i, ret;
	int partySize;
	int pfsFree;
	int ray = 50;
	u64 Color;
	char tmp[MAX_PATH];
	char tooltip[MAX_TEXT_LINE];
	int top = 0, rows;
	int event, post_event = 0, ready = 0;
	int browser_sel = 0, browser_nfiles = 0;
	u64 lastMove;
	int Treat;

	rows = (Menu_end_y - Menu_start_y) / FONT_HEIGHT;

	loadHddModules();
	GetHddInfo();
	lastMove = Timer();

	event = 1;  //event = initial entry
	while (1) {
		int previous = browser_sel;

		//Pad response section
		// Preserve directional repeat for browsing long partition lists.
		waitPadReady(0, 0);
		if (promptInputReady(&ready) && readpad()) {
			if (new_pad) {
				//printf("Selected Partition: %d\n", browser_sel);
				event |= 2;  //event |= pad command
			}
			if (new_pad & PAD_UP)
				browser_sel--;
			else if (new_pad & PAD_DOWN)
				browser_sel++;
			else if (new_pad & PAD_LEFT)
				browser_sel -= rows / 2;
			else if (new_pad & PAD_RIGHT)
				browser_sel += rows / 2;
			else if ((new_pad & PAD_SELECT) || (new_pad & PAD_TRIANGLE)) {
				releaseUsageMounts();
				return;
			} else if (new_pad & PAD_L1) {
				ready = 0;
				ShowHddStatusInfo();
			} else if (new_pad & PAD_SQUARE) {
				ready = 0;
				if (PartyInfo[browser_sel].Treatment == TREAT_HDL_RAW) {
					waitForHddUsageProbe();
					loadHdlInfoModule();
					ret = HdlGetGameInfo(PartyInfo[browser_sel].Name, &PartyInfo[browser_sel].Game);
					if (ret == 0)
						PartyInfo[browser_sel].Treatment = TREAT_HDL_GAME;
					else {
						sprintf(DbgMsg, "HdlGetGameInfo(\"%s\",bf)\n=> %d", PartyInfo[browser_sel].Name, ret);
						DebugDisp(DbgMsg);
					}
				} else if (PartyInfo[browser_sel].Treatment == TREAT_HDL_GAME)
					PartyInfo[browser_sel].Treatment = TREAT_HDL_RAW;  //Press Square again to unload HDL info
			} else if (new_pad & PAD_R1) {                             //Starts clause for R1 menu
				ready = 0;
				ret = MenuParty(PartyInfo[browser_sel]);
				tmp[0] = 0;
				if (ret == CREATE) {
					drawMsg(LNG(Enter_New_Partition_Name));
					drawMsg(LNG(Enter_New_Partition_Name));
					if (keyboardNoRepeat(tmp, MAX_PART_NAME) > 0) {
						drawMsg(LNG(Select_New_Partition_Size_In_MB));
						drawMsg(LNG(Select_New_Partition_Size_In_MB));
						if ((ret = sizeSelector(0)) > 0) {
							if (hddConfirm(LNG(Create_New_Partition)) == 1) {
								CreateParty(tmp, ret);
								invalidatePartitionCaches();  //Tell FileBrowser to refresh partition lists
							}
						}
					}
				} else if (ret == REMOVE) {
					if (hddConfirm(LNG(Remove_Current_Partition)) == 1) {
						RemoveParty(PartyInfo[browser_sel]);
						invalidatePartitionCaches();  //Tell FileBrowser to refresh partition lists
					}
				} else if (ret == RENAME) {
					drawMsg(LNG(Enter_New_Partition_Name));
					drawMsg(LNG(Enter_New_Partition_Name));
					if (PartyInfo[browser_sel].Treatment == TREAT_HDL_GAME) {  //Rename HDL Game
						strcpy(tmp, PartyInfo[browser_sel].Game.Name);
						if (keyboardNoRepeat(tmp, MAX_PART_NAME) > 0) {
							if (hddConfirm(LNG(Rename_Current_Game)) == 1)
								RenameGame(PartyInfo[browser_sel], tmp);
						}
					} else {  //starts clause for normal partition RENAME
						strcpy(tmp, PartyInfo[browser_sel].Name);
						if (keyboardNoRepeat(tmp, MAX_PART_NAME) > 0) {
							if (hddConfirm(LNG(Rename_Current_Partition)) == 1) {
								RenameParty(PartyInfo[browser_sel], tmp);
								invalidatePartitionCaches();  //Tell FileBrowser to refresh partition lists
							}
						}
					}  //ends clause for normal partition RENAME
				} else if (ret == INJECT_HEADER) {
					const char *source_device = NULL;
					char source_dir[MAX_PATH];
					char confirm[MAX_PATH];
					int inject_mode;
					int pfs_files_copied;
					int pfs_copy_error;

					if (MenuHeaderSource(&source_device) >= 0)
						inject_mode = MenuHeaderInjectMode();
					else
						inject_mode = HEADER_INJECT_CANCEL;

					if (source_device != NULL && inject_mode == HEADER_INJECT_THIS_PARTITION) {
						snprintf(confirm, sizeof(confirm),
						         LNG(Header_Confirm), PartyInfo[browser_sel].Name, source_device,
						         source_device, PartyInfo[browser_sel].Name);
						size_t len = strlen(confirm);
						snprintf(confirm + len, sizeof(confirm) - len,
						         "\n%s: system.cnf; PS2: icon.sys, list.ico\n%s: boot.kelf, info.sys, jkt_*.png, BOOT.ELF",
						         LNG(Header_Required), LNG(Header_Optional));
						if (hddConfirm(confirm) == 1) {
							unmountAll();
							unmountParty(0);
							unmountParty(1);
							source_dir[0] = '\0';
							pfs_files_copied = 0;
							pfs_copy_error = 0;
							ret = InjectHddPartitionHeaderFromSource(PartyInfo[browser_sel].Name, source_device, source_dir, sizeof(source_dir),
							                                         &pfs_files_copied, &pfs_copy_error);
							PartyInfo[browser_sel].Usage = 0;
							if (ret >= 0) {
								if (pfs_copy_error < 0)
									snprintf(tmp, sizeof(tmp), LNG(Header_Copy_Error), pfs_copy_error);
								else if (pfs_files_copied > 0)
									snprintf(tmp, sizeof(tmp), LNG(Header_Copied), pfs_files_copied);
								else
									snprintf(tmp, sizeof(tmp), LNG(Header_Done), source_dir);
								drawMsg(tmp);
							} else {
								snprintf(tmp, sizeof(tmp), LNG(Header_Error), ret);
								drawMsg(tmp);
							}
							WaitTime = Timer();
							while (Timer() < WaitTime + 1500)
								;
						}
					} else if (source_device != NULL && inject_mode == HEADER_INJECT_MATCHING_PARTITIONS) {
						InjectMatchingHeadersFromSource(source_device, 0);
					} else if (source_device != NULL && inject_mode == HEADER_INJECT_MATCHING_CREATE_MISSING) {
						InjectMatchingHeadersFromSource(source_device, 1);
					}
				} else if (ret == REPAIR_PASSWORDS) {
					if (repairApaPasswords() == -EINPROGRESS)
						return;
				} else if (ret == VIEW_SYSTEM_CNF) {
					unmountAll();
					unmountParty(0);
					unmountParty(1);
					ret = EditHddPartitionHeaderSystemCnf(PartyInfo[browser_sel].Name);
					if (ret > 0)
						snprintf(tmp, sizeof(tmp), "%s", LNG(Header_Updated));
					else if (ret == 0)
						snprintf(tmp, sizeof(tmp), "%s", LNG(Header_Unchanged));
					else
						snprintf(tmp, sizeof(tmp), LNG(Header_Edit_Error), ret);
					drawMsg(tmp);
					WaitTime = Timer();
					while (Timer() < WaitTime + 1500)
						;
				} else if (ret == EXPAND) {
					drawMsg(LNG(Select_New_Partition_Size_In_MB));
					drawMsg(LNG(Select_New_Partition_Size_In_MB));
					partySize = PartyInfo[browser_sel].RawSize;
					if ((ret = sizeSelector(partySize)) > partySize) {
						if (hddConfirm(LNG(Expand_Current_Partition)) == 1) {
							ret -= partySize;
							ExpandParty(PartyInfo[browser_sel], ret);
							invalidatePartitionCaches();  //Tell FileBrowser to refresh partition lists
						}
					}
				} else if (ret == FORMAT) {
					hddFormatMenu();
					invalidatePartitionCaches();
					GetHddInfo();
					lastMove = Timer();
				} else if (ret == ENABLE_HDD_BOOT) {
					enableHddBoot();
				}
			}  //Ends clause for R1 menu
		}      //ends pad response section

		browser_nfiles = numParty;
		if (browser_sel >= browser_nfiles)
			browser_sel = browser_nfiles - 1;
		if (browser_sel < 0)
			browser_sel = 0;
		if (browser_sel != previous)
			lastMove = Timer();
		if (pollHddUsage(browser_sel, lastMove))
			event |= 1;

		if (event || post_event) {  //NB: We need to update two frame buffers per event
			clrScr(setting->color[COLOR_BACKGR]);
			top = getCenteredListTop(browser_sel, browser_nfiles, rows);

			y = Menu_start_y;

			FormatHddStatus(c, sizeof(c));
			x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(c) * FONT_WIDTH) / 2;
			printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, 0);

			if (TV_mode != TV_mode_PAL)
				y += FONT_HEIGHT + 10;
			else
				y += FONT_HEIGHT + 11;

			drawOpSprite(setting->color[COLOR_FRAME],
			             SCREEN_MARGIN, y - 6,
			             SCREEN_WIDTH / 2 - 20, y - 4);

			snprintf(c, sizeof(c), "%s:  %s / %s:  %s", LNG(CONNECTED), hddConnected ? LNG(YES) : LNG(NO),
			         LNG(FORMATED), hddFilesystem ? LNG(YES) : hddProbeError < 0 ? "?" : LNG(NO));

			x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(c) * FONT_WIDTH) / 2;
			printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));

			drawOpSprite(setting->color[COLOR_FRAME],
			             SCREEN_WIDTH / 2 - 21, Frame_start_y,
			             SCREEN_WIDTH / 2 - 19, Frame_end_y);

			if (TV_mode != TV_mode_PAL)
				y += FONT_HEIGHT + 11;
			else
				y += FONT_HEIGHT + 12;

			drawOpSprite(setting->color[COLOR_FRAME],
			             SCREEN_MARGIN, y - 6,
			             SCREEN_WIDTH / 2 - 20, y - 4);

			if (hddFilesystem) {
				if (hddApaSize && hddApaSize < hddSize)
					sprintf(c, "APA: %u %s", hddApaSize, LNG(MB));
				else
					sprintf(c, "%s: %u %s", LNG(HDD_SIZE), hddSize, LNG(MB));
				x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(c) * FONT_WIDTH) / 2;
				printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));
			}
			if (hddFilesystem & HDD_FS_APA) {
				y += FONT_HEIGHT;
				sprintf(c, "%s: %u %s", LNG(HDD_USED), hddUsed, LNG(MB));
				printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));
				y += FONT_HEIGHT;
				sprintf(c, "%s: %u %s", LNG(HDD_FREE), hddFreeSpace, LNG(MB));
				printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));

				if (TV_mode != TV_mode_PAL)
					ray = 45;
				else
					ray = 55;

				x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x);
				if (TV_mode != TV_mode_PAL)
					y += ray + 20;
				else
					y += ray + 25;

				Angle = 0;

				for (i = 0; i < 360; i++) {
					if ((Angle = i - 90) >= 360)
						Angle = i + 270;
					if (((i * 100) / 360) >= hddFree)
						Color = setting->color[COLOR_GRAPH2];
					else
						Color = setting->color[COLOR_GRAPH1];
					x3 = ray * cosdgf(Angle);
					if (TV_mode != TV_mode_PAL)
						y3 = (ray - 5) * sindgf(Angle);
					else
						y3 = (ray)*sindgf(Angle);
					x2 = x + x3;
					y2 = y + (y3);
					gsKit_prim_line(gsGlobal, x, y, x2, y2, 1, Color);
					gsKit_prim_line(gsGlobal, x, y, x2 + 1, y2, 1, Color);
					gsKit_prim_line(gsGlobal, x, y, x2, y2 + 1, 1, Color);
				}

				sprintf(c, "%d%% %s", hddFree, LNG(FREE));
				printXY(c, x - FONT_WIDTH * 4, y - FONT_HEIGHT / 4, setting->color[COLOR_TEXT], TRUE, 0);

				if (TV_mode != TV_mode_PAL)
					y += ray + 15;
				else
					y += ray + 20;

				drawOpSprite(setting->color[COLOR_FRAME],
				             SCREEN_MARGIN, y - 6,
				             SCREEN_WIDTH / 2 - 20, y - 4);

				Treat = numParty ? PartyInfo[browser_sel].Treatment : TREAT_NOACCESS;
				if (Treat == TREAT_SYSTEM) {
					sprintf(c, "%s: %d %s", LNG(Raw_SIZE), (int)PartyInfo[browser_sel].RawSize, LNG(MB));
					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(c) * FONT_WIDTH) / 2;
					printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));
					y += FONT_HEIGHT;
					strcpy(c, LNG(Reserved_for_system));
					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(c) * FONT_WIDTH) / 2;
					printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));
					y += FONT_HEIGHT;
					pfsFree = 0;
				} else if (Treat == TREAT_NOACCESS) {
					sprintf(c, "%s: %d %s", LNG(Raw_SIZE), (int)PartyInfo[browser_sel].RawSize, LNG(MB));
					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(c) * FONT_WIDTH) / 2;
					printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));
					y += FONT_HEIGHT;
					strcpy(c, LNG(Inaccessible));
					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(c) * FONT_WIDTH) / 2;
					printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));
					y += FONT_HEIGHT;
					pfsFree = 0;
				} else if (Treat == TREAT_HDL_RAW) {  //starts clause for HDL without GameInfo
					//---------- Start of clause for HDL game partitions ----------
					//dlanor NB: Not properly implemented yet
					sprintf(c, "%s: %d %s", LNG(Raw_SIZE), (int)PartyInfo[browser_sel].RawSize, LNG(MB));
					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(c) * FONT_WIDTH) / 2;
					printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));
					y += FONT_HEIGHT * 4;
					strcpy(c, LNG(Info_not_loaded));
					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(c) * FONT_WIDTH) / 2;
					printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));
					pfsFree = -1;                      //Disable lower pie chart display
				} else if (Treat == TREAT_HDL_GAME) {  //starts clause for HDL with GameInfo
					y += FONT_HEIGHT / 4;

					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) -
					    (strlen(LNG(GAME_INFORMATION)) * FONT_WIDTH) / 2;
					printXY(LNG(GAME_INFORMATION), x, y,
					        setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));

					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(PartyInfo[browser_sel].Game.Name) * FONT_WIDTH) / 2;
					y += FONT_HEIGHT * 2;
					printXY(PartyInfo[browser_sel].Game.Name, x, y,
					        setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));

					y += FONT_HEIGHT + FONT_HEIGHT / 2 + FONT_HEIGHT / 4;
					sprintf(c, "%s: %s", LNG(STARTUP), PartyInfo[browser_sel].Game.Startup);
					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(c) * FONT_WIDTH) / 2;
					printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));
					y += FONT_HEIGHT + FONT_HEIGHT / 2;
					sprintf(c, "%s: %d %s", LNG(SIZE), (int)PartyInfo[browser_sel].RawSize, LNG(MB));
					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(c) * FONT_WIDTH) / 2;
					printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));
					y += FONT_HEIGHT + FONT_HEIGHT / 2;
					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) -
					    (strlen(LNG(TYPE_DVD_GAME)) * FONT_WIDTH) / 2;
					if (PartyInfo[browser_sel].Game.Is_Dvd == 1)
						printXY(LNG(TYPE_DVD_GAME), x, y,
						        setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));
					else
						printXY(LNG(TYPE_CD_GAME), x, y,
						        setting->color[COLOR_TEXT], TRUE, ((SCREEN_WIDTH / 2 - 20) - SCREEN_MARGIN - 2 * FONT_WIDTH));
					pfsFree = -1;  //Disable lower pie chart display
					//---------- End of clause for HDL game partitions ----------
				} else {  //ends clause for HDL, starts clause for normal partitions
					PARTYINFO *part = &PartyInfo[browser_sel];

					sprintf(c, "%s: %u %s", LNG(PFS_SIZE), (u32)part->RawSize, LNG(MB));
					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x) - (strlen(c) * FONT_WIDTH) / 2;
					printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, SCREEN_WIDTH / 2 - 20);
					y += FONT_HEIGHT;
					if (part->Usage == 1) {
						sprintf(c, "%s: %u %s", LNG(PFS_USED), (u32)(part->RawSize - part->FreeSize), LNG(MB));
						printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, SCREEN_WIDTH / 2 - 20);
						y += FONT_HEIGHT;
						sprintf(c, "%s: %u %s", LNG(PFS_FREE), (u32)part->FreeSize, LNG(MB));
						pfsFree = (part->FreeSize * 100) / part->RawSize;
					} else {
						if (part->Usage < 0 && !part->RetryAt)
							snprintf(c, sizeof(c), "%s (%d)", LNG(Info_not_loaded), part->Usage);
						else
							snprintf(c, sizeof(c), "%s", LNG(Reading_HDD_Information));
						x = Menu_start_x + (SCREEN_WIDTH / 2 - 25 - Menu_start_x - (int)strlen(c) * FONT_WIDTH) / 2;
						if (x < Menu_start_x)
							x = Menu_start_x;
						pfsFree = -1;
					}
					printXY(c, x, y, setting->color[COLOR_TEXT], TRUE, SCREEN_WIDTH / 2 - 20 - x);
				}  //ends clause for normal partitions

				if (pfsFree >= 0) {  //Will be negative when skipping this graph
					x = ((((SCREEN_WIDTH / 2 - 25) - Menu_start_x) / 2) + Menu_start_x);
					if (TV_mode != TV_mode_PAL)
						y += ray + 20;
					else
						y += ray + 25;

					Angle = 0;

					for (i = 0; i < 360; i++) {
						if ((Angle = i - 90) >= 360)
							Angle = i + 270;
						if (((i * 100) / 360) >= pfsFree)
							Color = setting->color[COLOR_GRAPH2];
						else
							Color = setting->color[COLOR_GRAPH1];
						x3 = ray * cosdgf(Angle);
						if (TV_mode != TV_mode_PAL)
							y3 = (ray - 5) * sindgf(Angle);
						else
							y3 = (ray)*sindgf(Angle);
						x2 = x + x3;
						y2 = y + (y3);
						gsKit_prim_line(gsGlobal, x, y, x2, y2, 1, Color);
						gsKit_prim_line(gsGlobal, x, y, x2 + 1, y2, 1, Color);
						gsKit_prim_line(gsGlobal, x, y, x2, y2 + 1, 1, Color);
					}

					sprintf(c, "%d%% %s", pfsFree, LNG(FREE));
					printXY(c, x - FONT_WIDTH * 4, y - FONT_HEIGHT / 2, setting->color[COLOR_TEXT], TRUE, 0);
				}

				rows = (Menu_end_y - Menu_start_y) / FONT_HEIGHT;

				x = SCREEN_WIDTH / 2 - FONT_WIDTH;
				y = Menu_start_y;

				for (i = 0; i < rows; i++) {
					if (top + i >= browser_nfiles)
						break;
					if (top + i == browser_sel)
						Color = setting->color[COLOR_SELECT];  //Highlight cursor line
					else
						Color = setting->color[COLOR_TEXT];

					strcpy(tmp, PartyInfo[top + i].Name);
					printXY(tmp, x + 4, y, Color, TRUE, ((SCREEN_WIDTH - SCREEN_MARGIN) - (SCREEN_WIDTH / 2 - FONT_WIDTH)));
					y += FONT_HEIGHT;
				}                             //ends for, so all browser rows were fixed above
				if (browser_nfiles > rows) {  //if more files than available rows, use scrollbar
					drawFrame(SCREEN_WIDTH - SCREEN_MARGIN - LINE_THICKNESS * 8, Frame_start_y,
					          SCREEN_WIDTH - SCREEN_MARGIN, Frame_end_y, setting->color[COLOR_FRAME]);
					y0 = (Menu_end_y - Menu_start_y + 8) * ((double)top / browser_nfiles);
					y1 = (Menu_end_y - Menu_start_y + 8) * ((double)(top + rows) / browser_nfiles);
					drawOpSprite(setting->color[COLOR_FRAME],
					             SCREEN_WIDTH - SCREEN_MARGIN - LINE_THICKNESS * 6, (y0 + Menu_start_y - 4),
					             SCREEN_WIDTH - SCREEN_MARGIN - LINE_THICKNESS * 2, (y1 + Menu_start_y - 4));
				}  //ends clause for scrollbar
			}      //ends hdd formated
			//Tooltip section
			snprintf(tooltip, sizeof(tooltip), "R1:%s L1:%s  \xFF"
			                                   "3:%s",
			         LNG(MENU), LNG(Status_Info), LNG(Exit));
			if (PartyInfo[browser_sel].Treatment == TREAT_HDL_RAW) {
				sprintf(tmp, " \xFF"
				             "2:%s",
				        LNG(Load_HDL_Game_Info));
				strcat(tooltip, tmp);
			}
			if (PartyInfo[browser_sel].Treatment == TREAT_HDL_GAME) {
				sprintf(tmp, " \xFF"
				             "2:%s",
				        LNG(Unload_HDL_Game_Info));
				strcat(tooltip, tmp);
			}
			setScrTmp(hddManagerTitle(), tooltip);
			drawScr();
		} else {
			drawMsg(hddManagerTitle());
		}
		post_event = event;
		event = 0;
	}  //ends while

	return;
}
//------------------------------
//endfunc hddManager
//--------------------------------------------------------------
