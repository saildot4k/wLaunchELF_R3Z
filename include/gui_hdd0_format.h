#ifndef GUI_HDD0_FORMAT_H
#define GUI_HDD0_FORMAT_H

#include "launchelf.h"

static inline int isHddPartyPath(const char *path)
{
	return path && !strncmp(path, "hdd", 3) && path[3] >= '0' && path[3] <= '9' && path[4] == ':';
}

static inline int isHddBrowserPath(const char *path)
{
	return isHddPartyPath(path) && path[5] == '/';
}

static inline int isHddRootPath(const char *path)
{
	return isHddBrowserPath(path) && path[6] == '\0';
}

static inline int isPartitionListPath(const char *path)
{
	return isHddRootPath(path) || (path && !strcmp(path, "dvr_hdd0:/"));
}

int getHddParty(const char *path, const FILEINFO *file, char *party, char *dir);
int getHddDVRPParty(const char *path, const FILEINFO *file, char *party, char *dir);

#endif
