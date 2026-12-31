#include "launchelf.h"
#include "gui_neutrino.h"

static const struct {
	int mode;
	int label;
} compatibility_options[] = {
	{0, LANG_Neo_Fast},
	{2, LANG_Neo_Sync},
	{3, LANG_Neo_Unhook},
	{5, LANG_Neo_DVD},
	{7, LANG_Neo_Buffer}
};

static const struct {
	const char *argument;
	int label;
} video_modes[] = {
	{"", LANG_Neo_Original},
	{"fp1", LANG_Neo_Auto_1},
	{"fp2", LANG_Neo_Auto_2},
	{"1080ix1", LANG_Neo_Width_1},
	{"1080ix2", LANG_Neo_Width_2},
	{"1080ix3", LANG_Neo_Width_3}
};

static const int video_compatibility_modes[] = {
	LANG_Off,
	LANG_Neo_Field_1,
	LANG_Neo_Field_2,
	LANG_Neo_Field_3
};

static const struct {
	char *argument;
	int label;
} dev9_modes[] = {
	{NULL, LANG_Neo_Auto},
	{"-dev9=hide", LANG_Neo_Hide},
	{"-dev9=share", LANG_Neo_Share},
	{"-dev9=online", LANG_Neo_Online}
};

enum {
	NEUTRINO_COMPAT_COUNT = sizeof(compatibility_options) / sizeof(compatibility_options[0]),
	NEUTRINO_VIDEO_COUNT = sizeof(video_modes) / sizeof(video_modes[0]),
	NEUTRINO_VIDEO_COMPAT_COUNT = sizeof(video_compatibility_modes) / sizeof(video_compatibility_modes[0]),
	NEUTRINO_DEV9_COUNT = sizeof(dev9_modes) / sizeof(dev9_modes[0]),
	NEUTRINO_VIDEO_MODE = NEUTRINO_COMPAT_COUNT,
	NEUTRINO_VIDEO_COMPATIBILITY,
	NEUTRINO_DEBUG_COLORS,
	NEUTRINO_LOGO,
	NEUTRINO_DEV9,
	NEUTRINO_RUN,
	NEUTRINO_CANCEL
};

int buildNeutrinoOptionArgs(const NEUTRINO_LAUNCH_OPTIONS *options, NEUTRINO_OPTION_ARGS *args)
{
	unsigned int allowed_modes = 0;
	int i, pos, argc = 0;

	if (options == NULL || args == NULL)
		return -1;
	memset(args, 0, sizeof(*args));
	for (i = 0; i < NEUTRINO_COMPAT_COUNT; i++)
		allowed_modes |= 1u << compatibility_options[i].mode;
	if ((options->game_compatibility & ~allowed_modes) ||
	    options->video_mode < 0 || options->video_mode >= NEUTRINO_VIDEO_COUNT ||
	    options->video_compatibility < 0 || options->video_compatibility >= NEUTRINO_VIDEO_COMPAT_COUNT ||
	    options->dev9_mode < 0 || options->dev9_mode >= NEUTRINO_DEV9_COUNT)
		return -1;

	if (options->game_compatibility) {
		strcpy(args->game_arg, "-gc=");
		pos = 4;
		for (i = 0; i < NEUTRINO_COMPAT_COUNT; i++) {
			if (options->game_compatibility & (1u << compatibility_options[i].mode))
				args->game_arg[pos++] = '0' + compatibility_options[i].mode;
		}
		args->game_arg[pos] = '\0';
		args->argv[argc++] = args->game_arg;
	}
	if (options->video_mode || options->video_compatibility) {
		if (options->video_compatibility)
			snprintf(args->video_arg, sizeof(args->video_arg), "-gsm=%s:%d",
			         video_modes[options->video_mode].argument, options->video_compatibility);
		else
			snprintf(args->video_arg, sizeof(args->video_arg), "-gsm=%s", video_modes[options->video_mode].argument);
		args->argv[argc++] = args->video_arg;
	}
	if (options->debug_colors)
		args->argv[argc++] = "-dbc";
	if (options->logo)
		args->argv[argc++] = "-logo";
	if (dev9_modes[options->dev9_mode].argument != NULL)
		args->argv[argc++] = dev9_modes[options->dev9_mode].argument;
	return argc;
}

static int moveNeutrinoSelection(int selection, int direction, int allow_dev9)
{
	selection += direction;
	if (!allow_dev9 && selection == NEUTRINO_DEV9)
		selection += direction;
	if (selection < 0)
		return NEUTRINO_CANCEL;
	return selection > NEUTRINO_CANCEL ? 0 : selection;
}

static void drawNeutrinoHeading(const char *heading, int y)
{
	int width = printXY(heading, 0, 0, 0, FALSE, 0);

	printXY(heading, (SCREEN_WIDTH - width) / 2, y, setting->color[COLOR_TEXT], TRUE, 0);
}

static void drawNeutrinoOption(const char *text, int item, int selection, int x, int y)
{
	u64 color = setting->color[item == selection ? COLOR_SELECT : COLOR_TEXT];

	printXY(text, x, y, color, TRUE, 0);
	if (item == selection)
		drawChar(LEFT_CUR, x - 2 * FONT_WIDTH, y, color);
}

int showNeutrinoLaunchOptions(const char *iso_path, int allow_dev9, NEUTRINO_LAUNCH_OPTIONS *options)
{
	char text[128];
	int selection = 0, event = 1, post_event = 0;
	int width = SCREEN_WIDTH - 2 * SCREEN_MARGIN;
	int height = 17 * FONT_HEIGHT;
	int left = (SCREEN_WIDTH - width) / 2;
	int top = (SCREEN_HEIGHT - height) / 2;
	int x = left + 3 * FONT_WIDTH;
	int y = top + FONT_HEIGHT / 2;
	int i, direction;

	if (iso_path == NULL || iso_path[0] == '\0' || options == NULL)
		return FALSE;
	memset(options, 0, sizeof(*options));
	while (1) {
		waitPadReady(0, 0);
		if (readpad()) {
			if ((new_pad & PAD_TRIANGLE) || (!swapKeys && (new_pad & PAD_CROSS)) ||
			    (swapKeys && (new_pad & PAD_CIRCLE)))
				return FALSE;
			if (new_pad & PAD_UP) {
				selection = moveNeutrinoSelection(selection, -1, allow_dev9);
				event = 1;
			} else if (new_pad & PAD_DOWN) {
				selection = moveNeutrinoSelection(selection, 1, allow_dev9);
				event = 1;
			} else if ((new_pad & (PAD_LEFT | PAD_RIGHT)) ||
			           (new_pad & (swapKeys ? PAD_CROSS : PAD_CIRCLE))) {
				direction = (new_pad & PAD_LEFT) ? -1 : 1;
				if (selection == NEUTRINO_VIDEO_MODE)
					options->video_mode = (options->video_mode + direction + NEUTRINO_VIDEO_COUNT) % NEUTRINO_VIDEO_COUNT;
				else if (selection == NEUTRINO_VIDEO_COMPATIBILITY)
					options->video_compatibility = (options->video_compatibility + direction + NEUTRINO_VIDEO_COMPAT_COUNT) % NEUTRINO_VIDEO_COMPAT_COUNT;
				else if (selection == NEUTRINO_DEV9)
					options->dev9_mode = (options->dev9_mode + direction + NEUTRINO_DEV9_COUNT) % NEUTRINO_DEV9_COUNT;
				else if (!(new_pad & (PAD_LEFT | PAD_RIGHT))) {
					if (selection < NEUTRINO_COMPAT_COUNT)
						options->game_compatibility ^= 1u << compatibility_options[selection].mode;
					else if (selection == NEUTRINO_DEBUG_COLORS)
						options->debug_colors = !options->debug_colors;
					else if (selection == NEUTRINO_LOGO)
						options->logo = !options->logo;
					else
						return selection == NEUTRINO_RUN;
				}
				event = 1;
			}
		}

		if (event || post_event) {
			clrScr(setting->color[COLOR_BACKGR]);
			snprintf(text, sizeof(text), "D-pad: %s  \xFF" "%c: %s  \xFF" "3: %s",
			         LNG(Select), swapKeys ? '1' : '0', LNG(Change), LNG(Cancel));
			setScrTmp(iso_path, text);
			drawNeutrinoHeading(LNG(Neo_Game), y);
			for (i = 0; i < NEUTRINO_COMPAT_COUNT; i++) {
				snprintf(text, sizeof(text), "[%c] %s",
				         (options->game_compatibility & (1u << compatibility_options[i].mode)) ? 'X' : ' ',
				         Lang_String[compatibility_options[i].label].String);
				drawNeutrinoOption(text, i, selection, x, y + (i + 1) * FONT_HEIGHT);
			}
			drawNeutrinoHeading(LNG(Neo_Video_Modes), y + 7 * FONT_HEIGHT);
			snprintf(text, sizeof(text), "%s: < %s >", LNG(Neo_Video), Lang_String[video_modes[options->video_mode].label].String);
			drawNeutrinoOption(text, NEUTRINO_VIDEO_MODE, selection, x, y + 8 * FONT_HEIGHT);
			snprintf(text, sizeof(text), "%s: < %s >", LNG(Neo_Compatibility), Lang_String[video_compatibility_modes[options->video_compatibility]].String);
			drawNeutrinoOption(text, NEUTRINO_VIDEO_COMPATIBILITY, selection, x, y + 9 * FONT_HEIGHT);
			snprintf(text, sizeof(text), "%s: %s", LNG(Neo_Debug), options->debug_colors ? LNG(YES) : LNG(NO));
			drawNeutrinoOption(text, NEUTRINO_DEBUG_COLORS, selection, x, y + 11 * FONT_HEIGHT);
			snprintf(text, sizeof(text), "%s: %s", LNG(Neo_Logo), options->logo ? LNG(YES) : LNG(NO));
			drawNeutrinoOption(text, NEUTRINO_LOGO, selection, x, y + 12 * FONT_HEIGHT);
			if (allow_dev9) {
				snprintf(text, sizeof(text), "DEV9: < %s >", Lang_String[dev9_modes[options->dev9_mode].label].String);
				drawNeutrinoOption(text, NEUTRINO_DEV9, selection, x, y + 13 * FONT_HEIGHT);
			}
			drawNeutrinoOption(LNG(Neo_Run), NEUTRINO_RUN, selection, x, y + 14 * FONT_HEIGHT);
			drawNeutrinoOption(LNG(Cancel), NEUTRINO_CANCEL, selection, x, y + 15 * FONT_HEIGHT);
		}
		drawScr();
		post_event = event;
		event = 0;
	}
}
