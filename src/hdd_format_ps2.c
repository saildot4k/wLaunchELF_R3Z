#include "launchelf.h"
#include "hdd_format.h"
#include "hdd_format_rpc.h"
#include "init.h"
#include <loadfile.h>
#include <sifrpc.h>

extern u8 hdd_format_irx[];
extern int size_hdd_format_irx;

static SifRpcClientData_t client __attribute__((aligned(64)));
static HddFormatPacket packet __attribute__((aligned(64)));
static unsigned generation;
static int loaded;

int hddFormatLoad(void)
{
    int ret, id, tries;
    unsigned gen = getIopResetGeneration();
    if (!loaded || generation != gen) {
        memset(&client, 0, sizeof(client));
        id = SifExecModuleBuffer(hdd_format_irx, size_hdd_format_irx, 0, NULL, &ret);
        if (id < 0 || ret != 0) return -EIO;
        loaded = 1; generation = gen;
    }
    for (tries = 0; tries < 200; tries++) {
        ret = SifBindRpc(&client, HDD_FORMAT_RPC, 0);
        if (ret < 0) return ret;
        if (client.server) return 0;
        DelayThread(10000);
    }
    return -ETIMEDOUT;
}

static int call(int command, uint32_t lba, unsigned count, unsigned send, unsigned receive)
{
    int ret;
    packet.lba = lba; packet.count = count;
    ret = SifCallRpc(&client, command, 0, &packet, send, &packet, receive, NULL, NULL);
    ret = ret < 0 ? ret : packet.result;
    return ret;
}

static int readDisk(void *ctx, uint32_t lba, unsigned count, void *data)
{
    int ret;
    (void)ctx;
    if (!count || count > HDD_FORMAT_CHUNK) return -EINVAL;
    ret = call(HF_READ, lba, count, 64, 64 + count * 512);
    if (ret >= 0) memcpy(data, packet.data, count * 512);
    return ret;
}

static int writeDisk(void *ctx, uint32_t lba, unsigned count, const void *data)
{
    (void)ctx;
    if (!count || count > HDD_FORMAT_CHUNK) return -EINVAL;
    memcpy(packet.data, data, count * 512);
    return call(HF_WRITE, lba, count, 64 + count * 512, 64);
}

static int zeroDisk(void *ctx, uint32_t lba, uint32_t count)
{
    (void)ctx;
    while (count) {
        unsigned n = count > 2048 ? 2048 : count;
        int ret = call(HF_ZERO, lba, n, 64, 64);
        if (ret < 0) return ret;
        lba += n; count -= n;
    }
    return 0;
}
static int flushDisk(void *ctx)
{ (void)ctx; return call(HF_FLUSH, 0, 0, 64, 64); }
static int apaDisk(void *ctx)
{ (void)ctx; return hddFormat(); }
static void progress(void *ctx, HddFormatStage stage, uint32_t done, uint32_t total)
{
    (void)ctx;
    static const int labels[] = {
        [HDD_STAGE_EXFAT] = LANG_Stage_ExFAT,
        [HDD_STAGE_METADATA] = LANG_Stage_Metadata,
        [HDD_STAGE_GPT] = LANG_Stage_GPT,
        [HDD_STAGE_APA] = LANG_Stage_APA,
        [HDD_STAGE_BACKUP] = LANG_Stage_Backup,
    };
    hddFormatProgress(Lang_String[labels[stage]].String, done, total);
}

int hddFormatDisk(const HddFormatPlan *plan, int *started)
{
    HddFormatIo io = {NULL, readDisk, writeDisk, zeroDisk, flushDisk, apaDisk, progress};
    int ret, finish;
    *started = 0;
    packet.sectors = plan->sectors;
    ret = call(HF_BEGIN, 0, 0, 64, 64);
    if (ret < 0) return ret;
    *started = 1;
    ret = hddFormatExecute(plan, &io);
    finish = call(HF_FINISH, 0, 0, 64, 64);
    return ret < 0 ? ret : finish;
}

/* R3LaunchELF's MECHACON config sequence. Set 0 has 15 bytes per block. */
enum BootCommand { BOOT_OPEN_READ, BOOT_OPEN_WRITE, BOOT_READ, BOOT_WRITE, BOOT_CLOSE };

static int bootCommand(enum BootCommand command, u8 *data)
{
    for (int attempt = 0; attempt < 300; attempt++) {
        u32 status = 0xffffffff;
        int result;
        switch (command) {
            case BOOT_OPEN_READ:
            case BOOT_OPEN_WRITE:
                result = sceCdOpenConfig(0, command == BOOT_OPEN_WRITE, 1, &status);
                break;
            case BOOT_READ:  result = sceCdReadConfig(data, &status); break;
            case BOOT_WRITE: result = sceCdWriteConfig(data, &status); break;
            case BOOT_CLOSE: result = sceCdCloseConfig(&status); break;
            default: return -EINVAL;
        }
        if (result && !(status & 0x89)) return 0;
        if (status & 0x80) break;
        DelayThread(10000);
    }
    return -EIO;
}

static int bootConfig(int writing, u8 *data)
{
    int ret = bootCommand(writing ? BOOT_OPEN_WRITE : BOOT_OPEN_READ, NULL);
    if (ret < 0) return ret;
    ret = bootCommand(writing ? BOOT_WRITE : BOOT_READ, data);
    int closed = bootCommand(BOOT_CLOSE, NULL);
    return ret < 0 ? ret : closed;
}

static int readBootConfig(u8 *config)
{
    if (console_is_PSX) return -ENODEV;
    loadCdModules();
    int ret = bootConfig(0, config);
    return ret < 0 ? ret : (config[0] & 3u) == 2u;
}

int hddReadBootFlag(void)
{
    u8 config[16] __attribute__((aligned(64))) = {0};
    return readBootConfig(config);
}

int hddEnableBootFlag(void)
{
    u8 config[16] __attribute__((aligned(64))) = {0};
    u8 verify[16] __attribute__((aligned(64))) = {0};
    int ret = readBootConfig(config);
    if (ret != 0) return ret < 0 ? ret : 0;

    /* Only the low two bits select ATAD and HDD MBR boot. */
    config[0] = (config[0] & ~3u) | 2u;
    ret = bootConfig(1, config);
    if (ret < 0) return ret;
    ret = bootConfig(0, verify);
    if (ret < 0) return ret;
    return memcmp(config, verify, 15) ? -EIO : 0;
}

int hddReadFormatSector(void *context, uint32_t lba, void *sector)
{
    hddAtaTransfer_t transfer __attribute__((aligned(64)));
    memset(&transfer, 0, sizeof(transfer));
    transfer.lba = lba; transfer.size = 1;
    int rc = fileXioDevctl(context, HDIOC_READSECTOR, &transfer, sizeof(transfer), sector, 512);
    return rc > 0 ? -EIO : rc;
}

int hddGetApaCapacity(uint32_t *sectors)
{
    int total = fileXioDevctl("hdd0:", HDIOC_TOTALSECTOR, NULL, 0, NULL, 0);
    if (total >= -4095 && total <= 0) return total ? total : -ENODEV;
    return hddApaLimit(hddReadFormatSector, "hdd0:", (uint32_t)total, sectors);
}

int hddCheckAllocation(uint32_t sectors)
{
    int total = fileXioDevctl("hdd0:", HDIOC_TOTALSECTOR, NULL, 0, NULL, 0);
    if (total >= -4095 && total <= 0) return total ? total : -ENODEV;
    return hddApaCanAllocate(hddReadFormatSector, "hdd0:", (uint32_t)total, sectors);
}
