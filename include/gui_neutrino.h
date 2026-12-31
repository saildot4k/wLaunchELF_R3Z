#ifndef GUI_NEUTRINO_H
#define GUI_NEUTRINO_H

#define NEUTRINO_OPTION_ARGC_MAX 5

typedef struct
{
	unsigned int game_compatibility;
	int video_mode;
	int video_compatibility;
	int debug_colors;
	int logo;
	int dev9_mode;
} NEUTRINO_LAUNCH_OPTIONS;

typedef struct
{
	char game_arg[sizeof("-gc=02357")];
	char video_arg[sizeof("-gsm=1080ix3:3")];
	char *argv[NEUTRINO_OPTION_ARGC_MAX];
} NEUTRINO_OPTION_ARGS;

int showNeutrinoLaunchOptions(const char *iso_path, int allow_dev9, NEUTRINO_LAUNCH_OPTIONS *options);
int buildNeutrinoOptionArgs(const NEUTRINO_LAUNCH_OPTIONS *options, NEUTRINO_OPTION_ARGS *args);

#endif
