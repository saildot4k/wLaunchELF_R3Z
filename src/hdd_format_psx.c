/* DESR repartitioning adapted from pcm720's psxrepart (AFL-3.0).
 * R3LaunchELF validates the APA layout before changing the boundary and
 * snapshots partition names so deletion cannot invalidate a directory cursor. */
#include "launchelf.h"
#include "init.h"
#include "hdd_format_psx.h"
#include "hdd_format.h"

#if defined(DVRP) && !defined(NO_IOP_RESET)
#define DVRMISC_GET_MAX_LBA 0x5691
#define PSX_SECTORS_PER_GB 1953125u /* XMB uses decimal GB */
#define PSX_MIN_SECTORS 0x400000u   /* 2 GiB on each side */
#define PSX_LBA28_MAX 0x0fffffffu

static int readCapacity(PsxFormatLimits *limits)
{
    uint16_t device = 0, reply[5] = {0};
    uint32_t sectors = PSX_LBA28_MAX;
    if (!console_is_PSX) return -ENODEV;
    int rc = fileXioDevctl("dvr_misc:", DVRMISC_GET_MAX_LBA, &device, sizeof(device), reply, sizeof(reply));
    limits->lba48 = rc == 0;
    if (limits->lba48) {
        sectors = reply[0] | ((uint32_t)reply[1] << 16);
        if (reply[2] || reply[3]) return -EOVERFLOW;
    }
    if (sectors < 2 * PSX_MIN_SECTORS) return -ENOSPC;
    limits->max_sectors = sectors - PSX_MIN_SECTORS;
    limits->max_gb = limits->max_sectors / PSX_SECTORS_PER_GB;
    return 0;
}

uint32_t psxFormatTarget(const PsxFormatLimits *limits, int gb)
{
    if (gb < 2 || gb > limits->max_gb) return 0;
    if (gb == limits->max_gb) return limits->max_sectors;
    return gb == 2 ? PSX_MIN_SECTORS : gb * PSX_SECTORS_PER_GB;
}

typedef char PartitionName[APA_IDMAX + 1];
static const char *const defaults[] = {"__mbr", "__net", "__system", "__sysconf", "__common"};
#define DEFAULT_COUNT (sizeof(defaults) / sizeof(defaults[0]))

/* List only user partitions following __common. A readable but
 * incompatible layout can be rebuilt only by explicit choice. A failed
 * directory read must never turn into an invitation to erase the disk. */
static int inspectDisk(PsxFormatLimits *limits, PartitionName *remove)
{
    int rc = readCapacity(limits);
    if (rc < 0) return rc;
    int status = fileXioDevctl("hdd0:", HDIOC_STATUS, NULL, 0, NULL, 0);
    if (status < 0) return status;
    limits->min_keep_gb = 2;
    limits->remove_count = 0;
    if (status == 1) {
        limits->layout = PSX_LAYOUT_UNFORMATTED;
        return 0;
    }
    if (status != 0) return -ENODEV; /* locked or absent */

    iox_dirent_t entry;
    unsigned found[DEFAULT_COUNT] = {0};
    int common = 0, compatible = 1, count = 0;
    uint64_t previous_end = 0;
    uint64_t end = 0;
    int fd = fileXioDopen("hdd0:");
    if (fd < 0) return fd;
    while ((rc = fileXioDread(fd, &entry)) > 0) {
        uint64_t last = (uint64_t)entry.stat.private_5 + entry.stat.size;
        if (!entry.stat.size || entry.stat.private_5 < previous_end || last > UINT32_MAX) {
            rc = -EIO;
            break;
        }
        previous_end = last;
        if (entry.stat.mode == APA_TYPE_FREE) continue;
        /* The APA driver reports subpartitions under their main partition's
         * name. Include every system extent in the minimum PS2 area size. */
        int reserved = !strncmp(entry.name, "__", 2);
        if (entry.stat.attr & APA_FLAG_SUB) {
            // A retained partition can have a subpartition beyond __common.
            int deleted = 0;
            for (int i = 0; i < count; i++)
                if (!strcmp(remove[i], entry.name)) { deleted = 1; break; }
            if (!deleted && last > end) end = last;
            continue;
        }
        if ((!common || reserved) && last > end) end = last;
        if (reserved) {
            for (unsigned i = 0; i < DEFAULT_COUNT; i++) {
                if (strcmp(entry.name, defaults[i])) continue;
                if (++found[i] != 1 || entry.stat.mode != (i ? APA_TYPE_PFS : APA_TYPE_MBR) ||
                    (!i && entry.stat.private_5 != 0)) compatible = 0;
            }
            if (!strcmp(entry.name, "__common")) common = 1;
            continue;
        }
        if (common) {
            /* The OSD driver parses commas as passwords. */
            if (!entry.name[0] || entry.name[0] == ' ' || strchr(entry.name, ',') ||
                strlen(entry.name) > APA_IDMAX ||
                count == MAX_PARTITIONS) {
                compatible = 0;
                continue;
            }
            strcpy(remove[count], entry.name);
            count++;
        }
    }
    int close_rc = fileXioDclose(fd);
    if (rc < 0) return rc;
    if (close_rc < 0) return close_rc;
    limits->layout = PSX_LAYOUT_REBUILD_ONLY;
    for (unsigned i = 0; i < DEFAULT_COUNT; i++)
        if (found[i] != 1) compatible = 0;
    if (compatible && end <= limits->max_sectors) {
        limits->layout = PSX_LAYOUT_PRESERVABLE;
        while (psxFormatTarget(limits, limits->min_keep_gb) < end)
            limits->min_keep_gb++;
    }
    limits->remove_count = count;
    return count;
}

int psxFormatProbe(PsxFormatLimits *limits)
{
    PartitionName *remove = malloc(MAX_PARTITIONS * sizeof(*remove));
    if (!remove) return -ENOMEM;
    int rc = inspectDisk(limits, remove);
    free(remove);
    return rc < 0 ? rc : 0;
}

static int needsBootFlag(int unformatted)
{
    char version[4];
    int rc = unformatted ? -ENOENT : fileXioMount("pfs0:", "hdd0:__system", FIO_MT_RDONLY);
    int fd = rc < 0 ? rc : fileXioOpen("pfs0:/version.txt", FIO_O_RDONLY);
    if (fd >= 0) {
        rc = fileXioRead(fd, version, sizeof(version));
        fileXioClose(fd);
        if (fileXioUmount("pfs0:") < 0) return -EBUSY;
    } else {
        if (rc >= 0 && fileXioUmount("pfs0:") < 0) return -EBUSY;
        fd = fileXioOpen("rom0:ROMVER", FIO_O_RDONLY);
        if (fd < 0) return fd;
        rc = fileXioRead(fd, version, sizeof(version));
        fileXioClose(fd);
    }
    if (rc != sizeof(version)) return -EIO;
    return !memcmp(version, "0210", 4) || !memcmp(version, "2.", 2);
}

static int writeBootFlag(void)
{
    /* psxrepart's 512-byte XMB 2.x request to repopulate DVR system files. */
    static const unsigned char flag[512] =
        "\x4f\xdb\x6b\xbb\xe7\x59\x78\x09\x2e\xf3\xdf\xec\xe5\xe7\xfd\xf5\xfa\xc0\x67\x24"
        "BOOTMODE=Normal\0contents=1";
    fileXioMkdir("xfrom0:/BIEXEC-SYSTEM", 0777);
    int fd = fileXioOpen("xfrom0:/BIEXEC-SYSTEM/bootflag.txt", FIO_O_RDWR | FIO_O_CREAT | FIO_O_TRUNC);
    if (fd < 0) return fd;
    int rc = fileXioWrite(fd, flag, sizeof(flag));
    int closed = fileXioClose(fd);
    if (rc < 0) return rc;
    return rc == sizeof(flag) ? closed : -EIO;
}

static int verifyPs2Area(uint32_t target, PsxFormatMode mode, const char **stage)
{
    /* hddFormat uses the entire disk exposed by ATAD. Confirm that the
     * refreshed driver sees precisely the PS2 area before writing an MBR. */
    *stage = LNG(Stage_Verify_Size);
    int total = fileXioDevctl("hdd0:", HDIOC_TOTALSECTOR, NULL, 0, NULL, 0);
    if ((uint32_t)total != target) return -EIO;
    int status = fileXioDevctl("hdd0:", HDIOC_STATUS, NULL, 0, NULL, 0);
    return status == 0 || (mode == PSX_REBUILD && status == 1) ? 0 : -ENODEV;
}

static int rebuildPs2Area(uint32_t target, const char **stage)
{
    *stage = LNG(Stage_Create_System);
    hddFormatProgress(*stage, 3, 6);
    int rc = hddFormat();
    if (rc < 0) return rc;
    rc = fileXioDevctl("hdd0:", HDIOC_FLUSH, NULL, 0, NULL, 0);
    if (rc < 0) return rc;

    *stage = LNG(Stage_Verify_System);
    iox_dirent_t entry;
    int fd = fileXioDopen("hdd0:");
    if (fd < 0) return fd;
    for (unsigned i = 0; i < DEFAULT_COUNT; i++) {
        rc = fileXioDread(fd, &entry);
        if (rc < 0) break;
        if (!rc || strcmp(entry.name, defaults[i]) || (entry.stat.attr & APA_FLAG_SUB) ||
            entry.stat.mode != (i ? APA_TYPE_PFS : APA_TYPE_MBR) || !entry.stat.size ||
            (uint64_t)entry.stat.private_5 + entry.stat.size > target) {
            rc = -EIO;
            break;
        }
    }
    int closed = fileXioDclose(fd);
    return rc < 0 ? rc : closed;
}

static int formatAreas(PsxFormatMode mode, PartitionName *remove, int count, uint32_t target, int flag,
                       int *started, const char **stage)
{
    const uint32_t zone = 0x2000, contents_zone = 0x100000;
    int rc;
    *stage = LNG(Stage_Set_Size);
    hddFormatProgress(*stage, 1, 6);
    *started = 1;
    rc = fileXioDevctl("dvr_hdd0:", HDIOC_PRESETMAXLBA28, NULL, 0, NULL, 0);
    if (rc < 0) return rc;
    rc = fileXioDevctl("dvr_hdd0:", HDIOC_SETMAXLBA28, &target, sizeof(target), NULL, 0);
    if (rc < 0) return rc;

    *stage = LNG(Stage_Reload_PSX);
    hddFormatProgress(*stage, 2, 6);
    rc = resetPsxFormatIop(1);
    if (rc < 0) return rc;
    rc = verifyPs2Area(target, mode, stage);
    if (rc < 0) return rc;

    if (mode == PSX_REBUILD) {
        rc = rebuildPs2Area(target, stage);
    } else {
        *stage = LNG(Stage_Clear_Users);
        hddFormatProgress(*stage, 3, 6);
        while (count) {
            char path[sizeof("hdd0:") + APA_IDMAX];
            snprintf(path, sizeof(path), "hdd0:%s", remove[--count]);
            rc = fileXioRemove(path);
            if (rc < 0) return rc;
        }
        *stage = LNG(Stage_Flush);
        rc = fileXioDevctl("hdd0:", HDIOC_FLUSH, NULL, 0, NULL, 0);
    }
    if (rc < 0) return rc;

    *stage = LNG(Stage_DVR);
    hddFormatProgress(*stage, 4, 6);
    rc = fileXioFormat("dvr_hdd0:", NULL, NULL, 0);
    if (rc < 0) return rc;
    *stage = LNG(Stage_xcontents);
    rc = fileXioFormat("dvr_pfs:", "dvr_hdd0:__xcontents", &contents_zone, sizeof(contents_zone));
    if (rc < 0) return rc;
    *stage = LNG(Stage_xdata);
    rc = fileXioFormat("dvr_pfs:", "dvr_hdd0:__xdata", &zone, sizeof(zone));
    if (rc < 0) return rc;

    *stage = LNG(Stage_Finalize);
    hddFormatProgress(*stage, 5, 6);
    rc = fileXioDevctl("dvr_hdd0:", HDIOC_POSTSETMAXLBA28, NULL, 0, NULL, 0);
    if (rc < 0 || !flag) return rc;
    *stage = LNG(Stage_Restore_Flag);
    return writeBootFlag();
}

int psxFormatExecute(const PsxFormatLimits *limits, int gb, PsxFormatMode mode,
                     int *started, const char **stage)
{
    PsxFormatLimits current;
    PartitionName *remove = NULL;
    *started = 0;
    *stage = LNG(Stage_Check_PSX);
    uint32_t target = psxFormatTarget(limits, gb);
    if (!target || (mode != PSX_KEEP_SYSTEM && mode != PSX_REBUILD)) return -EINVAL;
    if (mode == PSX_KEEP_SYSTEM) {
        if (limits->layout != PSX_LAYOUT_PRESERVABLE) return -EINVAL;
        if (gb < limits->min_keep_gb) return -ENOSPC;
    }
    remove = malloc(MAX_PARTITIONS * sizeof(*remove));
    if (!remove) return -ENOMEM;
    int count = inspectDisk(&current, remove);
    int rc = count;
    if (count >= 0) {
        if (limits->lba48 != current.lba48 || limits->max_sectors != current.max_sectors ||
            limits->remove_count != current.remove_count || limits->layout != current.layout ||
            target != psxFormatTarget(&current, gb) || limits->min_keep_gb != current.min_keep_gb) {
            rc = -EIO;
        } else {
            *stage = LNG(Stage_Check_XMB);
            int flag = needsBootFlag(current.layout == PSX_LAYOUT_UNFORMATTED);
            rc = flag < 0 ? flag : formatAreas(mode, remove, count, target, flag, started, stage);
        }
    }
    free(remove);
    return rc;
}
#endif
