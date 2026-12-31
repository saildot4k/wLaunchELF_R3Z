// Exclusive FTP session, adapted from R3LaunchELF's ftp_session.c and dash_ftp.c.
#include "launchelf.h"
#include "init.h"
#include "filer_shared.h"
#include "ftp_protocol.h"
#include "main_title.h"
#include <sifrpc.h>

static int session_active, running, power_off;

int ftpSessionActive(void)
{
	return session_active;
}

// Called by the UI thread. Let FTP close its files before powering down DEV9.
int ftpRequestPowerOff(void)
{
	if (!running)
		return 0;
	if (!power_off)
		drawPowerOffMessage();
	power_off = 1;
	return 1;
}

#ifndef NO_IOP_RESET
extern u8 netman_irx[], smap_netman_irx[], ps2ip_nm_irx[], ps2ftpd_irx[];
extern int size_netman_irx, size_smap_netman_irx, size_ps2ip_nm_irx, size_ps2ftpd_irx;

static SifRpcClientData_t client __attribute__((aligned(64)));
static LsFtpStatus status __attribute__((aligned(64)));
static unsigned int generation;

static int bindFtp(void)
{
	memset(&client, 0, sizeof(client));
	for (int attempt = 0; attempt < 1000; attempt++) {
		if (SifBindRpc(&client, LS_FTP_RPC_ID, 0) < 0)
			break;
		if (client.server)
			return 1;
		DelayThread(1000);
	}
	return 0;
}

static int startModule(const char *name, u8 *image, int size, const char *args, int len, char *message)
{
	int id, result = -1;

	snprintf(message, MAX_PATH, "FTP: starting %s...", name);
	drawMsg(message);
	id = SifExecModuleBuffer(image, size, len, args, &result);
	if (id < 0 || result != 0) {
		snprintf(message, MAX_PATH, "FTP: %s failed (ID %d, result %d).", name, id, result);
		return 0;
	}
	return 1;
}

static int startFtp(char *message)
{
	char args[sizeof("-anonymous\0-no-hdd\0-dvr\0-xfrom")] = "-anonymous";
	int len = sizeof("-anonymous");
	int devices = prepareFtpDevices();

	if (devices < 0) {
		snprintf(message, MAX_PATH, "FTP: DEV9 could not start.");
		return 0;
	}
	if (devices & FTP_NO_HDD) {
		memcpy(args + len, "-no-hdd", sizeof("-no-hdd"));
		len += sizeof("-no-hdd");
	}
	if (devices & FTP_DVR) {
		memcpy(args + len, "-dvr", sizeof("-dvr"));
		len += sizeof("-dvr");
	}
	if (devices & FTP_XFROM) {
		memcpy(args + len, "-xfrom", sizeof("-xfrom"));
		len += sizeof("-xfrom");
	}

	// Register the network interface before PS2IP-NM reads the MAC address.
	if (!startModule("NetMan", netman_irx, size_netman_irx, NULL, 0, message) ||
	    !startModule("SMAP", smap_netman_irx, size_smap_netman_irx, NULL, 0, message) ||
	    !startModule("PS2IP-NM", ps2ip_nm_irx, size_ps2ip_nm_irx, if_conf, if_conf_len, message) ||
	    !startModule("PS2FTPD", ps2ftpd_irx, size_ps2ftpd_irx, args, len, message))
		return 0;

	drawMsg("FTP: connecting to server...");
	if (!bindFtp()) {
		snprintf(message, MAX_PATH, "FTP: control service did not respond.");
		return 0;
	}
	message[0] = '\0';
	return 1;
}

static int ftpExchange(int command)
{
	if (generation != getIopResetGeneration())
		return 0;
	memset(&status, 0, sizeof(status));
	return SifCallRpc(&client, command, 0, NULL, 0, &status, sizeof(status), NULL, NULL) >= 0 &&
	       status.version == LS_FTP_PROTOCOL_VERSION;
}

static void formatCommand(char *line, size_t size, const LsFtpCommand *command)
{
	int year = command->year, month = command->month, day = command->day;
	int hour = command->hour, minute = command->minute, second = command->second;
	char time[16] = "--:--:--";

	if (!command->text[0]) {
		line[0] = '\0';
		return;
	}
	if (year && menuTitleConvertTimestampToLocalTime(&year, &month, &day, &hour, &minute, &second))
		snprintf(time, sizeof(time), "%02d:%02d:%02d", hour, minute, second);
	snprintf(line, size, "%s  %.48s", time, command->text);
	// Client filenames must not inject line breaks or controller glyphs.
	for (char *p = line; *p; p++)
		if ((unsigned char)*p < 32 || (unsigned char)*p > 126)
			*p = '?';
}

static void drawFtpPanel(int stopping)
{
	char lines[LS_FTP_HISTORY_COUNT][64], panel[640], progress[64] = "";
	u64 bytes = ((u64)status.bytes_high << 32) | status.bytes_low;

	for (int i = 0; i < LS_FTP_HISTORY_COUNT; i++)
		formatCommand(lines[i], sizeof(lines[i]), &status.history[i]);
	if (!lines[0][0])
		strcpy(lines[0], status.clients ? "Waiting for a command" : "Waiting for a connection");
	if (status.transfers)
		snprintf(progress, sizeof(progress), "Transferred: %llu KB", (unsigned long long)(bytes / 1024));
	snprintf(panel, sizeof(panel),
	         "%s\n\nIP address: %-15s    Port: 21\n"
	         "FTP clients: %d    Active transfers: %d\n\n"
	         "Recent commands\n%s\n%s\n%s\n%s\n\n%s",
	         stopping ? "Stopping FTP" : "FTP server running", ip, status.clients, status.transfers,
	         lines[0], lines[1], lines[2], progress,
	         stopping ? "Closing files and connections..." : "Stop FTP to return to wLE-R3Z.");
	clrScr(setting->color[COLOR_BACKGR]);
	setScrTmp(power_off ? LNG(Powering_Off_Console) : "Anonymous FTP access - use a trusted LAN",
	          stopping ? "" : (swapKeys ? "\xff" "0 Cancel / Stop FTP" : "\xff" "1 Cancel / Stop FTP"));
	nonDialog(panel);
}
#endif

void runFtpServer(char *message)
{
#ifdef NO_IOP_RESET
	snprintf(message, MAX_PATH, "FTP Server requires IOP reset support.");
#else
	const u32 cancel = swapKeys ? PAD_CIRCLE : PAD_CROSS;
	int stopping = 0;
	u64 next_poll = 0;

	message[0] = '\0';
	filerRootMcPollIdle();
	getIpConfig();
	drawMsg("Starting FTP Server...");
	session_active = 1;
	if (!startFtp(message))
		goto restore;

	generation = getIopResetGeneration();
	power_off = 0;
	running = 1;
	for (;;) {
		int cancel_pressed = readpad_noRepeat() && (new_pad & cancel);
		int stop = !stopping && (cancel_pressed || power_off);
		if (stop || Timer() >= next_poll) {
			if (!ftpExchange(stop ? LS_FTP_STOP : LS_FTP_STATUS)) {
				snprintf(message, MAX_PATH, "Lost communication with FTP Server.");
				break;
			}
			if (status.state == LS_FTP_STOPPED) {
				if (status.error < 0)
					snprintf(message, MAX_PATH, "FTP could not close a file or partition.");
				break;
			}
			stopping = status.state == LS_FTP_STOPPING;
			drawFtpPanel(stopping);
			next_poll = Timer() + 100;
		}
		drawScr();
	}
	running = 0;
	if (power_off)
		closeAllAndPoweroff();
restore:
	session_active = 0;
	if (message[0])
		drawMsg(message);
	rebootIopAndReloadCoreStackSilent();
#endif
}
