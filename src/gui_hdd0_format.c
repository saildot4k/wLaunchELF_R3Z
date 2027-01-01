#include "gui_hdd0_format.h"

// Browser paths include a slash before the partition. Mount names omit it.
// The caller supplies MAX_NAME bytes for party and MAX_PATH bytes for dir.
static int splitPartitionPath(const char *path, const FILEINFO *file, char *party, char *dir, int dvr)
{
	char fullpath[MAX_PATH], mount[MAX_NAME];
	const size_t prefix = dvr ? sizeof("dvr_hdd0:") - 1 : sizeof("hdd0:") - 1;
	const char *partition, *suffix;
	size_t length;
	int unit = 0;

	if (!path || (dvr ? strncmp(path, "dvr_hdd0:/", 10) != 0 : !isHddBrowserPath(path)))
		return -EINVAL;
	if (file) {
		int n = snprintf(fullpath, sizeof(fullpath), "%s%s%s", path, file->name,
		                 (file->stats.AttrFile & sceMcFileAttrSubdir) ? "/" : "");
		if (n < 0 || n >= (int)sizeof(fullpath))
			return -ENAMETOOLONG;
		path = fullpath;
	} else if (strlen(path) >= MAX_PATH)
		return -ENAMETOOLONG;

	partition = path + prefix + 1;
	length = strcspn(partition, "/");
	if (length == 0)
		return -EINVAL;
	if (length > MAX_PART_NAME)
		return -ENAMETOOLONG;

	memcpy(mount, path, prefix);
	memcpy(mount + prefix, partition, length);
	mount[prefix + length] = '\0';
	if (dvr) {
		unit = getDVRPPartyMountIndex(mount);
		if (unit < 0)
			return -EINVAL;
	}
	if (party)
		strcpy(party, mount);
	if (dir) {
		suffix = partition + length;
		snprintf(dir, MAX_PATH, "%s%d:%s", dvr ? "dvr_pfs" : "pfs", unit, *suffix ? suffix : "/");
	}
	return 0;
}

int getHddParty(const char *path, const FILEINFO *file, char *party, char *dir)
{
	return splitPartitionPath(path, file, party, dir, 0);
}

int getHddDVRPParty(const char *path, const FILEINFO *file, char *party, char *dir)
{
	return splitPartitionPath(path, file, party, dir, 1);
}
