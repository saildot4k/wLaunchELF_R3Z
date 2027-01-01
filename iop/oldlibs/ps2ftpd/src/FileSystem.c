/*
 * FileSystem.c - FTP server filesystem layer
 *
 * Copyright (C) 2004 Jesper Svennevid
 *
 * Device scan is based on the one from ps2netfs.
 *
 * Licensed under the AFL v2.0. See the file LICENSE included with this
 * distribution for licensing terms.
 *
 */

#include "FileSystem.h"
#include "FtpControl.h"
#include <errno.h>

#ifndef LINUX
#include "irx_imports.h"
#define assert(x)
#else
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#endif

#ifndef LINUX
/* DVRFILE owns two fixed PFS volumes. Never pass FTP paths to its raw disk. */
static const char *const dvr_volumes[] = {"__xcontents", "__xdata"};
enum { ROOT_HDD = 1, ROOT_XFROM = 2, ROOT_DVR = 4 };
static const struct {
	const char *name, *family;
	int unit, required;
} roots[] = {
	{"mc0", "mc", 0, 0},
	{"mc1", "mc", 1, 0},
	{"usb0", "usb", 0, 0},
	{"usb1", "usb", 1, 0},
	{"hdd0", "hdd", 0, ROOT_HDD},
	{"hdd1", "hdd", 1, ROOT_HDD},
	{"ata0", "ata", 0, ROOT_HDD},
	{"ata1", "ata", 1, ROOT_HDD},
	{"xfrom0", "xfrom", 0, ROOT_XFROM},
	{"dvr_hdd0", "dvr_pfs", -1, ROOT_HDD | ROOT_DVR},
};
enum {
	FS_ROOT_COUNT = sizeof(roots) / sizeof(roots[0]),
	DVR_VOLUME_COUNT = sizeof(dvr_volumes) / sizeof(dvr_volumes[0])
};
static int enabled_roots = ROOT_HDD;
static unsigned int probed_roots;

static int rootEnabled(int index)
{
	return (enabled_roots & roots[index].required) == roots[index].required;
}

static unsigned int pfs_mount_generation[FS_PFS_UNITS];
static struct {
	char source[40]; // Include the drive, since both disks may have __common.
	unsigned int references;
} mounts[FS_PFS_UNITS];

void FileSystem_SetHddEnabled(int enabled)
{
	enabled_roots = (enabled_roots & ~ROOT_HDD) | (enabled ? ROOT_HDD : 0);
}

void FileSystem_SetXfromEnabled(int enabled)
{
	enabled_roots = (enabled_roots & ~ROOT_XFROM) | (enabled ? ROOT_XFROM : 0);
}

void FileSystem_SetDvrEnabled(int enabled)
{
	enabled_roots = (enabled_roots & ~ROOT_DVR) | (enabled ? ROOT_DVR : 0);
}

static int createMode(const iop_device_t *device)
{
	return !strcmp(device->name, "pfs") || !strcmp(device->name, "dvr_pfs") ? 0777 : 0;
}

static int probeRoot(iop_device_t *device, int unit)
{
	/* A virtual DVR root is present if either of its volumes is accessible. */
	int first = unit < 0 ? 0 : unit;
	int last = unit < 0 ? DVR_VOLUME_COUNT : unit + 1;
	for (int i = first; i < last; i++) {
		iop_file_t probe;
		memset(&probe, 0, sizeof(probe));
		probe.device = device;
		probe.unit = i;
		probe.mode = O_DIROPEN;
		if (device->ops->dopen(&probe, "/") >= 0) {
			int closed = device->ops->dclose(&probe);
			return closed < 0 ? closed : 1;
		}
	}
	return 0;
}

/* The FTP session starts with a fresh IOP. Card detection and USB driver
 * registration can still be settling when the client first lists "/". */
static int probeDeviceRoot(int index)
{
	const char *family = roots[index].family;
	int removable = !strcmp(family, "mc") || !strcmp(family, "usb");
	int first = !(probed_roots & (1u << index));
	int attempts = removable ? (first ? 3 : 2) : 1;

	probed_roots |= 1u << index;
	for (int i = 0; i < attempts; i++) {
		iop_device_t *device;
		/* Only the initial listing waits. Later refreshes always recheck
		 * the hardware without sleeping for each empty slot. */
		if (i && first)
			DelayThread(50000);
		if (FtpControl_Stopping())
			break;
		device = FileSystem_ScanDevice(family);
		if (device) {
			int result = probeRoot(device, roots[index].unit);
			if (result != 0)
				return result;
		}
	}
	return 0;
}

void FileSystem_ResetMounts(void)
{
	probed_roots = 0;
	memset(mounts, 0, sizeof(mounts));
	memset(pfs_mount_generation, 0, sizeof(pfs_mount_generation));
}

/* This lookup is private to path translation. pfs and legacy USB mass never
 * become public roots, and extended BDM mass is never mistaken for USB. */
static const char *FileSystem_DeviceName(const iop_device_t *device)
{
	if (!device || !device->name || !device->ops || !(device->type & (IOP_DT_FS | IOP_DT_BLOCK)))
		return NULL;
	if (!(device->type & IOP_DT_FS) && strcmp(device->name, "hdd"))
		return NULL;
	if (!strcmp(device->name, "mass") && !(device->type & IOP_DT_FSEXT))
		return "usb";
	if (!strcmp(device->name, "pfs"))
		return "pfs";
	for (int i = 0; i < FS_ROOT_COUNT; i++)
		if (!strcmp(device->name, roots[i].family))
			return roots[i].family;
	return NULL;
}

static int partitionAllowed(iop_device_t *hdd, int unit, const char *name)
{
	iop_file_t file;
	iox_stat_t stat;
	size_t length = strlen(name);
	if (!length || length > 32 || name[0] == ' ' || !strcmp(name, ".") || !strcmp(name, "..") ||
		strchr(name, ':') || strchr(name, ',') || strchr(name, '\\'))
		return 0;
	if (!strncmp(name, "PP.", 3) && length >= 4 && !strcmp(name + length - 4, ".PCB"))
		return 0;
	memset(&file, 0, sizeof(file));
	file.device = hdd;
	file.unit = unit;
	memset(&stat, 0, sizeof(stat));
	return hdd->ops->getstat(&file, name, &stat) >= 0 && stat.mode == 0x0100 && stat.attr == 0;
}

/* Open handles pin mounts. Reuse a partition across clients; never remount a
 * slot while another transfer/directory operation holds a reference. */
static int acquirePartition(FSContext *ctx, const char *partition)
{
	iop_device_t *pfs = FileSystem_ScanDevice("pfs");
	iop_file_t file;
	int slot = -1;
	char source[40];
	if (!pfs || !(pfs->type & IOP_DT_FSEXT) || !pfs->ops->mount || !pfs->ops->umount)
		return -ENODEV;
	strcpy(source, "hdd0:");
	source[3] += ctx->m_kFile.unit;
	strcat(source, partition);
	for (int i = 0; i < FS_PFS_UNITS; i++) {
		if (!strcmp(mounts[i].source, source)) {
			slot = i;
			break;
		}
		if (!mounts[i].references && slot < 0)
			slot = i;
	}
	if (slot < 0)
		return -EBUSY;
	memset(&file, 0, sizeof(file));
	file.device = pfs;
	file.unit = slot;
	if (strcmp(mounts[slot].source, source)) {
		if (mounts[slot].source[0] && pfs->ops->umount(&file, "") < 0)
			return -EBUSY;
		mounts[slot].source[0] = '\0';
		if (pfs->ops->mount(&file, "", source, 0, NULL, 0) < 0)
			return -EIO;
		strcpy(mounts[slot].source, source);
		pfs_mount_generation[slot]++;
	}
	mounts[slot].references++;
	ctx->m_iMount = slot;
	ctx->m_kFile.device = pfs;
	ctx->m_kFile.unit = slot;
	return 0;
}
void FileSystem_UnmountAll(void)
{
	iop_device_t *pfs = FileSystem_ScanDevice("pfs");
	if (!pfs)
		return;
	for (int i = 0; i < FS_PFS_UNITS; i++)
		if (mounts[i].source[0] && !mounts[i].references) {
			iop_file_t file;
			memset(&file, 0, sizeof(file));
			file.device = pfs;
			file.unit = i;
			int result = pfs->ops->umount(&file, "");
			if (result >= 0) {
				mounts[i].source[0] = '\0';
				pfs_mount_generation[i]++;
			} else
				FtpControl_Error(result);
		}
}
#endif

// buffer used for concating filenames internally
static char buffer[FS_PATH_MAX];

#ifndef LINUX
// HDD roots are directory listings only. All file operations below a
// partition must have acquired a private PFS mount for that drive.
static int isFilePath(const FSContext *ctx)
{
	if (ctx->m_eType != FS_IODEVICE || ctx->m_iRoot || !ctx->m_kFile.device)
		return 0;
	const char *name = ctx->m_kFile.device->name;
	return strcmp(name, "hdd") && (strcmp(name, "pfs") || ctx->m_iMount >= 0);
}
#endif

void FileSystem_Create(FSContext *pContext)
{
	strcpy(pContext->m_Path, "/");

#ifndef LINUX
	pContext->m_eType = FS_INVALID;
	pContext->m_iMount = -1;
	pContext->m_iRoot = 1;
	memset(&(pContext->m_kFile), 0, sizeof(pContext->m_kFile));
	pContext->m_iOpen = 0;
#else
	pContext->m_iFile = -1;
	pContext->m_pDir = NULL;
#endif
}

void FileSystem_Destroy(FSContext *pContext)
{
	FileSystem_Close(pContext);
}

int FileSystem_OpenFile(FSContext *pContext, const char *pFile, FileMode eMode, s64 iContinue)
{
	int flags;
#ifndef LINUX
	int result;
#endif
	FileSystem_Close(pContext);
	if (FileSystem_BuildPath(buffer, pContext->m_Path, pFile) < 0)
		return -ENAMETOOLONG;
	if (eMode != FM_READ && eMode != FM_WRITE)
		return -EINVAL;
	flags = eMode == FM_READ ? O_RDONLY : O_WRONLY | O_CREAT | O_TRUNC;
	/* APPE creates without truncating; REST must open the existing file. */
	if (iContinue && eMode == FM_WRITE)
		flags = O_WRONLY | (iContinue < 0 ? O_CREAT : 0);
#ifdef LINUX
	char host[FS_PATH_MAX + 1];
	snprintf(host, sizeof(host), ".%s", buffer);
	pContext->m_iFile = open(host, flags, S_IRWXU | S_IRGRP);
	if (pContext->m_iFile < 0)
		return -errno;
	if (iContinue &&
		lseek(pContext->m_iFile, iContinue < 0 ? 0 : iContinue, iContinue < 0 ? SEEK_END : SEEK_SET) < 0) {
		FileSystem_Close(pContext);
		return -EIO;
	}
	return 0;
#else
	pFile = FileSystem_ClassifyPath(pContext, buffer);
	if (!pFile || !isFilePath(pContext)) {
		FileSystem_Close(pContext);
		return -ENODEV;
	}
	pContext->m_kFile.mode = flags;
	result = pContext->m_kFile.device->ops->open(&pContext->m_kFile, pFile, flags,
												 createMode(pContext->m_kFile.device));
	if (result < 0) {
		FileSystem_Close(pContext);
		return result;
	}
	pContext->m_iOpen = 1;
	if (iContinue) {
		s64 position;
		int whence = iContinue < 0 ? SEEK_END : SEEK_SET;
		s64 offset = iContinue < 0 ? 0 : iContinue;
		iop_device_t *device = pContext->m_kFile.device;
		if ((device->type & IOP_DT_FSEXT) && device->ops->lseek64)
			position = device->ops->lseek64(&pContext->m_kFile, offset, whence);
		else if (offset <= 0x7fffffff)
			position = device->ops->lseek(&pContext->m_kFile, (int)offset, whence);
		else
			position = -EOVERFLOW;
		if (position < 0 || (iContinue > 0 && position != iContinue)) {
			FileSystem_Close(pContext);
			return position < 0 ? (int)position : -EIO;
		}
	}
	return 0;
#endif
}

int FileSystem_OpenDir(FSContext *pContext, const char *pDir)
{
	FileSystem_Close(pContext);
	if (FileSystem_BuildPath(buffer, pContext->m_Path, pDir) < 0)
		return -ENAMETOOLONG;

#ifdef LINUX

	if (strlen(buffer) + 2 > sizeof(pContext->m_List))
		return -ENAMETOOLONG;
	strcpy(pContext->m_List, ".");
	strcat(pContext->m_List, buffer);

	// unsafe, sure
	pContext->m_pDir = opendir(pContext->m_List);
	return pContext->m_pDir ? 0 : -1;

#else

	if (NULL == (pDir = FileSystem_ClassifyPath(pContext, buffer)))
		return -1;

	switch (pContext->m_eType) {
	// directory listing from I/O device
	case FS_IODEVICE: {
		if (!pContext->m_kFile.device)
			break;

		// attempt to open device directory

		pContext->m_kFile.mode = O_DIROPEN;
		if (pContext->m_kFile.device->ops->dopen(&(pContext->m_kFile), pDir) >= 0) {
			pContext->m_iOpen = 1;
			return 0;
		}
	} break;

	// flat device-root listing
	case FS_DVRLIST:
	case FS_DEVLIST: {
		pContext->m_kFile.unit = 0; // virtual enumeration cursor
		return 0;
	} break;
	default:
		break;
	}

	FileSystem_Close(pContext);
	return -1;
#endif
}

int FileSystem_ReadFile(FSContext *pContext, char *pBuffer, int iSize)
{
#ifdef LINUX
	if (pContext->m_iFile < 0)
		return -1;

	return read(pContext->m_iFile, pBuffer, iSize);
#else

	switch (pContext->m_eType) {
	case FS_IODEVICE: {
		if (!pContext->m_kFile.device || !(pContext->m_kFile.mode & O_RDONLY))
			break;

		// read data from I/O device

		{
			int iRead = pContext->m_kFile.device->ops->read(&(pContext->m_kFile), pBuffer, iSize);

			return iRead;
		}
	} break;

	default:
		break;
	}

	return -1;
#endif
}

int FileSystem_WriteFile(FSContext *pContext, const char *pBuffer, int iSize)
{
#ifdef LINUX
	if (pContext->m_iFile < 0)
		return -1;

	return write(pContext->m_iFile, pBuffer, iSize);
#else

	switch (pContext->m_eType) {
	case FS_IODEVICE: {
		if (!isFilePath(pContext) || !pContext->m_iOpen || !(pContext->m_kFile.mode & O_WRONLY))
			break;

		// write data to device

		return pContext->m_kFile.device->ops->write(&(pContext->m_kFile), (char *)pBuffer, iSize);
	} break;

	default:
		break;
	}

	return -1;
#endif
}

int FileSystem_ReadDir(FSContext *pContext, FSFileInfo *pInfo)
{
#ifdef LINUX
	struct dirent *ent;
	struct stat stat;
	struct tm *time;
	char path[FS_PATH_MAX];
	if (!pContext->m_pDir)
		return -EBADF;
	do {
		errno = 0;
		ent = readdir(pContext->m_pDir);
		if (!ent)
			return errno ? -errno : 0;
	} while (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."));
	if (snprintf(path, sizeof(path), "%s/%s", pContext->m_List, ent->d_name) >= (int)sizeof(path))
		return -ENAMETOOLONG;
	if (lstat(path, &stat) < 0)
		return -errno;
	memset(pInfo, 0, sizeof(*pInfo));
	strncpy(pInfo->m_Name, ent->d_name, sizeof(pInfo->m_Name) - 1);
	pInfo->m_eType = S_ISDIR(stat.st_mode) ? FT_DIRECTORY : S_ISLNK(stat.st_mode) ? FT_LINK : FT_FILE;
	pInfo->m_iSize = stat.st_size;
	pInfo->m_iProtection = stat.st_mode & 0777;
	time = localtime(&stat.st_mtime);
	pInfo->m_TS.m_iYear = time->tm_year + 1900;
	pInfo->m_TS.m_iMonth = time->tm_mon + 1;
	pInfo->m_TS.m_iDay = time->tm_mday;
	pInfo->m_TS.m_iHour = time->tm_hour;
	pInfo->m_TS.m_iMinute = time->tm_min;
	return 1;
#else
	ps2time time;
	iop_device_t *device = pContext->m_kFile.device;
	getPs2Time(&time);
	memset(pInfo, 0, sizeof(*pInfo));
	pInfo->m_TS.m_iYear = time.year;
	pInfo->m_TS.m_iMonth = time.month;
	pInfo->m_TS.m_iDay = time.day;
	pInfo->m_TS.m_iHour = time.hour;
	pInfo->m_TS.m_iMinute = time.min;
	pInfo->m_TS.m_iSecond = time.sec;
	if (pContext->m_eType == FS_DEVLIST || pContext->m_eType == FS_DVRLIST) {
		int dvr = pContext->m_eType == FS_DVRLIST;
		pInfo->m_iProtection = 0777;
		pInfo->m_eType = FT_DIRECTORY;
		while (pContext->m_kFile.unit < (dvr ? DVR_VOLUME_COUNT : FS_ROOT_COUNT)) {
			int index = pContext->m_kFile.unit++;
			int result;
			if (!dvr && !rootEnabled(index))
				continue;
			result = dvr ? probeRoot(device, index) : probeDeviceRoot(index);
			if (result < 0)
				return result;
			if (!result)
				continue;
			strcpy(pInfo->m_Name, dvr ? dvr_volumes[index] : roots[index].name);
			return 1;
		}
		return 0;
	}
	if (pContext->m_eType != FS_IODEVICE || !device || !pContext->m_iOpen ||
		!(pContext->m_kFile.mode & O_DIROPEN))
		return -EBADF;
	for (;;) {
		iox_stat_t stat;
		char name[256];
		int result, legacy = !(device->type & IOP_DT_FSEXT);
		memset(&stat, 0, sizeof(stat));
		if (legacy) {
			io_dirent_t entry;
			memset(&entry, 0, sizeof(entry));
			result = device->ops->dread(&pContext->m_kFile, (iox_dirent_t *)&entry);
			entry.name[sizeof(entry.name) - 1] = '\0';
			strcpy(name, entry.name);
			stat.mode = entry.stat.mode;
			stat.size = entry.stat.size;
			stat.hisize = entry.stat.hisize;
			memcpy(stat.mtime, entry.stat.mtime, sizeof(stat.mtime));
		} else {
			iox_dirent_t entry;
			memset(&entry, 0, sizeof(entry));
			result = device->ops->dread(&pContext->m_kFile, &entry);
			entry.name[sizeof(entry.name) - 1] = '\0';
			strcpy(name, entry.name);
			stat = entry.stat;
		}
		if (result <= 0)
			return result;
		if (!name[0] || !strcmp(name, ".") || !strcmp(name, ".."))
			continue;
		if (!strcmp(device->name, "hdd") &&
			(stat.attr || stat.mode != 0x0100 ||
			 (!strncmp(name, "PP.", 3) && strlen(name) >= 4 && !strcmp(name + strlen(name) - 4, ".PCB"))))
			continue;
		strcpy(pInfo->m_Name, name);
		pInfo->m_eType = (legacy ? FIO_SO_ISDIR(stat.mode) || stat.mode == 0x002f
								 : FIO_S_ISDIR(stat.mode) || stat.mode == 0x0100)
							 ? FT_DIRECTORY
						 : (legacy ? FIO_SO_ISLNK(stat.mode) : FIO_S_ISLNK(stat.mode)) ? FT_LINK
																					   : FT_FILE;
		pInfo->m_iSize = pInfo->m_eType == FT_DIRECTORY ? 0 : ((u64)stat.hisize << 32) | (u32)stat.size;
		if (stat.mtime[6] || stat.mtime[7]) {
			pInfo->m_TS.m_iYear = (stat.mtime[7] << 8) | stat.mtime[6];
			pInfo->m_TS.m_iMonth = stat.mtime[5];
			pInfo->m_TS.m_iDay = stat.mtime[4];
			pInfo->m_TS.m_iHour = stat.mtime[3];
			pInfo->m_TS.m_iMinute = stat.mtime[2];
			pInfo->m_TS.m_iSecond = stat.mtime[1];
		}
		pInfo->m_iDaysBetween = getDaysBetween(pInfo->m_TS.m_iMonth, pInfo->m_TS.m_iDay, pInfo->m_TS.m_iYear,
											   time.month, time.day, time.year);
		if (legacy) {
			int permissions = stat.mode & 7;
			pInfo->m_iProtection = permissions | (permissions << 3) | (permissions << 6);
			if (stat.mode == 0x0010 || stat.mode == 0x0020)
				pInfo->m_iProtection = 0777;
		} else
			pInfo->m_iProtection = stat.mode & 0777;
		return 1;
	}
#endif
}

int FileSystem_DeleteFile(FSContext *pContext, const char *pFile)
{
	if (FileSystem_BuildPath(buffer, pContext->m_Path, pFile) < 0)
		return -ENAMETOOLONG;
#ifdef LINUX
	return -1;
#else
	int result = -EACCES;
	pFile = FileSystem_ClassifyPath(pContext, buffer);
	if (pFile && isFilePath(pContext))
		result = pContext->m_kFile.device->ops->remove(&pContext->m_kFile, pFile);
	FileSystem_Close(pContext);
	return result;
#endif
}

int FileSystem_CreateDir(FSContext *pContext, const char *pDir)
{
	if (FileSystem_BuildPath(buffer, pContext->m_Path, pDir) < 0)
		return -ENAMETOOLONG;
#ifdef LINUX
	return -1;
#else
	int result = -EACCES;
	pDir = FileSystem_ClassifyPath(pContext, buffer);
	if (pDir && isFilePath(pContext))
		result = pContext->m_kFile.device->ops->mkdir(
			&pContext->m_kFile, pDir, createMode(pContext->m_kFile.device));
	FileSystem_Close(pContext);
	return result;
#endif
}

int FileSystem_DeleteDir(FSContext *pContext, const char *pDir)
{
	if (FileSystem_BuildPath(buffer, pContext->m_Path, pDir) < 0)
		return -ENAMETOOLONG;
#ifdef LINUX
	return -1;
#else
	int result = -EACCES;
	pDir = FileSystem_ClassifyPath(pContext, buffer);
	if (pDir && isFilePath(pContext))
		result = pContext->m_kFile.device->ops->rmdir(&pContext->m_kFile, pDir);
	FileSystem_Close(pContext);
	return result;
#endif
}

int FileSystem_PrepareRename(FSContext *pContext, const char *name, FSRename *rename)
{
	int result;
	memset(rename, 0, sizeof(*rename));
	result = FileSystem_BuildPath(rename->path, pContext->m_Path, name);
	if (result < 0)
		return result;
	result = FileSystem_OpenFile(pContext, rename->path, FM_READ, 0);
	if (result < 0)
		result = FileSystem_OpenDir(pContext, rename->path);
#ifndef LINUX
	if (result >= 0 &&
		(!isFilePath(pContext) ||
		 !(pContext->m_kFile.device->type & IOP_DT_FSEXT) || !pContext->m_kFile.device->ops->rename))
		result = -ENOSYS;
	if (result >= 0) {
		rename->device = pContext->m_kFile.device;
		rename->unit = pContext->m_kFile.unit;
		if (!strcmp(rename->device->name, "pfs") && rename->unit < FS_PFS_UNITS)
			rename->mount_generation = pfs_mount_generation[rename->unit];
	}
#endif
	FileSystem_Close(pContext);
	if (result < 0)
		rename->path[0] = '\0';
	return result;
}

static int renamePath(FSContext *pContext, const FSRename *rename, const char *newName)
{
	char destination[FS_PATH_MAX];
	int result = FileSystem_BuildPath(destination, pContext->m_Path, newName);
	if (result < 0 || !rename->path[0])
		return result < 0 ? result : -EINVAL;
#ifdef LINUX
	char source[FS_PATH_MAX];
	if (FileSystem_BuildPath(source, "/", rename->path) < 0)
		return -ENAMETOOLONG;
	char old_host[FS_PATH_MAX + 1], new_host[FS_PATH_MAX + 1];
	snprintf(old_host, sizeof(old_host), ".%s", source);
	snprintf(new_host, sizeof(new_host), ".%s", destination);
	return renameat(AT_FDCWD, old_host, AT_FDCWD, new_host) < 0 ? -errno : 0;
#else
	char source[FS_PATH_MAX];
	const char *relative;
	if (!rename->device)
		return -EINVAL;
	if (!strcmp(rename->device->name, "pfs") && rename->unit < FS_PFS_UNITS &&
		rename->mount_generation != pfs_mount_generation[rename->unit])
		return -EXDEV;
	relative = FileSystem_ClassifyPath(pContext, rename->path);
	if (!relative || !isFilePath(pContext) || pContext->m_kFile.device != rename->device ||
		pContext->m_kFile.unit != rename->unit)
		return -EXDEV;
	strcpy(source, relative);
	relative = FileSystem_ClassifyPath(pContext, destination);
	if (!relative || !isFilePath(pContext))
		return -ENODEV;
	// Resolving the destination may have reused the source's PFS slot.
	if (pContext->m_iMount >= 0 && rename->mount_generation != pfs_mount_generation[pContext->m_iMount])
		return -EXDEV;
	if (pContext->m_kFile.device != rename->device || pContext->m_kFile.unit != rename->unit)
		return -EXDEV;
	if (!strcmp(source, "/") || !strcmp(relative, "/"))
		return -EINVAL;
	if (!(rename->device->type & IOP_DT_FSEXT) || !rename->device->ops->rename)
		return -ENOSYS;
	return rename->device->ops->rename(&pContext->m_kFile, source, relative);
#endif
}

int FileSystem_Rename(FSContext *context, const FSRename *source, const char *destination)
{
	int result = renamePath(context, source, destination);
	FileSystem_Close(context);
	return result;
}

int FileSystem_Close(FSContext *pContext)
{
	int result = 0;
#ifdef LINUX
	if (pContext->m_iFile >= 0) {
		if (close(pContext->m_iFile) < 0)
			result = -errno;
		pContext->m_iFile = -1;
	}
	if (pContext->m_pDir) {
		if (closedir(pContext->m_pDir) < 0)
			result = -errno;
		pContext->m_pDir = NULL;
	}
#else
	if (pContext->m_eType == FS_IODEVICE && pContext->m_kFile.device && pContext->m_iOpen) {
		if (pContext->m_kFile.mode & O_DIROPEN)
			result = pContext->m_kFile.device->ops->dclose(&pContext->m_kFile);
		else
			result = pContext->m_kFile.device->ops->close(&pContext->m_kFile);
	}
	if (pContext->m_iMount >= 0) {
		mounts[pContext->m_iMount].references--;
		pContext->m_iMount = -1;
	}
	pContext->m_iRoot = 1;
	pContext->m_eType = FS_INVALID;
	memset(&pContext->m_kFile, 0, sizeof(pContext->m_kFile));
	pContext->m_iOpen = 0;
#endif
	if (result < 0)
		FtpControl_Error(result);
	return result < 0 ? result : 0;
}

int FileSystem_BuildPath(char *pResult, const char *pOriginal, const char *pAdd)
{
	char combined[FS_PATH_MAX];
	const char *cursor;
	size_t used = 1;
	int count;
	if (!pAdd || !pOriginal)
		return -EINVAL;
	if (pAdd[0] == '/') {
		count = strlen(pAdd);
		if (count >= (int)sizeof(combined))
			return -ENAMETOOLONG;
		memcpy(combined, pAdd, count + 1);
	} else {
		size_t original = strlen(pOriginal), added = strlen(pAdd);
		if (original + added + 2 > sizeof(combined))
			return -ENAMETOOLONG;
		memcpy(combined, pOriginal, original);
		combined[original] = '/';
		memcpy(combined + original + 1, pAdd, added + 1);
	}
	pResult[0] = '/';
	pResult[1] = '\0';
	cursor = combined;
	while (*cursor) {
		const char *component;
		size_t length;
		while (*cursor == '/')
			cursor++;
		component = cursor;
		while (*cursor && *cursor != '/')
			cursor++;
		length = cursor - component;
		if (!length || (length == 1 && component[0] == '.'))
			continue;
		if (length == 2 && component[0] == '.' && component[1] == '.') {
			while (used > 1 && pResult[used - 1] != '/')
				used--;
			if (used > 1)
				used--;
			pResult[used] = '\0';
			continue;
		}
		if (used + (used > 1) + length >= FS_PATH_MAX)
			return -ENAMETOOLONG;
		if (used > 1)
			pResult[used++] = '/';
		memcpy(pResult + used, component, length);
		used += length;
		pResult[used] = '\0';
	}

	return 0;
}

int FileSystem_ChangeDir(FSContext *pContext, const char *pPath)
{
	FSContext candidate;
	char path[FS_PATH_MAX];
	int result;
	FileSystem_Create(&candidate);
	result = FileSystem_BuildPath(path, pContext->m_Path, pPath);
	if (result < 0)
		return result;

	result = FileSystem_OpenDir(&candidate, path);
	FileSystem_Close(&candidate);
	if (result < 0)
		return result;
	if (strlen(path) + 2 > sizeof(pContext->m_Path))
		return -ENAMETOOLONG;
	FileSystem_Close(pContext);
	strcpy(pContext->m_Path, path);
	if (strcmp(path, "/"))
		strcat(pContext->m_Path, "/");
	return 0;
}

s64 FileSystem_GetFileSize(FSContext *pContext, const char *pFile)
{
	FileSystem_Close(pContext);
	if (FileSystem_BuildPath(buffer, pContext->m_Path, pFile) < 0)
		return -ENAMETOOLONG;
#ifdef LINUX
	struct stat info;
	char host[FS_PATH_MAX + 1];
	snprintf(host, sizeof(host), ".%s", buffer);
	if (stat(host, &info) < 0 || !S_ISREG(info.st_mode))
		return -ENOENT;
	return info.st_size;
#else
	iox_stat_t stat;
	s64 size = -ENOENT;
	pFile = FileSystem_ClassifyPath(pContext, buffer);
	memset(&stat, 0, sizeof(stat));
	if (pFile && isFilePath(pContext)) {
		int result = pContext->m_kFile.device->ops->getstat(&pContext->m_kFile, pFile, &stat);
		int legacy = !(pContext->m_kFile.device->type & IOP_DT_FSEXT);
		if (result >= 0 && (legacy ? FIO_SO_ISREG(stat.mode) : FIO_S_ISREG(stat.mode)))
			size = ((u64)stat.hisize << 32) | (u32)stat.size;
	}
	FileSystem_Close(pContext);
	return size;
#endif
}

#ifndef LINUX
const char *FileSystem_ClassifyPath(FSContext *pContext, const char *pPath)
{
	char path[FS_PATH_MAX];
	const char *cursor, *end;
	size_t length;
	int root = -1;
	FileSystem_Close(pContext);
	if (!pPath || pPath[0] != '/' || FileSystem_BuildPath(path, "/", pPath) < 0)
		return NULL;
	if (!strcmp(path, "/")) {
		pContext->m_eType = FS_DEVLIST;
		return "/";
	}
	cursor = path + 1;
	end = strchr(cursor, '/');
	length = end ? (size_t)(end - cursor) : strlen(cursor);
	for (int i = 0; i < FS_ROOT_COUNT; i++)
		if (strlen(roots[i].name) == length && !strncmp(cursor, roots[i].name, length)) {
			root = i;
			break;
		}
	if (root < 0 || !rootEnabled(root))
		return NULL;
	pContext->m_kFile.device = FileSystem_ScanDevice(roots[root].family);
	if (!pContext->m_kFile.device)
		return NULL;
	pContext->m_kFile.unit = roots[root].unit;
	pContext->m_eType = FS_IODEVICE;
	cursor = end ? end : "";
	if (roots[root].required & ROOT_DVR) {
		const char *leaf;
		int unit;
		if (!*cursor) {
			if (probeRoot(pContext->m_kFile.device, -1) <= 0)
				return NULL;
			pContext->m_eType = FS_DVRLIST;
			return "/";
		}
		leaf = strchr(cursor + 1, '/');
		length = leaf ? (size_t)(leaf - cursor - 1) : strlen(cursor + 1);
		for (unit = 0; unit < DVR_VOLUME_COUNT; unit++)
			if (strlen(dvr_volumes[unit]) == length && !strncmp(cursor + 1, dvr_volumes[unit], length))
				break;
		if (unit == DVR_VOLUME_COUNT)
			return NULL;
		pContext->m_kFile.unit = unit;
		strcpy(buffer, leaf ? leaf : "/");
	} else if (!strcmp(roots[root].family, "hdd") && *cursor && cursor[1]) {
		char partition[33];
		const char *leaf = strchr(cursor + 1, '/');
		length = leaf ? (size_t)(leaf - cursor - 1) : strlen(cursor + 1);
		if (length > 32)
			return NULL;
		memcpy(partition, cursor + 1, length);
		partition[length] = '\0';
		if (!partitionAllowed(pContext->m_kFile.device, roots[root].unit, partition) ||
			acquirePartition(pContext, partition) < 0)
			return NULL;
		strcpy(buffer, leaf ? leaf : "/");
	} else
		strcpy(buffer, *cursor ? cursor : "/");
	pContext->m_iRoot = !strcmp(buffer, "/");
	return buffer;
}

iop_device_t *FileSystem_ScanDevice(const char *name)
{
	iop_device_t **devices = iomanX_GetDeviceList();
	iop_device_t *legacy_usb = NULL;
	int index;
	if (!devices)
		return NULL;
	for (index = 0; index < FS_IOMANX_DEVICES; index++) {
		const char *visible = FileSystem_DeviceName(devices[index]);
		if (!visible || strcmp(visible, name))
			continue;
		if (!strcmp(devices[index]->name, name))
			return devices[index];
		legacy_usb = devices[index];
	}
	return legacy_usb;
}

int getPs2Time(ps2time *tm)
{
	sceCdCLOCK cdtime;
	s32 tmp;
	// used if can not get time...
	ps2time timeBuf = {0, 0, 0, 0, 1, 1, 1970};

	if (sceCdReadClock(&cdtime) != 0 && cdtime.stat == 0) {
		tmp = cdtime.second >> 4;
		timeBuf.sec = (int)(((tmp << 2) + tmp) << 1) + (cdtime.second & 0x0F);
		tmp = cdtime.minute >> 4;
		timeBuf.min = (((tmp << 2) + tmp) << 1) + (cdtime.minute & 0x0F);
		tmp = cdtime.hour >> 4;
		timeBuf.hour = (((tmp << 2) + tmp) << 1) + (cdtime.hour & 0x0F);
		tmp = cdtime.day >> 4;
		timeBuf.day = (((tmp << 2) + tmp) << 1) + (cdtime.day & 0x0F);
		tmp = (cdtime.month >> 4) & 0x7F;
		timeBuf.month = (((tmp << 2) + tmp) << 1) + (cdtime.month & 0x0F);
		tmp = cdtime.year >> 4;
		timeBuf.year = (((tmp << 2) + tmp) << 1) + (cdtime.year & 0xF) + 2000;
	}
	memcpy(tm, &timeBuf, sizeof(ps2time));
	return 0;
}

int getDaysBetween(int month1, int day1, int year1, int month2, int day2, int year2)
{
	int num_days = 0;
	int reverse;
	int i;

	if ((reverse = year1 > year2) ||
		((year1 == year2) && ((month1 > month2) || ((month1 == month2) && (day1 > day2))))) {
		i = year1;
		year1 = year2;
		year2 = i;
		i = month1;
		month1 = month2;
		month2 = i;
		i = day1;
		day1 = day2;
		day2 = i;
	}

	// do a gross total of the span of years, then adjust
	for (i = year1; i <= year2; i++)
		num_days += (365 + ((i) % 4 == 0 && ((i) % 100 != 0 || (i) % 400 == 0)));

	// adjust first year
	for (i = 1; i < month1; i++)
		num_days -= ((i) == 2 ? 28 + ((year1) % 4 == 0 && ((year1) % 100 != 0 || (year1) % 400 == 0))
							  : 30 + ((i) + ((i) >= 8)) % 2);

	// adjust last year
	for (i = month2; i <= 12; i++)
		num_days -= ((i) == 2 ? 28 + ((year2) % 4 == 0 && ((year2) % 100 != 0 || (year2) % 400 == 0))
							  : 30 + ((i) + ((i) >= 8)) % 2);

	num_days += day2 - day1;

	return (reverse ? -num_days : num_days);
}

#endif
