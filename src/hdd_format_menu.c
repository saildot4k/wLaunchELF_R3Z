// HDD Manager screens for the R3LaunchELF disk formatters.
#include "launchelf.h"
#include "init.h"
#include "hdd_format.h"
#include "hdd_format_psx.h"

static int formatting;

int hddFormatInProgress(void)
{
	return formatting;
}

// All formatter steps occupy the same area of HDD Manager. Repaint both
// buffers on a change, including before blocking storage and IOP calls.
static void drawFormatBody(const char *heading, const char *body, const char *tooltip)
{
	int x = Menu_start_x + 2 * FONT_WIDTH;
	int y = Menu_start_y + FONT_HEIGHT;

	clrScr(setting->color[COLOR_BACKGR]);
	setScrTmp(hddManagerTitle(), tooltip);
	printXY(heading, x, y, setting->color[COLOR_SELECT], TRUE, 0);
	y += FONT_HEIGHT + FONT_HEIGHT / 2;
	drawOpSprite(setting->color[COLOR_FRAME], x, y, SCREEN_WIDTH - x, y + 2);
	y += FONT_HEIGHT;
	while (*body) {
		char line[MAX_TEXT_LINE + 1];
		const char *end = strchr(body, '\n');
		snprintf(line, sizeof(line), "%.*s", end ? (int)(end - body) : MAX_TEXT_LINE, body);
		printXY(line, x, y, setting->color[COLOR_TEXT], TRUE, SCREEN_WIDTH - 2 * x);
		if (!end) break;
		body = end + 1;
		y += FONT_HEIGHT;
	}
}

static void showFormatPage(const char *heading, const char *body, const char *tooltip,
                           const char *const items[], int count, int selected)
{
	for (int frame = 0; frame < 2; frame++) {
		drawFormatBody(heading, body, tooltip);
		int x = Menu_start_x + 4 * FONT_WIDTH;
		int y = Menu_start_y + 13 * FONT_HEIGHT;
		for (int i = 0; i < count; i++, y += 2 * FONT_HEIGHT) {
			if (i == selected && count > 1)
				drawChar(LEFT_CUR, x - 2 * FONT_WIDTH, y, setting->color[COLOR_SELECT]);
			printXY(items[i], x, y, setting->color[i == selected ? COLOR_SELECT : COLOR_TEXT],
			        TRUE, SCREEN_WIDTH - 2 * x);
		}
		drawScr();
	}
}

void hddFormatProgress(const char *stage, uint32_t done, uint32_t total)
{
	static char last[96];
	char text[96];
	if (total)
		snprintf(text, sizeof(text), "%s... %u%%", stage, (unsigned)((uint64_t)done * 100 / total));
	else
		snprintf(text, sizeof(text), "%s...", stage);
	if (!done || strcmp(last, text)) {
		strcpy(last, text);
		showFormatPage(formatting ? LNG(Fmt_Working) : LNG(Fmt_Preparing), text,
		               LNG(Fmt_Power), NULL, 0, 0);
	}
}

static int cancelPressed(void)
{
	return new_pad & (PAD_TRIANGLE | (swapKeys ? PAD_CIRCLE : PAD_CROSS));
}

static void formatTooltip(char *text, size_t size, const char *action)
{
	snprintf(text, size, "\xff%c %s    \xff%c %s", swapKeys ? '1' : '0', action,
	         swapKeys ? '0' : '1', LNG(Cancel));
}

// A lazy driver load may replace the top line after a page has been drawn.
// Restore the manager title on both buffers as the prompt waits for input.
static void waitForFormatInput(int *ready)
{
	while (!readHddPrompt(ready))
		drawMsg(hddManagerTitle());
}

void hddActionNotice(const char *heading, const char *message)
{
	char tooltip[MAX_TEXT_LINE + 1];
	snprintf(tooltip, sizeof(tooltip), "\xff%c %s", swapKeys ? '1' : '0', LNG(OK));
	showFormatPage(heading, message, tooltip, NULL, 0, 0);
	int ready = 0;
	waitForFormatInput(&ready);
}

static int choose(const char *heading, const char *body, const char *const items[], int count)
{
	char tooltip[MAX_TEXT_LINE + 1];
	int selected = 0, previous = -1, ready = 0;

	formatTooltip(tooltip, sizeof(tooltip), LNG(OK));
	for (;;) {
		if (selected != previous) {
			showFormatPage(heading, body, tooltip, items, count, selected);
			previous = selected;
		}
		waitForFormatInput(&ready);
		if (cancelPressed())
			return -1;
		if (new_pad & (swapKeys ? PAD_CROSS : PAD_CIRCLE))
			return selected;
		if (new_pad & PAD_UP)
			selected = (selected + count - 1) % count;
		else if (new_pad & PAD_DOWN)
			selected = (selected + 1) % count;
	}
}

int hddActionConfirm(const char *heading, const char *message)
{
	const char *options[] = {LNG(Cancel), LNG(OK)};
	return choose(heading, message, options, 2) == 1;
}

#ifndef NO_IOP_RESET
static void formatNotice(const char *message)
{
	hddActionNotice(LNG(Format), message);
}

static int confirmFormat(const char *review, const char *warning)
{
	const char *next[] = {LNG(Cancel), LNG(Fmt_Continue)};
	const char *erase[] = {LNG(Cancel), LNG(Fmt_Now)};
	return choose(LNG(Fmt_Review), review, next, 2) == 1 &&
	       choose(LNG(Fmt_Final), warning, erase, 2) == 1;
}

static int pickSize(const char *heading, const char *details, int min, int max, int value, int psx)
{
	int step = psx ? 1 : 128, large = psx ? 10 : 1024, largest = psx ? 100 : 10240;
	const char *unit = psx ? LNG(GB) : "MiB";
	char directions[64], body[384], tooltip[MAX_TEXT_LINE + 1], field[64];
	int previous = -1, ready = 0;

	snprintf(directions, sizeof(directions), "%s / %s", LNG(Left), LNG(Right));
	int width = 24;
	if ((int)strlen(LNG(Fmt_Large_Step)) >= width)
		width = strlen(LNG(Fmt_Large_Step)) + 1;
	snprintf(body, sizeof(body), "%s\n\n%-*s%d - %d %s\n\n%-*s%d %s\n%-*s%d %s\n%-*s%d %s",
	         details, width, LNG(Fmt_Range), min, max, unit, width, directions, step, unit,
	         width, LNG(Fmt_Large_Step), large, unit, width, "L2 / R2", largest, unit);
	formatTooltip(tooltip, sizeof(tooltip), LNG(Fmt_Use_Size));
	for (;;) {
		if (value < min) value = min;
		if (value > max) value = max;
		if (value != previous) {
			snprintf(field, sizeof(field), "%s    \xff<  %d %s  \xff:",
			         psx ? LNG(Fmt_Area) : LNG(Fmt_Extra), value, unit);
			const char *sizeRow[] = {field};
			showFormatPage(heading, body, tooltip, sizeRow, 1, 0);
			previous = value;
		}
		waitForFormatInput(&ready);
		if (cancelPressed()) return -1;
		if (new_pad & (swapKeys ? PAD_CROSS : PAD_CIRCLE)) return value;
		if (new_pad & PAD_LEFT) value -= step;
		else if (new_pad & PAD_RIGHT) value += step;
		else if (new_pad & (PAD_L1 | PAD_DOWN)) value -= large;
		else if (new_pad & (PAD_R1 | PAD_UP)) value += large;
		else if (new_pad & PAD_L2) value -= largest;
		else if (new_pad & PAD_R2) value += largest;
	}
}

static void restoreStack(int error, const char *stage, int started, int bootFailed)
{
	char message[384] = "";
	hddFormatProgress(LNG(Fmt_Reload), 0, 0);
	closeKeyboardIfOpened();
	rebootIopAndReloadCoreStackSilent();
	int ready = loadHddModules();
	formatting = 0;
	if (error < 0) {
		snprintf(message, sizeof(message), LNG(Fmt_Failure), stage, error);
		size_t len = strlen(message);
		snprintf(message + len, sizeof(message) - len, "\n%s",
		         started ? LNG(Fmt_Partial) : LNG(Fmt_Not_Started));
	} else if (started) {
		snprintf(message, sizeof(message), "%s%s%s", LNG(HDD_Formated),
		         bootFailed ? "\n" : "", bootFailed ? LNG(Fmt_Boot_Error) : "");
	}
	if (!ready) {
		size_t len = strlen(message);
		snprintf(message + len, sizeof(message) - len, "%s%s", len ? "\n" : "", LNG(Fmt_Reload_Error));
	}
	if (message[0])
		formatNotice(message);
}

static void formatPs2(void)
{
	const char *options[] = {"APA", "exFAT", "APA-Jail A2"};
	HddFormatPlan plan;
	char title[128], review[384], layout[160];
	int reserve = 0, started = 0;
	int total = fileXioDevctl("hdd0:", HDIOC_TOTALSECTOR, NULL, 0, NULL, 0);
	if (total >= -4095 && total <= 0) {
		formatNotice(LNG(Fmt_Size_Error));
		return;
	}
	snprintf(title, sizeof(title), "hdd0 (%u MiB)\n%s", (u32)total / 2048, LNG(Fmt_Erase_Partitions));
#ifdef EXFAT
	int kind = choose(LNG(Fmt_Choose), title, options, 3);
#else
	int kind = choose(LNG(Fmt_Choose), title, options, 1);
#endif
	if (kind < 0) return;
	if (kind == HDD_FORMAT_APA_JAIL) {
		reserve = pickSize(LNG(Fmt_Choose_Extra),
		                   LNG(Fmt_Extra_Details),
		                   0, hddFormatMaxReserve(total), 0, 0);
		if (reserve < 0) return;
	}
	if (hddFormatPlan(&plan, kind, total, reserve, (uint32_t)Timer()) < 0) {
		formatNotice(LNG(Fmt_Layout_Error));
		return;
	}
	if (kind == HDD_FORMAT_APA_JAIL) {
		snprintf(layout, sizeof(layout), LNG(Fmt_Jail_Size), (unsigned)(plan.apa_sectors / 2048), reserve);
		size_t len = strlen(layout);
		snprintf(layout + len, sizeof(layout) - len, "\nRECOVERY %u MiB (ext2)\nexFAT %u MiB",
		         HDD_FORMAT_RECOVERY_MB, (unsigned)(plan.exfat_sectors / 2048));
	} else if (kind == HDD_FORMAT_EXFAT)
		snprintf(layout, sizeof(layout), "exFAT %u MiB", (unsigned)(plan.exfat_sectors / 2048));
	else
		snprintf(layout, sizeof(layout), "%s", LNG(Fmt_APA));
	int enableBoot = kind == HDD_FORMAT_APA || kind == HDD_FORMAT_APA_JAIL;
	snprintf(review, sizeof(review), "hdd0 (%u MiB) - %s\n\n%s%s%s\n\n%s",
	         (u32)total / 2048, options[kind], layout,
	         enableBoot ? "\n" : "", enableBoot ? LNG(Fmt_Boot) : "", LNG(Fmt_Loss));
	if (!confirmFormat(review, LNG(Fmt_Erase))) return;

	formatting = 1;
	hddFormatProgress(LNG(Fmt_Load), 0, 0);
	int rc = hddFormatLoad();
	if (!rc)
		rc = hddFormatDisk(&plan, &started);
	int bootFailed = 0;
	if (!rc && started && enableBoot) {
		hddFormatProgress(LNG(Stage_HDD_Boot), 0, 0);
		bootFailed = hddEnableBootFlag() < 0;
	}
	// Even a failed RPC can leave ATA detached or driver caches stale.
	restoreStack(rc, started ? LNG(Fmt_Disk) : LNG(Fmt_Start), started, bootFailed);
}

#ifdef DVRP
static void formatPsx(int oldStatus)
{
	PsxFormatLimits limits;
	char review[512], message[384];
	const char *stage = LNG(PSX_Load_Storage);
	int started = 0;
	hddFormatProgress(stage, 0, 0);
	int rc = resetPsxFormatIop(0);
	if (rc < 0) goto restore;
	stage = LNG(PSX_Check_HDD);
	hddFormatProgress(stage, 0, 0);
	rc = psxFormatProbe(&limits);
	if (rc < 0) goto restore;
	if ((limits.layout == PSX_LAYOUT_UNFORMATTED) != (oldStatus == 1)) {
		rc = -EIO;
		goto restore;
	}
	int keep = limits.layout == PSX_LAYOUT_PRESERVABLE;
	const char *options[] = {keep ? LNG(PSX_Keep) : LNG(Cancel),
	                         LNG(PSX_Rebuild)};
	snprintf(message, sizeof(message), "%s\n\n%s",
	         keep ? LNG(PSX_DVR_Loss) : LNG(PSX_Rebuild_Only), LNG(PSX_Next));
	int choice = choose(LNG(PSX_Layout), message, options, 2);
	if (choice < 0 || (!keep && choice == 0)) goto restore;
	PsxFormatMode mode = choice ? PSX_REBUILD : PSX_KEEP_SYSTEM;
	const char *heading = mode == PSX_KEEP_SYSTEM ?
	                      LNG(PSX_Size_Keep) :
	                      LNG(PSX_Size_Format);
	const char *cap = limits.lba48 ? "DVRP LBA48" : LNG(PSX_Limit);
	snprintf(message, sizeof(message), "%s\n%s%s%s", cap, LNG(PSX_Reserve),
	         limits.lba48 ? "" : "\n", limits.lba48 ? "" : LNG(PSX_LBA48));
	int gb = pickSize(heading, message, choice ? 2 : limits.min_keep_gb, limits.max_gb, 40, 1);
	if (gb < 0) goto restore;
	char warning[192];
	if (mode == PSX_REBUILD) {
		snprintf(warning, sizeof(warning), "%s", LNG(PSX_Erase));
	} else {
		char remove[112];
		snprintf(remove, sizeof(remove), LNG(PSX_Remove), limits.remove_count);
		snprintf(warning, sizeof(warning), "%s.\n%s", LNG(PSX_Keep), remove);
	}
	snprintf(review, sizeof(review), "%s (%s)\n%d %s (%u MiB)\n\n%s\n%s",
	         LNG(PSX_Size), cap, gb, LNG(GB), (unsigned)(psxFormatTarget(&limits, gb) / 2048),
	         warning, LNG(PSX_Return));
	snprintf(message, sizeof(message), "%s    %d %s\n\n%s\n%s",
	         LNG(Fmt_Area), gb, LNG(GB), warning, LNG(PSX_Irreversible));
	if (!confirmFormat(review, message)) goto restore;
	formatting = 1;
	rc = psxFormatExecute(&limits, gb, mode, &started, &stage);
	if (started) {
		if (rc < 0) {
			snprintf(message, sizeof(message), LNG(Fmt_Failure), stage, rc);
			size_t len = strlen(message);
			snprintf(message + len, sizeof(message) - len, "\n%s\n%s", LNG(Fmt_Partial), LNG(PSX_Returning));
		} else {
			snprintf(message, sizeof(message), "%s\n%s", LNG(PSX_Done), LNG(PSX_Returning));
		}
		formatNotice(message);
		CleanUpForExec();
		ExecOSD(0, NULL);
		Exit(1);
	}
restore:
	restoreStack(rc, stage, 0, 0);
}
#endif
#endif

void hddFormatMenu(void)
{
#ifndef NO_IOP_RESET
	waitForHddUsageProbe();
#ifdef FTP_SERVER
	if (ftpSessionActive()) {
		formatNotice(LNG(Fmt_Stop_FTP));
		return;
	}
#endif
	if (vmcMounted[0] || vmcMounted[1]) {
		formatNotice(LNG(Fmt_Unmount));
		return;
	}
	for (int i = 0; i < MOUNT_LIMIT; i++) {
		if (mountedParty[i][0]) {
			formatNotice(LNG(Fmt_Mounted));
			return;
		}
	}
	int status = fileXioDevctl("hdd0:", HDIOC_STATUS, NULL, 0, NULL, 0);
	if (status != 0 && status != 1) {
		formatNotice(LNG(Fmt_Unavailable));
		return;
	}
	if (console_is_PSX) {
#ifdef DVRP
		formatPsx(status);
#endif
		return;
	}
	formatPs2();
#endif
}
