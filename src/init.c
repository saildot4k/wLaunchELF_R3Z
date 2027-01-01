#include "launchelf.h"
#include "init.h"
#include "hdd_format.h"
#include "main_startup.h"
#include "psx_remote.h"
#include <unistd.h>
#include <iopcontrol_special.h>
#include <libpwroff.h>
#include <pwroff_rpc.h>
#ifdef DVRP
#include <librm.h>
#endif

#define IMPORT_BIN2C(_n) \
    extern u8 _n[];   \
    extern int size_##_n

//IRX for togleable features
#ifdef ETH
IMPORT_BIN2C(ps2ip_irx);
IMPORT_BIN2C(ps2smap_irx);
IMPORT_BIN2C(ps2host_irx);
IMPORT_BIN2C(ps2netfs_irx);
#endif

#ifdef UDPFS
IMPORT_BIN2C(udpfs_smap_irx);
IMPORT_BIN2C(udpfs_ministack_irx);
IMPORT_BIN2C(udpfs_ioman_irx);
#endif

#ifdef IOPTRAP
IMPORT_BIN2C(ioptrap_irx);
#endif


#ifdef UDPTTY
IMPORT_BIN2C(udptty_irx);
#endif

#ifdef MX4SIO
IMPORT_BIN2C(mx4sio_bd_irx);
#endif

#ifdef HOMEBREW_SIO2MAN
IMPORT_BIN2C(sio2man_irx);
IMPORT_BIN2C(padman_irx);
#endif

#ifdef POWERPC_UART
IMPORT_BIN2C(ppctty_irx);
#endif

IMPORT_BIN2C(usbd_irx);
#ifdef EXFAT
IMPORT_BIN2C(bdm_irx);
IMPORT_BIN2C(bdmfs_fatfs_irx);
IMPORT_BIN2C(usbmass_bd_irx);
IMPORT_BIN2C(ata_bd_irx);
#else
IMPORT_BIN2C(usb_mass_irx);
#endif

#ifdef DS34
IMPORT_BIN2C(ds34usb_irx);
IMPORT_BIN2C(ds34bt_irx);
#endif

#if defined(DVRP) || !defined(EXFAT)
IMPORT_BIN2C(ps2atad_irx);
#endif
#ifdef DVRP
IMPORT_BIN2C(dvrdrv_irx);
IMPORT_BIN2C(dvrfile_irx);
IMPORT_BIN2C(dvrmisc_irx);
IMPORT_BIN2C(rmmanx_irx);
#endif

#ifdef MMCE
IMPORT_BIN2C(mmceman_irx);
#endif

// Mandatory IRX
IMPORT_BIN2C(iomanx_irx);
IMPORT_BIN2C(filexio_irx);
IMPORT_BIN2C(ps2dev9_irx);
IMPORT_BIN2C(dev9_poweroff_irx);
IMPORT_BIN2C(vmcman_irx);
IMPORT_BIN2C(ps2hdd_irx);
IMPORT_BIN2C(ps2fs_irx);
IMPORT_BIN2C(poweroff_irx);
IMPORT_BIN2C(loader_elf);
IMPORT_BIN2C(iopmod_irx);
IMPORT_BIN2C(cdvd_irx);
IMPORT_BIN2C(xparam_irx);
IMPORT_BIN2C(ps2kbd_irx);
IMPORT_BIN2C(hdl_info_irx);
IMPORT_BIN2C(mcman_irx);
IMPORT_BIN2C(mcserv_irx);
IMPORT_BIN2C(allowdvdv_irx);

// Select one image per driver on the fresh IOP. Keep browser and launch
// sessions on their normal modules, including after an FTP startup failure.
#if defined(FTP_SERVER) && !defined(NO_IOP_RESET)
IMPORT_BIN2C(ftp_mcman_irx);
IMPORT_BIN2C(ftp_usbd_irx);
IMPORT_BIN2C(ftp_ps2hdd_irx);
#ifdef EXFAT
IMPORT_BIN2C(ftp_ata_bd_irx);
#endif
#define STORAGE_IRX(name) (ftpSessionActive() ? ftp_##name : name), (ftpSessionActive() ? size_ftp_##name : size_##name)
#else
#define STORAGE_IRX(name) name, size_##name
#endif

/* Runtime init state moved from main.c */
//State of module collections
static u8 have_HDD_modules = 0;
static u8 have_basic_modules = 0;
static u8 have_filexio_ready = 0;
static u8 have_mc_rpc_ready = 0;
static unsigned int iop_reset_generation = 0;

#define USB_MASS_BDMFS_SETTLE_MS 1000
#define OHCI_REG_BASE 0xbf801600
#define OHCI_HC_CONTROL (OHCI_REG_BASE + 0x04)
#define OHCI_HC_COMMAND_STATUS (OHCI_REG_BASE + 0x08)
#define OHCI_HC_INTERRUPT_DISABLE (OHCI_REG_BASE + 0x14)
#define OHCI_COM_HCR (1 << 0)

//State of Uncheckable Modules (invalid header)
static u8 have_cdvd = 0;
static u8 have_usbd = 0;
#ifdef DS34
static u8 have_ds34 = 0;
#endif
static u8 have_usb_mass = 0;

static u8 have_ps2smap = 0;
static u8 have_ps2host = 0;
static u8 have_ps2ip = 0;
static u8 have_ps2netfs = 0;
#ifdef ETH
static char active_smap_config[IPCONF_MAX_LEN];
#endif
#ifdef UDPFS
static u8 have_udpfs_smap = 0;
static u8 have_udpfs_ministack = 0;
static u8 have_udpfs_ioman = 0;
static char active_udpfs_ip[sizeof(ip)];
#endif

static u8 have_ps2kbd = 0;
static u8 have_hdl_info = 0;

//State of Checkable Modules (valid header)
static u8 have_ps2hdd = 0;
static u8 have_ps2fs = 0;
static u8 have_vmcman = 0;
static int vmcman_last_error = 0;
#ifdef EXFAT
static u8 have_bdm = 0;
static u8 have_bdmfs = 0;
static u8 have_ata_bd = 0;
#endif
#ifdef XFROM
static u8 have_Flash_modules = 0;
static u8 extflash_loaded = 0;
static u8 xfromman_loaded = 0;
static u8 xfromserv_loaded = 0;
#endif
static u8 have_secrsif = 0;
static u8 have_exploit_signer_iop = 0;
#ifdef MMCE
static u8 have_mmce = 0;
#endif
#ifdef MX4SIO
static u8 have_mx4sio = 0;
#endif

#if defined(DVRP) || !defined(EXFAT)
static u8 have_ps2atad = 0;
#endif
#ifdef DVRP
static u8 have_dvrdrv = 0;
static u8 have_dvrfile = 0;
static u8 have_dvrmisc = 0;
static u8 have_rmmanx = 0;
#endif

//State of whether the UI has been initialized.
//Use this to determine whether code that loads a device's driver(s) can print onto the screen.
static u8 is_early_init = 1;
static u8 powerRpcReady;
static u8 psxPowerHandler;
static volatile u32 powerRequested;
#define CD_POWER_COMMAND (SIF_CMD_ID_SYSTEM | 0x12)

static u8 ps2kbd_opened = 0;

unsigned int getIopResetGeneration(void)
{
	return iop_reset_generation;
}

/*
 * Tracks driver stacks proven loaded in the current IOP session.
 * Reset() clears these so the next path access can rebuild an accurate view.
 */
enum storage_driver_stack_mode {
	STORAGE_STACK_DEFAULT = 0,
#ifdef MMCE
	STORAGE_STACK_MMCE,
#endif
#ifdef MX4SIO
	STORAGE_STACK_MX4SIO,
#endif
};
static int storage_driver_stack_mode = STORAGE_STACK_DEFAULT;

enum block_storage_stack_mode {
	BLOCK_STACK_NONE = 0,
	BLOCK_STACK_HDD = (1 << 0),
#ifdef EXFAT
	BLOCK_STACK_ATA = (1 << 1),
#endif
};
static int block_storage_stack_mode = BLOCK_STACK_NONE;

#if defined(ETH) && defined(UDPFS)
enum network_stack_mode {
	NETWORK_STACK_NONE = 0,
	NETWORK_STACK_ETH,
	NETWORK_STACK_UDPFS,
};
static int network_stack_mode = NETWORK_STACK_NONE;
#endif

//State of whether DEV9 was successfully loaded or not.
static u8 ps2dev9_loaded = 0;

/* Globals owned by main.c but needed by init flow. */
extern u8 console_is_PSX;
extern int old_cdmode;
extern int uLE_cdmode;
#ifdef MX4SIO
extern u8 mx4sio_driver_running;
#endif

static void delay(int count);
static void initsbv_patches(void);
static void load_ps2dev9(void);
static void prepareDev9Poweroff(void);
static void stopUsbMassForPoweroff(void);
static int waitForRpcServer(int server, int attempts);
#ifdef ETH
static void load_ps2ip(void);
#endif
static int load_ps2hdd_stack(int with_ata_bd);
static void showLoadingModulesMsg(const char *device_name);
static void showRebootingIopMsg(void);
static void resetUsbHostControllerBeforeIopReset(void);
#ifdef ETH
static void load_ps2netfs(void);
#endif
#ifdef UDPFS
static void load_udpfs_stack(void);
#endif
static void loadCoreCdvdModule(void);
static void loadBasicModules(void);
static int loadExternalFile(char *argPath, void **fileBaseP, int *fileSizeP);
static int loadExternalModule(char *modPath, void *defBase, int defSize);
static void loadUsbDModule(void);
static void waitForUsbMassBdmfsSettle(void);
static void loadKbdModules(void);
static int pathUsesUsbMass(const char *path);
void loadUsbModules(void);
void ensureCoreIoStackReady(void);
void startKbd(void);
void Reset(void);
static void clearIopModuleState(void);
static void resetUsbMassScanState(void);
static void resetUsbMassRuntimeState(void);
static void resetDriverStackLoadTracking(void);
static void resetRuntimeDeviceState(int show_status);
static int loadDeviceStackForPath(const char *path);
static void switchStorageDriverStack(int target_mode);
static void switchBlockStorageStack(int target_mode);
#if defined(ETH) && defined(UDPFS)
static void switchNetworkStack(int target_mode);
#endif
#ifdef EXFAT
static int loadBdmCoreModules(void);
static int loadAtaBlockDriver(void);
static void pauseAfterAtaBlockDriverLoad(void);
#endif
#ifdef DVRP
static void switchPsxHddDriverStack(int use_dvr_stack);
#endif
#ifdef DS34
static void stopDs34Input(void);
#endif

void setInitPhaseComplete(void)
{
	is_early_init = 0;
}

void closeKeyboardIfOpened(void)
{
	if (ps2kbd_opened) {
		PS2KbdClose();
		ps2kbd_opened = 0;
	}
}

static void delay(int count)
{
	int i;
	int ret;
	for (i = 0; i < count; i++) {
		ret = 0x01000000;
		while (ret--)
			asm("nop\nnop\nnop\nnop");
	}
}
//------------------------------
//endfunc delay
//---------------------------------------------------------------------------
static void initsbv_patches(void)
{
	DPRINTF("Init MrBrown sbv_patches\n");
	sbv_patch_enable_lmb();
	sbv_patch_disable_prefix_check();
}
//------------------------------
//endfunc initsbv_patches
//---------------------------------------------------------------------------
static void showLoadingModulesMsg(const char *device_name)
{
	char msg[64];

	if (is_early_init)
		return;

	snprintf(msg, sizeof(msg), LNG(Loading_Drivers), device_name);
	drawMsg(msg);
}

static void showRebootingIopMsg(void)
{
	if (!is_early_init)
		drawMsg(LNG(Rebooting_IOP));
}

static void resetUsbHostControllerBeforeIopReset(void)
{
	volatile u32 *hc_control;
	volatile u32 *hc_command_status;
	volatile u32 *hc_interrupt_disable;
	int i;

	hc_control = (volatile u32 *)OHCI_HC_CONTROL;
	hc_command_status = (volatile u32 *)OHCI_HC_COMMAND_STATUS;
	hc_interrupt_disable = (volatile u32 *)OHCI_HC_INTERRUPT_DISABLE;

	ee_kmode_enter();
	*hc_interrupt_disable = ~0;
	*hc_control &= ~0x3Cu;

	i = 0x500;
	while (i--)
		asm("nop\nnop\nnop\nnop");

	*hc_command_status = OHCI_COM_HCR;
	*hc_control = 0;
	for (i = 0; i < 1000; i++) {
		if (!(*hc_command_status & OHCI_COM_HCR))
			break;
	}
	ee_kmode_exit();
}

static void load_ps2dev9(void)
{
	int ID, rcode;

	if (!ps2dev9_loaded) {
		ID = SifExecModuleBuffer(ps2dev9_irx, size_ps2dev9_irx, 0, NULL, &rcode);
		DPRINTF(" [DEV9]: ID=%d, ret=%d\n", ID, rcode);
		ps2dev9_loaded = (ID >= 0 && rcode == 0);  //DEV9.IRX must have successfully loaded and returned RESIDENT END.
	}
}
//------------------------------
//endfunc load_ps2dev9
//---------------------------------------------------------------------------
static void prepareDev9Poweroff(void)
{
	int ret, ID __attribute__((unused));

	if (!ps2dev9_loaded)
		return;

	ID = SifExecModuleBuffer(dev9_poweroff_irx, size_dev9_poweroff_irx, 0, NULL, &ret);
	DPRINTF(" [DEV9_POWEROFF]: ID=%d, ret=%d\n", ID, ret);
}
//------------------------------
//endfunc prepareDev9Poweroff
//---------------------------------------------------------------------------
static int haveDev9StorageForPoweroff(void)
{
	if (have_ps2hdd || have_ps2fs || have_HDD_modules)
		return 1;
#ifdef EXFAT
	if (have_ata_bd)
		return 1;
#endif
#ifdef DVRP
	if (have_ps2atad || have_dvrfile)
		return 1;
#endif

	return 0;
}
//------------------------------
//endfunc haveDev9StorageForPoweroff
//---------------------------------------------------------------------------
static void idleDev9StorageForPoweroff(void)
{
	if (!haveDev9StorageForPoweroff())
		return;

	fileXioDevctl("hdd0:", HDIOC_IDLEIMM, NULL, 0, NULL, 0);
	fileXioDevctl("hdd1:", HDIOC_IDLEIMM, NULL, 0, NULL, 0);
}
//------------------------------
//endfunc idleDev9StorageForPoweroff
//---------------------------------------------------------------------------
static void stopUsbMassForPoweroff(void)
{
	if (!have_usb_mass)
		return;

	fileXioDevctl("mass:", USBMASS_DEVCTL_STOP_ALL, NULL, 0, NULL, 0);
}
//------------------------------
//endfunc stopUsbMassForPoweroff
//---------------------------------------------------------------------------
#if defined(ETH) || defined(UDPFS)
static int networkModuleResident(int id, int result)
{
	// MODULE_RESIDENT_END or MODULE_REMOVABLE_END. A positive module ID
	// alone does not mean the driver stayed resident.
	return id >= 0 && (result == 0 || result == 2);
}
#endif

#ifdef ETH
static void load_ps2ip(void)
{
	int ret = -1, ID;

#if defined(ETH) && defined(UDPFS)
	switchNetworkStack(NETWORK_STACK_ETH);
#endif
	load_ps2dev9();
	if (!ps2dev9_loaded) {
		DPRINTF(" [NET]: skipping PS2IP/SMAP because DEV9 failed to initialize\n");
		return;
	}

	if (!have_ps2ip) {
		ID = SifExecModuleBuffer(ps2ip_irx, size_ps2ip_irx, 0, NULL, &ret);
		DPRINTF(" [PS2IP]: ID=%d, ret=%d\n", ID, ret);
		have_ps2ip = networkModuleResident(ID, ret);
		if (!have_ps2ip)
			return;
	}
	if (!have_ps2smap) {
		ID = SifExecModuleBuffer(ps2smap_irx, size_ps2smap_irx,
		                    if_conf_len, &if_conf[0], &ret);
		DPRINTF(" [SMAP]: ID=%d, ret=%d\n", ID, ret);
		have_ps2smap = networkModuleResident(ID, ret);
		if (have_ps2smap)
			memcpy(active_smap_config, if_conf, sizeof(active_smap_config));
	}
}
#endif
//------------------------------
//endfunc load_ps2ip
//---------------------------------------------------------------------------
static int load_ps2hdd_stack(int with_ata_bd)
{
	int ret, ID __attribute__((unused));
	int dev9_ready = 0;
	static char hddarg[] = "-o"
	                       "\0"
	                       "4"
	                       "\0"
	                       "-n"
	                       "\0"
	                       "20";
	/* Allow up to four simultaneously mounted PFS partitions. */
	static char pfsarg[] = "-m"
	                       "\0"
	                       "4"
	                       "\0"
	                       "-o"
	                       "\0"
	                       "10"
	                       "\0"
	                       "-n"
	                       "\0"
	                       "40";

#ifdef EXFAT
	/*
	 * Match nhddl-rewrite stack ordering:
	 * BDM -> BDMFS -> DEV9 -> ATA_BD -> short pause -> PS2HDD/PS2FS.
	 */
	if (with_ata_bd && !loadAtaBlockDriver()) {
		DPRINTF(" [HDD]: skipping HDD/FS load because ATA_BD stack did not initialize\n");
		return 0;
	}
	if (with_ata_bd)
		dev9_ready = ps2dev9_loaded;
#endif
#ifndef EXFAT
	with_ata_bd = 0;
#endif
	if (!dev9_ready) {
		load_ps2dev9();
		if (!ps2dev9_loaded) {
			DPRINTF(" [HDD]: skipping HDD/FS load because DEV9 failed to initialize\n");
			return 0;
		}
	}

#if defined(DVRP) || !defined(EXFAT)
	// DESR repartitioning needs ATAD alone across the geometry change.
	if (!with_ata_bd && !have_ps2atad) {
		ID = SifExecModuleBuffer(ps2atad_irx, size_ps2atad_irx, 0, NULL, &ret);
		have_ps2atad = (ID >= 0 && ret >= 0 && ret != 1);
		if (!have_ps2atad)
			return 0;
	}
#endif
	if (!have_ps2hdd) {
		ID = SifExecModuleBuffer(STORAGE_IRX(ps2hdd_irx), sizeof(hddarg), hddarg, &ret);
		DPRINTF(" [PS2HDD]: ID=%d, ret=%d\n", ID, ret);
		have_ps2hdd = (ID >= 0 && ret >= 0 && ret != 1);
	}
	if (have_ps2hdd && !have_ps2fs) {
		ID = SifExecModuleBuffer(ps2fs_irx, size_ps2fs_irx, sizeof(pfsarg), pfsarg, &ret);
		DPRINTF(" [PS2FS]: ID=%d, ret=%d\n", ID, ret);
		have_ps2fs = (ID >= 0 && ret >= 0 && ret != 1);
	}
	if (have_ps2hdd && have_ps2fs)
		prepareDev9Poweroff();

	return (have_ps2hdd && have_ps2fs);
}
//------------------------------
//endfunc load_ps2hdd_stack
//---------------------------------------------------------------------------
IMPORT_BIN2C(secrsif_irx);
IMPORT_BIN2C(exploit_ioprp_img);
int loadSecrSifModule(void)
{
	int ID __attribute__((unused)), ret;

	ensureCoreIoStackReady();
	if (!have_secrsif) {
		ID = SifExecModuleBuffer(secrsif_irx, size_secrsif_irx, 0, NULL, &ret);
		DPRINTF(" [SECRSIF]: ID=%d, ret=%d\n", ID, ret);
		have_secrsif = (ID >= 0 && ret >= 0);
	}

	return have_secrsif;
}
//------------------------------
//endfunc loadSecrSifModule
//---------------------------------------------------------------------------
int prepareExploitSignerIop(void)
{
#ifdef NO_IOP_RESET
	return 0;
#else
	int ret;

	if (have_exploit_signer_iop) {
		ensureCoreIoStackReady();
#ifdef DS34
		loadDs34InputModules();
#endif
		setupPad();
		return loadSecrSifModule();
	}

#ifdef DS34
	stopDs34Input();
#endif
	closeKeyboardIfOpened();
	unmountAll();
	showRebootingIopMsg();

	stopConsoleServices();
	SifInitRpc(0);
	resetUsbHostControllerBeforeIopReset();
	ret = SifIopRebootBuffer(exploit_ioprp_img, size_exploit_ioprp_img);
	if (ret <= 0) {
		SifInitRpc(0);
		SifLoadFileInit();
		initsbv_patches();
		clearIopModuleState();
		iop_reset_generation++;
		ensureCoreIoStackReady();
#ifdef DS34
		loadDs34InputModules();
#endif
		setupPad();
		return 0;
	}
	while (!SifIopSync()) {
	};
	SifInitRpc(0);
	SifLoadFileInit();
	initsbv_patches();

	clearIopModuleState();
	iop_reset_generation++;
	ensureCoreIoStackReady();
#ifdef DS34
	loadDs34InputModules();
#endif
	setupPad();
	if (!loadSecrSifModule())
		return 0;

	have_exploit_signer_iop = 1;
	DPRINTF(" [EXPLOIT_IOP]: signer IOP ready\n");
	return 1;
#endif
}
//------------------------------
//endfunc prepareExploitSignerIop
//---------------------------------------------------------------------------
#ifdef XFROM
IMPORT_BIN2C(extflash_irx);
IMPORT_BIN2C(xfromman_irx);
IMPORT_BIN2C(xfromserv_irx);
static int startFlashModule(const char *name, u8 *image, int size)
{
	int ret = -1;
	int id = SifExecModuleBuffer(image, size, 0, NULL, &ret);
	DPRINTF(" [%s]: ID=%d, ret=%d\n", name, id, ret);
	return id >= 0 && ret == 0;
}

static int load_pflash(void)
{
	// Keep successful stages resident when a later module or RPC bind fails.
	if (!extflash_loaded)
		extflash_loaded = startFlashModule("EXTFLASH", extflash_irx, size_extflash_irx);
	if (!extflash_loaded)
		return 0;
	if (!xfromman_loaded)
		xfromman_loaded = startFlashModule("XFROMMAN", xfromman_irx, size_xfromman_irx);
	if (!xfromman_loaded)
		return 0;
	if (!xfromserv_loaded)
		xfromserv_loaded = startFlashModule("XFROMSERV", xfromserv_irx, size_xfromserv_irx);
	if (!xfromserv_loaded)
		return 0;

	xfromReset();
	return xfromInit(MC_TYPE_MC) >= 0;
}
//------------------------------
//endfunc load_pflash
//---------------------------------------------------------------------------
#endif
#ifdef ETH
void load_ps2host(void)
{
	int ret = -1, ID;

#if defined(ETH) && defined(UDPFS)
	switchNetworkStack(NETWORK_STACK_ETH);
#endif
	if (!have_ps2host || !have_ps2ip || !have_ps2smap || !ps2dev9_loaded)
		showLoadingModulesMsg("host");

	ensureCoreIoStackReady();
	setupPowerOff();  //resolves the stall out when opening host: from LaunchELF's FileBrowser
	load_ps2ip();
	if (!(have_ps2ip && have_ps2smap))
		return;
	if (!have_ps2host) {
		ID = SifExecModuleBuffer(ps2host_irx, size_ps2host_irx, 0, NULL, &ret);
		DPRINTF(" [PS2HOST]: ID=%d, ret=%d\n", ID, ret);
		have_ps2host = networkModuleResident(ID, ret);
	}
}
//------------------------------
//endfunc load_ps2host
//---------------------------------------------------------------------------
#endif

#ifdef UDPFS
static void load_udpfs_stack(void)
{
	int ret = -1, ID;
	char ministack_arg[32];

#if defined(ETH) && defined(UDPFS)
	switchNetworkStack(NETWORK_STACK_UDPFS);
#endif
	if (!have_udpfs_smap || !have_udpfs_ministack || !have_udpfs_ioman || !ps2dev9_loaded)
		showLoadingModulesMsg("udpfs");

	ensureCoreIoStackReady();
	setupPowerOff();
	getIpConfig();
	load_ps2dev9();
	if (!ps2dev9_loaded) {
		DPRINTF(" [UDPFS]: skipping load because DEV9 failed to initialize\n");
		return;
	}

	if (!have_udpfs_smap) {
		ID = SifExecModuleBuffer(udpfs_smap_irx, size_udpfs_smap_irx, 0, NULL, &ret);
		DPRINTF(" [UDPFS_SMAP]: ID=%d, ret=%d\n", ID, ret);
		have_udpfs_smap = networkModuleResident(ID, ret);
		if (!have_udpfs_smap)
			return;
	}

	if (!have_udpfs_ministack) {
		snprintf(ministack_arg, sizeof(ministack_arg), "ip=%s", ip);
		ID = SifExecModuleBuffer(udpfs_ministack_irx, size_udpfs_ministack_irx,
		                         (int)strlen(ministack_arg) + 1, ministack_arg, &ret);
		DPRINTF(" [UDPFS_MINISTACK]: ID=%d, ret=%d, arg=%s\n", ID, ret, ministack_arg);
		have_udpfs_ministack = networkModuleResident(ID, ret);
		if (!have_udpfs_ministack)
			return;
		strcpy(active_udpfs_ip, ip);
	}

	if (!have_udpfs_ioman) {
		ID = SifExecModuleBuffer(udpfs_ioman_irx, size_udpfs_ioman_irx, 0, NULL, &ret);
		DPRINTF(" [UDPFS_IOMAN]: ID=%d, ret=%d\n", ID, ret);
		have_udpfs_ioman = networkModuleResident(ID, ret);
	}
}

int load_udpfs(void)
{
	load_udpfs_stack();
	return have_udpfs_ioman;
}
//------------------------------
//endfunc load_udpfs
//---------------------------------------------------------------------------
#endif
#ifdef DVRP
static int loadDvrDriver(void)
{
	int id, ret = -1;

	if (!have_dvrdrv) {
		id = SifExecModuleBuffer(dvrdrv_irx, size_dvrdrv_irx, 0, NULL, &ret);
		DPRINTF(" [DVRDRV]: ID=%d, ret=%d\n", id, ret);
		have_dvrdrv = (id >= 0 && ret >= 0 && ret != 1);
	}
	return have_dvrdrv;
}

static int loadDvrControl(void)
{
	int id, ret = -1;

	// The receiver needs the DVR processor, not the DVR filesystem.
	if (!console_is_PSX)
		return 0;
	load_ps2dev9();
	if (!ps2dev9_loaded || !loadDvrDriver())
		return 0;
	if (!have_dvrmisc) {
		id = SifExecModuleBuffer(dvrmisc_irx, size_dvrmisc_irx, 0, NULL, &ret);
		have_dvrmisc = (id >= 0 && ret >= 0 && ret != 1);
	}
	return have_dvrmisc;
}

int loadPsxRemoteModules(void)
{
	int id, ret = -1;
	if (!loadDvrControl())
		return 0;
	if (!have_rmmanx) {
		id = SifExecModuleBuffer(rmmanx_irx, size_rmmanx_irx, 0, NULL, &ret);
		have_rmmanx = (id >= 0 && ret >= 0 && ret != 1);
	}
	// RMMan_Init waits indefinitely if no remote server is present.
	return have_rmmanx && waitForRpcServer(RMMANX_RPC_ID, 50);
}
#endif

static int vmcmanDeviceRegistered(void)
{
	int fd;

	DPRINTF(" [VMCMAN]: probing vmc0:\n");
	fd = fileXioDopen("vmc0:");
	if (fd >= 0) {
		fileXioDclose(fd);
		vmcman_last_error = 0;
		DPRINTF(" [VMCMAN]: vmc0: registered fd=%d\n", fd);
		return TRUE;
	}

	/* An unmounted but registered vmc device returns NOT_MOUNT, not ENODEV. */
	DPRINTF(" [VMCMAN]: device probe ret=%d\n", fd);
	if (fd != -ENODEV) {
		vmcman_last_error = 0;
		DPRINTF(" [VMCMAN]: vmc0: registered via ret=%d\n", fd);
		return TRUE;
	}
	vmcman_last_error = fd;
	DPRINTF(" [VMCMAN]: vmc0: not registered ret=%d\n", fd);
	return FALSE;
}

static int load_vmcman_module(void)
{
	int ret = 0, ID __attribute__((unused));

	if (!have_vmcman) {
		DPRINTF(" [VMCMAN]: loading size=%d\n", size_vmcman_irx);
		ID = SifExecModuleBuffer(vmcman_irx, size_vmcman_irx, 0, NULL, &ret);
		DPRINTF(" [VMCMAN]: ID=%d, ret=%d\n", ID, ret);
		if (ID < 0) {
			vmcman_last_error = ID;
			return 0;
		}
		have_vmcman = 1;
		vmcman_last_error = 0;
		if (ret < 0)
			DPRINTF(" [VMCMAN]: start ret=%d; probing vmc: anyway\n", ret);
	}
	return have_vmcman;
}

int load_vmcman(void)
{
	ensureCoreIoStackReady();
	if (!load_vmcman_module()) {
		DPRINTF(" [VMCMAN]: module load failed err=%d\n", vmcman_last_error);
		return 0;
	}
	if (!vmcmanDeviceRegistered()) {
		DPRINTF(" [VMCMAN]: probe failed err=%d\n", vmcman_last_error);
		have_vmcman = 0;
	}
	return have_vmcman;
}

int get_vmcman_last_error(void)
{
	return vmcman_last_error;
}
//------------------------------
//endfunc load_vmcman
//---------------------------------------------------------------------------
#ifdef FTP_SERVER
int prepareFtpDevices(void)
{
	int devices = 0;

	rebootIopAndReloadCoreStackSilent();
	setupPowerOff();
	if (shouldHideHddAtaDevices()) {
		devices |= FTP_NO_HDD;
	} else {
#ifdef EXFAT
		loadAtaModules();
#endif
		loadHddModules();
#ifdef DVRP
		if (console_is_PSX && loadDVRPHddModules())
			devices |= FTP_DVR;
#endif
	}
	loadUsbModules();
#ifdef XFROM
	if (console_is_PSX && loadFlashModules())
		devices |= FTP_XFROM;
#endif
	if (!ps2dev9_loaded)
		showLoadingModulesMsg("DEV9");
	load_ps2dev9();
	return ps2dev9_loaded ? devices : -1;
}
#endif
//------------------------------
//endfunc prepareFtpDevices
//---------------------------------------------------------------------------
#ifdef ETH
static void load_ps2netfs(void)
{
	int ret = -1, ID;

	load_ps2ip();
	if (!(have_ps2ip && have_ps2smap))
		return;
	if (!have_ps2netfs) {
		ID = SifExecModuleBuffer(ps2netfs_irx, size_ps2netfs_irx, 0, NULL, &ret);
		DPRINTF(" [NETFS]: ID=%d, ret=%d\n", ID, ret);
		have_ps2netfs = networkModuleResident(ID, ret);
	}
}
#endif
//------------------------------
//endfunc load_ps2netfs
//---------------------------------------------------------------------------
static void loadBasicModules(void)
{
	int ret, id __attribute__((unused));

	if (have_basic_modules)
		return;

#ifdef IOPTRAP
	id = SifExecModuleBuffer(ioptrap_irx, size_ioptrap_irx, 0, NULL, &ret);
	DPRINTF(" [IOP TRAP]: id=%d ret=%d\n", id, ret);
#endif

	id = SifExecModuleBuffer(iomanx_irx, size_iomanx_irx, 0, NULL, &ret);
	DPRINTF(" [IOMANX]: id=%d ret=%d\n", id, ret);
	id = SifExecModuleBuffer(filexio_irx, size_filexio_irx, 0, NULL, &ret);
	DPRINTF(" [FILEXIO]: id=%d ret=%d\n", id, ret);

	id = SifExecModuleBuffer(allowdvdv_irx, size_allowdvdv_irx, 0, NULL, &ret);  //unlocks cdvd for reading on psx dvr
	DPRINTF(" [ALLOWDVD]: id=%d ret=%d\n", id, ret);
#ifdef HOMEBREW_SIO2MAN
	id = SifExecModuleBuffer(sio2man_irx, size_sio2man_irx, 0, NULL, &ret);
	DPRINTF(" [SIO2MAN]: id=%d ret=%d\n", id, ret);
#else
	id = SifLoadModule("rom0:SIO2MAN", 0, NULL);
	DPRINTF(" [rom0:SIO2MAN]: id=%d\n", id);
#endif

#if defined(SIO_DEBUG)
	// I call this just after SIO2MAN have been loaded
	sio_init(38400, 0, 0, 0, 0);
#endif

#if defined(SIO_DEBUG)
	DPRINTF("Hello from EE SIO!\n");
#endif

	id = SifExecModuleBuffer(STORAGE_IRX(mcman_irx), 0, NULL, &ret);
	DPRINTF(" [MCMAN]: id=%d ret=%d\n", id, ret);
	//SifLoadModule("rom0:MCMAN", 0, NULL); //Sony
	id = SifExecModuleBuffer(mcserv_irx, size_mcserv_irx, 0, NULL, &ret);  //Home
	DPRINTF(" [MCSERV]: id=%d ret=%d\n", id, ret);
	//SifLoadModule("rom0:MCSERV", 0, NULL); //Sony
#ifdef HOMEBREW_SIO2MAN
	id = SifExecModuleBuffer(padman_irx, size_padman_irx, 0, NULL, &ret);  //Home
	DPRINTF(" [PADMAN]: id=%d ret=%d\n", id, ret);
#else
	id = SifLoadModule("rom0:PADMAN", 0, NULL);
	DPRINTF(" [rom0:PADMAN]: id=%d\n", id);
#endif

	loadCoreCdvdModule();
	have_basic_modules = 1;
}
//------------------------------
//endfunc loadBasicModules
//---------------------------------------------------------------------------
void ensureCoreIoStackReady(void)
{
#ifdef FTP_SERVER
	const int ftp = ftpSessionActive();
#else
	const int ftp = 0;
#endif

	loadBasicModules();

	if (!have_filexio_ready) {
		fileXioInit();
		// PS2FTPD uses its own IOP buffer. Leave room for BDM's 128 KiB
		// cache per disk, including USB devices that register after startup.
		if (!ftp) {
			// fileXio frees the old buffer before trying the new size.
			static const int sizes[] = {128 * 1024, 64 * 1024, 16 * 1024};
			for (unsigned int i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
				int ret = fileXioSetRWBufferSize(sizes[i]);
				DPRINTF(" [FILEXIO_RWB]: size=%d ret=%d\n", sizes[i], ret);
				if (ret >= 0)
					break;
			}
		}
		have_filexio_ready = 1;
		// Restore the DESR button once per IOP reset, after CDVD and fileXio.
		if (console_is_PSX)
			setupPowerOff();
	}

	if (!have_mc_rpc_ready) {
		DPRINTF("Initializing mc rpc\n");
#ifdef HOMEBREW_SIO2MAN
		mcInit(MC_TYPE_XMC);
#else
		mcInit(MC_TYPE_MC);
#endif
		have_mc_rpc_ready = 1;
	}

	// FTP serves physical cards through MCMAN and never mounts VMCs.
	if (!ftp)
		load_vmcman_module();
}
//------------------------------
//endfunc ensureCoreIoStackReady
//---------------------------------------------------------------------------
static void loadCoreCdvdModule(void)
{
	int ret, id __attribute__((unused));

	if (!have_cdvd) {
		sceCdInit(SCECdINoD);  // SCECdINoD init without check for a disc. Reduces risk of a lockup if the drive is in a erroneous state.
		id = SifExecModuleBuffer(cdvd_irx, size_cdvd_irx, 0, NULL, &ret);
		LCDVD_INIT();
		DPRINTF(" [CDVD]: id=%d, ret=%d\n", id, ret);
		have_cdvd = 1;
	}
}
//---------------------------------------------------------------------------
void loadCdModules(void)
{
	loadBasicModules();
	loadCoreCdvdModule();
}
//------------------------------
//endfunc loadCdModules
//---------------------------------------------------------------------------
void applyXPARAM(const char *gameID)
{
	int ret, id __attribute__((unused));

	if (gameID == NULL || gameID[0] == '\0')
		return;

	id = SifExecModuleBuffer(xparam_irx, size_xparam_irx, strlen(gameID) + 1, (char *)gameID, &ret);
	DPRINTF(" [XPARAM]: id=%d ret=%d title='%s'\n", id, ret, gameID);
}
//---------------------------------------------------------------------------
int uLE_cdDiscValid(void)  //returns 1 if disc valid, else returns 0
{
	cdmode = sceCdGetDiskType();

	switch (cdmode) {
		case SCECdPSCD:
		case SCECdPSCDDA:
		case SCECdPS2CD:
		case SCECdPS2CDDA:
		case SCECdPS2DVD:
		//	case SCECdESRDVD_0:
		//	case SCECdESRDVD_1:
		case SCECdCDDA:
		case SCECdDVDV:
			return 1;
		case SCECdNODISC:
		case SCECdDETCT:
		case SCECdDETCTCD:
		case SCECdDETCTDVDS:
		case SCECdDETCTDVDD:
		case SCECdUNKNOWN:
		case SCECdIllegalMedia:
		default:
			return 0;
	}
}
//------------------------------
//endfunc uLE_cdDiscValid
//---------------------------------------------------------------------------
int uLE_cdStop(void)
{
	int test;

	old_cdmode = cdmode;
	test = uLE_cdDiscValid();
	uLE_cdmode = cdmode;
	if (test) {                     //if stable detection of a real disc is achieved
		if ((cdmode != old_cdmode)  //if this was a new detection
		    && ((cdmode == SCECdDVDV) || (cdmode == SCECdPS2DVD))) {
			test = Check_ESR_Disc();
			DPRINTF("Check_ESR_Disc => %d\n", test);
			if (test > 0) {  //ESR Disc ?
				uLE_cdmode = (cdmode == SCECdPS2DVD) ? SCECdESRDVD_1 : SCECdESRDVD_0;
			}
		}
		LCDVD_STOP();
		sceCdSync(0);
	}
	return uLE_cdmode;
}
//------------------------------
//endfunc uLE_cdStop
//---------------------------------------------------------------------------
static void getExternalFilePath(const char *argPath, char *filePath)
{
	char *pathSep;

	pathSep = strchr(argPath, '/');

	if (!strncmp(argPath, "mass", 4)) {
		//Loading some module from USB mass:
		//This won't be for USB drivers, as mass: must first be accessible.
		strcpy(filePath, argPath);
		if (pathSep && (pathSep - argPath < 7) && pathSep[-1] == ':')
			strcpy(filePath + (pathSep - argPath), pathSep + 1);

	} else if (!strncmp(argPath, "hdd", 3) && argPath[3] >= '0' && argPath[3] <= '9' && argPath[4] == ':' && argPath[5] == '/') {
		//Loading some module from HDD
		char party[MAX_PATH];
		char *p;

		loadHddModules();
		sprintf(party, "hdd%c:%s", argPath[3], argPath + 6);
		p = strchr(party, '/');
		sprintf(filePath, "pfs0:%s", p);
		*p = 0;
		mountParty(party);
#ifdef DVRP
	} else if (!strncmp(argPath, "dvr_hdd0:/", 10)) {
		if (!console_is_PSX) {
			genFixPath(argPath, filePath);
			return;
		}
		//Loading some module from HDD
		char party[MAX_PATH];
		char *p;

		loadDVRPHddModules();
		sprintf(party, "dvr_hdd0:%s", argPath + 10);
		p = strchr(party, '/');
		sprintf(filePath, "dvr_pfs0:%s", p);
		*p = 0;
		filePath[7] = (getDVRPPartyMountIndex(party) == 1) ? '1' : '0';
		mountDVRPParty(party);

#endif
	} else if (!strncmp(argPath, "cdfs", 4)) {
		loadCdModules();
		strcpy(filePath, argPath);
		LCDVD_FLUSHCACHE();
		LCDVD_DISKREADY(0);
	} else {
		genFixPath(argPath, filePath);
	}
}
//------------------------------
//endfunc getExternalFilePath
//---------------------------------------------------------------------------
// loadExternalFile below will use the given path, and read the
// indicated file into a buffer it allocates for that purpose.
// The buffer address and size are returned via pointer variables,
// and the size is also returned as function value. Both those
// instances of size will be forced to Zero if any error occurs,
// and in such cases the buffer pointer returned will be NULL.
// NB: Release of the allocated memory block, if/when it is not
// needed anymore, is entirely the responsibility of the caller,
// though, of course, none is allocated if the file is not found.
//---------------------------------------------------------------------------
static int loadExternalFile(char *argPath, void **fileBaseP, int *fileSizeP)
{  //The first three variables are local variants similar to the arguments
	char filePath[MAX_PATH];
	void *fileBase;
	int fileSize, fd, seek_size, read_size, total, rd;

	fileBase = NULL;
	fileSize = 0;

	getExternalFilePath(argPath, filePath);

	//Here 'filePath' is a valid path for file I/O operations
	//Which means we can now use generic fileXio I/O
	fd = genOpen(filePath, FIO_O_RDONLY);
	if (fd >= 0) {
		seek_size = genLseek(fd, 0, SEEK_END);
		if (seek_size > 0 && genLseek(fd, 0, SEEK_SET) >= 0) {
			fileSize = seek_size;
			fileBase = memalign(64, fileSize);
			if (fileBase != NULL) {
				total = 0;
				while (total < fileSize) {
					read_size = fileSize - total;
					rd = genRead(fd, (u8 *)fileBase + total, read_size);
					if (rd <= 0)
						break;
					total += rd;
				}
				if (total != fileSize) {
					free(fileBase);
					fileBase = NULL;
					fileSize = 0;
				}
			} else {
				fileSize = 0;
			}
		}
		genClose(fd);
	}
	*fileBaseP = fileBase;
	*fileSizeP = fileSize;
	return fileSize;
}
//------------------------------
//endfunc loadExternalFile
//---------------------------------------------------------------------------
// loadExternalModule below will use the given path and attempt
// to load the indicated module. If the file is not
// found, or some error occurs in its reading,
// then the default internal module specified by the 2nd and 3rd
// arguments will be used, except if the base is NULL or the size
// is zero, in which case a value of 0 is returned. A value of
// 0 is also returned if loading of default module fails. But
// normally the value returned will be 1 for an internal default
// module, but 2 for an external module..
//---------------------------------------------------------------------------
static int loadExternalModule(char *modPath, void *defBase, int defSize)
{
	char filePath[MAX_PATH];
	int ext_OK, def_OK;  //Flags success for external and default module
	int dummy;
	DPRINTF("%s: looking for [%s]\n", __FUNCTION__, modPath);
	ext_OK = 0;
	def_OK = 0;
	getExternalFilePath(modPath, filePath);

	ext_OK = (SifLoadModule(filePath, 0, NULL) >= 0);
	if (!ext_OK) {
		DPRINTF("\tNot found!\n");
		if (defBase && defSize) {
			def_OK = SifExecModuleBuffer(defBase, defSize, 0, NULL, &dummy);
			DPRINTF("\tLoaded default embedded version: ID=%d, ret=%d\n", def_OK, dummy);
		}
	}
	if (ext_OK)
		return 2;
	if (def_OK)
		return 1;
	return 0;
}
//------------------------------
//endfunc loadExternalModule
//---------------------------------------------------------------------------
static void loadUsbDModule(void)
{
	int ret, ID __attribute__((unused));

	DPRINTF(" [USBD]:\n");
	if (!have_usbd) {
		ID = SifExecModuleBuffer(STORAGE_IRX(usbd_irx), 0, NULL, &ret);
		DPRINTF(" [USBD] ID=%d, ret=%d\n", ID, ret);
		have_usbd = (ID >= 0 && ret >= 0);
	}
}
//------------------------------
//endfunc loadUsbDModule
//---------------------------------------------------------------------------
static void waitForUsbMassBdmfsSettle(void)
{
	u64 ready_time;

	ready_time = Timer() + USB_MASS_BDMFS_SETTLE_MS;
	while (Timer() < ready_time) {
	}
}
//------------------------------
//endfunc waitForUsbMassBdmfsSettle
//---------------------------------------------------------------------------
static int pathUsesUsbMass(const char *path)
{
	if (path == NULL)
		return 0;
	if (!strncmp(path, "uLE:/", 5))
		return pathUsesUsbMass(LaunchElfDir);
	if (!strncmp(path, "mass", 4) && (path[4] == ':' || (path[4] >= '0' && path[4] <= '9' && path[5] == ':')))
		return 1;
	if (!strncmp(path, "usb", 3) && (path[3] == ':' || (path[3] >= '0' && path[3] <= '9' && path[4] == ':')))
		return 1;
	return 0;
}
//------------------------------
//endfunc pathUsesUsbMass
//---------------------------------------------------------------------------
#ifdef DS34
static void loadDs34Modules(void)
{
	DPRINTF("Loading DS34\n");
	if (!have_ds34 &&
	    loadExternalModule("DS34USB.IRX", &ds34usb_irx, size_ds34usb_irx) &&
	    loadExternalModule("DS34BT.IRX", &ds34bt_irx, size_ds34bt_irx))
		have_ds34 = 1;
}
//------------------------------
//endfunc loadDs34Modules
//---------------------------------------------------------------------------
void loadDs34InputModules(void)
{
	if (!have_ds34)
		showLoadingModulesMsg("ds34");

	ensureCoreIoStackReady();
	loadUsbDModule();
	loadDs34Modules();
}
//------------------------------
//endfunc loadDs34InputModules
//---------------------------------------------------------------------------
#endif
void loadUsbModules(void)
{
	int ret, ID __attribute__((unused));

	if (!have_usbd || !have_usb_mass)
		showLoadingModulesMsg("usb");

	ensureCoreIoStackReady();
	loadUsbDModule();

#ifdef EXFAT
	if (have_usbd && !have_usb_mass) {
		int loaded_ok = 1;
		/*
		 * EXFAT builds use the embedded BDM stack.
		 * There is no dedicated external override path in current config.
		 */
		if (!have_bdm) {
			ID = SifExecModuleBuffer(bdm_irx, size_bdm_irx, 0, NULL, &ret);
			DPRINTF(" [BDM] ID=%d, ret=%d\n", ID, ret);
			have_bdm = (ID >= 0 && ret >= 0);
		}
		if (!have_bdm)
			loaded_ok = 0;
		if (loaded_ok && !have_bdmfs) {
			ID = SifExecModuleBuffer(bdmfs_fatfs_irx, size_bdmfs_fatfs_irx, 0, NULL, &ret);
			DPRINTF(" [BDMFS_FATFS] ID=%d, ret=%d\n", ID, ret);
			have_bdmfs = (ID >= 0 && ret >= 0);
			if (have_bdmfs)
				waitForUsbMassBdmfsSettle();
		}
		if (!have_bdmfs)
			loaded_ok = 0;
		if (loaded_ok) {
			ID = SifExecModuleBuffer(usbmass_bd_irx, size_usbmass_bd_irx, 0, NULL, &ret);
			DPRINTF(" [USBMASS_BD] ID=%d, ret=%d\n", ID, ret);
			if (ID < 0 || ret < 0)
				loaded_ok = 0;
		}
		if (loaded_ok) {
			delay(3);
			USB_mass_loaded = 1;
			have_usb_mass = 1;
		}
	}
#else
	if (have_usbd && !have_usb_mass) {
		ID = SifExecModuleBuffer(usb_mass_irx, size_usb_mass_irx, 0, NULL, &ret);
		DPRINTF(" [USBMASS] ID=%d, ret=%d\n", ID, ret);
		if (ID >= 0 && ret >= 0) {
			delay(3);
			USB_mass_loaded = 1;  //internal embedded driver
			have_usb_mass = 1;
		}
	}
#endif

	if (USB_mass_loaded == 1)                       //if using the internal mass driver
		USB_mass_max_drives = USB_MASS_MAX_DRIVES;  //allow multiple drives
	else
		USB_mass_max_drives = 1;  //else allow only one mass drive

#ifdef DS34
	loadDs34Modules();
#endif
}
//------------------------------
//endfunc loadUsbModules
//---------------------------------------------------------------------------
static void loadKbdModules(void)
{
	if (pathUsesUsbMass(setting->usbkbd_file))
		loadUsbModules();
	if (!have_usbd || !have_ps2kbd)
		showLoadingModulesMsg("usbkbd");

	ensureCoreIoStackReady();
	loadUsbDModule();
	if ((have_usbd && !have_ps2kbd) && (loadExternalModule(setting->usbkbd_file, &ps2kbd_irx, size_ps2kbd_irx)))
		have_ps2kbd = 1;
}
//------------------------------
//endfunc loadKbdModules
//---------------------------------------------------------------------------
static void resetUsbMassScanState(void)
{
	USB_mass_scanned = 0;
	USB_mass_scan_time = 0;
	memset(USB_mass_ix, 0, sizeof(USB_mass_ix));
	USB_mass_ix[0] = '0';
}

static void resetUsbMassRuntimeState(void)
{
	USB_mass_loaded = 0;
	resetUsbMassScanState();
}

static void resetDriverStackLoadTracking(void)
{
	storage_driver_stack_mode = STORAGE_STACK_DEFAULT;
	block_storage_stack_mode = BLOCK_STACK_NONE;
#if defined(ETH) && defined(UDPFS)
	network_stack_mode = NETWORK_STACK_NONE;
#endif
}

#ifdef DS34
static void stopDs34Input(void)
{
	if (is_early_init)
		return;

	WaitSema(semRunning);
	isRunning = 0;
	SignalSema(semRunning);
	WaitSema(semFinish);
	ds34usb_reset();
	ds34bt_reset();
}
#endif

static void resetRuntimeDeviceState(int show_status)
{
#ifdef DS34
	stopDs34Input();
#endif
	if (show_status)
		showRebootingIopMsg();
	unmountAll();
	Reset();
#ifdef DS34
	loadDs34InputModules();
#endif
	setupPad();
	DPRINTF("Starting keyboard\n");
	startKbd();
}

#if defined(DVRP) && !defined(NO_IOP_RESET)
/* pcm720's psxrepart uses OSDCNF's PSX-specific RPC 0x2f. The SDK's
 * sceCdNoticeGameStart uses a different request and reply layout. */
static int enterPsxMode(void)
{
	extern int _CdCheckSCmd(int cmd), sCmdSemaId;
	extern SifRpcClientData_t clientSCmd;
	extern u8 sCmdSendBuff[], sCmdRecvBuff[];
	int result = -ETIMEDOUT;

	SifInitRpc(0);
	while (!SifIopReset("rom0:UDNL rom0:OSDCNF", 0)) {}
	while (!SifIopSync()) {}
	SifInitRpc(0);
	sceCdInit(SCECdINoD);
	for (int retry = 0; retry < 100; retry++) {
		if (_CdCheckSCmd(0x2f)) {
			memset(sCmdSendBuff, 0, 4);
			int rc = SifCallRpc(&clientSCmd, 0x2f, 0, sCmdSendBuff, 4, sCmdRecvBuff, 8, NULL, NULL);
			volatile u32 *reply = (volatile u32 *)UNCACHED_SEG(sCmdRecvBuff);
			if (rc >= 0 && reply[0] && !(reply[1] & 0x80)) result = 0;
			SignalSema(sCmdSemaId);
			if (!result) break;
		}
		DelayThread(100000);
	}
	sceCdInit(SCECdEXIT);
	return result;
}

/* Use ATAD alone for both sides of the boundary change. Never issue
 * DEV9OFF or IDLE against the old disk geometry after SETMAXLBA28. */
int resetPsxFormatIop(int reload)
{
	int result = 0;
	if (!console_is_PSX)
		return -ENODEV;
#ifdef DS34
	stopDs34Input();
#endif
	closeKeyboardIfOpened();
	stopConsoleServices();
	if (have_cdvd)
		sceCdInit(SCECdEXIT);
	fileXioExit();
	SifLoadFileExit();
	clearIopModuleState();
	if (!reload) {
		resetUsbHostControllerBeforeIopReset();
		result = enterPsxMode();
	}
	Reset();
	if (!result) {
		setupPowerOff();
		if (load_ps2hdd_stack(0)) {
			have_HDD_modules = 1;
			block_storage_stack_mode |= BLOCK_STACK_HDD;
			if (!loadDvrControl() || !loadDVRPHddModules())
				result = -EIO;
		} else {
			result = -EIO;
		}
	}
	if (!result && reload && (SifLoadModule("rom0:PFLASH", 0, NULL) < 0 ||
	                          SifLoadModule("rom0:PXFROMMAN", 0, NULL) < 0))
		result = -EIO;
	// A configured keyboard map can mount storage during initialization.
#ifdef DS34
	loadDs34InputModules();
#endif
	if (!setupPad() && !reload && !result)
		result = -EIO;
	clearPadPressState();
	return result;
}
#endif

void rebootIopAndReloadCoreStack(void)
{
	resetRuntimeDeviceState(TRUE);
}

void rebootIopAndReloadCoreStackSilent(void)
{
	resetRuntimeDeviceState(FALSE);
}

static int loadDeviceStackForPath(const char *path)
{
	if (path == NULL || path[0] == '\0')
		return 0;

	if (!strncmp(path, "mc", 2))
		return 1;
	if (!strncmp(path, "vmc", 3))
		return load_vmcman();
	if (!strncmp(path, "cdfs", 4)) {
		loadCdModules();
		return 1;
	}
#ifdef XFROM
	if (!strncmp(path, "xfrom", 5))
		return loadFlashModules();
#else
	if (!strncmp(path, "xfrom", 5))
		return 0;
#endif
#ifdef DVRP
	if (!strncmp(path, "dvr_hdd0:", 9))
		return loadDVRPHddModules();
#else
	if (!strncmp(path, "dvr_hdd0:", 9))
		return 0;
#endif
	if ((!strncmp(path, "hdd", 3) && path[3] >= '0' && path[3] <= '9' && path[4] == ':') ||
	    (!strncmp(path, "pfs", 3) && path[3] >= '0' && path[3] <= '9' && path[4] == ':'))
		return loadHddModules();
	if (!strncmp(path, "mass", 4) || !strncmp(path, "usb", 3)) {
		loadUsbModules();
		return (USB_mass_loaded != 0);
	}
#ifdef MMCE
	if (!strncmp(path, "mmce", 4))
		return loadMmceModules();
#else
	if (!strncmp(path, "mmce", 4))
		return 0;
#endif
#ifdef MX4SIO
	if (!strncmp(path, "mx4sio", 6))
		return loadMx4sioModules();
#else
	if (!strncmp(path, "mx4sio", 6))
		return 0;
#endif
#ifdef EXFAT
	if (!strncmp(path, "ata", 3))
		return loadAtaModules();
#else
	if (!strncmp(path, "ata", 3))
		return 0;
#endif
#ifdef ETH
	if (!strncmp(path, "host:", 5)) {
		initHOST();
		return 1;
	}
#else
	if (!strncmp(path, "host:", 5))
		return 0;
#endif
#ifdef UDPFS
	if (!strncmp(path, "udpfs:", 6))
		return load_udpfs();
#else
	if (!strncmp(path, "udpfs:", 6))
		return 0;
#endif

	return 1;
}

int rebootIopAndLoadDeviceStackForPath(const char *path)
{
#ifdef DS34
	stopDs34Input();
#endif
	closeKeyboardIfOpened();
	showRebootingIopMsg();
	unmountAll();
	Reset();
	setupPad();
	return loadDeviceStackForPath(path);
}

void ensureMemoryCardPortAccessible(int port)
{
#ifdef MX4SIO
	if (port == 1 && (storage_driver_stack_mode == STORAGE_STACK_MX4SIO || mx4sio_driver_running)) {
		DPRINTF("Switching from MX4SIO stack to mc1:, resetting IOP\n");
		resetRuntimeDeviceState(TRUE);
	}
#else
	(void)port;
#endif
}

static void switchStorageDriverStack(int target_mode)
{
#if defined(MMCE) || defined(MX4SIO)
	if (storage_driver_stack_mode == target_mode)
		return;

	if (storage_driver_stack_mode != STORAGE_STACK_DEFAULT) {
		DPRINTF("Switching storage driver stack (%d -> %d), resetting IOP\n", storage_driver_stack_mode, target_mode);
		resetRuntimeDeviceState(TRUE);
	}
#else
	(void)target_mode;
#endif
}

static void switchBlockStorageStack(int target_mode)
{
	if ((block_storage_stack_mode & target_mode) == target_mode)
		return;

#ifdef EXFAT
	/*
	 * ATA_BD + APA stack can coexist in one IOP session.
	 * Only force a reset for genuinely incompatible future stacks.
	 */
	if ((block_storage_stack_mode | target_mode) == (BLOCK_STACK_HDD | BLOCK_STACK_ATA)) {
		return;
	}
#endif

	if (block_storage_stack_mode != BLOCK_STACK_NONE) {
		DPRINTF("Switching block storage stack (%d -> %d), resetting IOP\n", block_storage_stack_mode, target_mode);
		resetRuntimeDeviceState(TRUE);
	}
}

#if defined(ETH) && defined(UDPFS)
static void switchNetworkStack(int target_mode)
{
	if (network_stack_mode == target_mode)
		return;

	if (network_stack_mode != NETWORK_STACK_NONE) {
		DPRINTF("Switching network stack (%d -> %d), resetting IOP\n", network_stack_mode, target_mode);
		resetRuntimeDeviceState(TRUE);
	}
	network_stack_mode = target_mode;
}
#endif

#ifdef DVRP
static void switchPsxHddDriverStack(int use_dvr_stack)
{
	if (!console_is_PSX)
		return;

	if (use_dvr_stack) {
		if (have_dvrfile)
			return;
		DPRINTF("Loading PSX DVR HDD stack without resetting IOP\n");
	} else {
		if (have_HDD_modules)
			return;
		if (!have_dvrdrv && !have_dvrfile)
			return;
		DPRINTF("Loading PSX APA HDD stack without resetting IOP\n");
	}
}
#endif

#ifdef MMCE
int loadMmceModules(void)
{
	int ret, id __attribute__((unused));

	if (!have_mmce || storage_driver_stack_mode != STORAGE_STACK_MMCE)
		showLoadingModulesMsg("mmce");

	ensureCoreIoStackReady();
	switchStorageDriverStack(STORAGE_STACK_MMCE);
	if (!have_mmce) {
		id = SifExecModuleBuffer(mmceman_irx, size_mmceman_irx, 0, NULL, &ret);
		DPRINTF(" [MMCE]: id=%d ret=%d\n", id, ret);
		have_mmce = (id >= 0 && ret >= 0);
	}
	if (have_mmce)
		storage_driver_stack_mode = STORAGE_STACK_MMCE;
	return have_mmce;
}
#endif

#ifdef MX4SIO
int loadMx4sioModules(void)
{
	int ret, id __attribute__((unused));

	if (!have_mx4sio || storage_driver_stack_mode != STORAGE_STACK_MX4SIO)
		showLoadingModulesMsg("mx4sio");

	ensureCoreIoStackReady();
	switchStorageDriverStack(STORAGE_STACK_MX4SIO);
#ifdef EXFAT
	if (!loadBdmCoreModules())
		return 0;
#else
	if (!have_usb_mass)
		loadUsbModules();
#endif
	if (!have_mx4sio) {
		id = SifExecModuleBuffer(mx4sio_bd_irx, size_mx4sio_bd_irx, 0, NULL, &ret);
		DPRINTF(" [MX4SIO_BD]: id=%d ret=%d\n", id, ret);
		/* Newer stacks can return non-negative resident statuses; treat those as success. */
		mx4sio_driver_running = (id >= 0 && ret >= 0);
		have_mx4sio = mx4sio_driver_running;
		if (have_mx4sio)
			resetUsbMassScanState();
	}
	if (have_mx4sio)
		storage_driver_stack_mode = STORAGE_STACK_MX4SIO;

	return have_mx4sio;
}
#endif

#ifdef EXFAT
static int loadBdmCoreModules(void)
{
	int ret, id __attribute__((unused));

	if (!have_bdm) {
		id = SifExecModuleBuffer(bdm_irx, size_bdm_irx, 0, NULL, &ret);
		DPRINTF(" [BDM]: id=%d ret=%d\n", id, ret);
		have_bdm = (id >= 0 && ret >= 0);
	}
	if (have_bdm && !have_bdmfs) {
		id = SifExecModuleBuffer(bdmfs_fatfs_irx, size_bdmfs_fatfs_irx, 0, NULL, &ret);
		DPRINTF(" [BDMFS_FATFS]: id=%d ret=%d\n", id, ret);
		have_bdmfs = (id >= 0 && ret >= 0);
	}

	return (have_bdm && have_bdmfs);
}

static void pauseAfterAtaBlockDriverLoad(void)
{
	/* Keep a brief settle window before loading/using APA stack modules. */
	sleep(1);
}

static int loadAtaBlockDriver(void)
{
	int ret, id __attribute__((unused));

	if (!loadBdmCoreModules()) {
		DPRINTF(" [ATA_BD]: skipping load because BDM core stack failed to initialize\n");
		return 0;
	}
	load_ps2dev9();
	if (!ps2dev9_loaded) {
		DPRINTF(" [ATA_BD]: skipping load because DEV9 failed to initialize\n");
		return 0;
	}
	if (!have_ata_bd) {
		id = SifExecModuleBuffer(STORAGE_IRX(ata_bd_irx), 0, NULL, &ret);
		DPRINTF(" [ATA_BD]: id=%d ret=%d\n", id, ret);
		have_ata_bd = (id >= 0 && ret >= 0);
		if (have_ata_bd)
			pauseAfterAtaBlockDriverLoad();
	}

	return have_ata_bd;
}

int loadAtaModules(void)
{
	int needs_feedback;

	if ((block_storage_stack_mode & BLOCK_STACK_ATA) &&
	    have_ata_bd && ps2dev9_loaded && have_bdm && have_bdmfs)
		return 1;

	needs_feedback = (!have_ata_bd ||
	                  !ps2dev9_loaded ||
	                  !have_bdm ||
	                  !have_bdmfs ||
	                  !(block_storage_stack_mode & BLOCK_STACK_ATA));
	if (needs_feedback)
		showLoadingModulesMsg("ata");

	switchBlockStorageStack(BLOCK_STACK_ATA);
	ensureCoreIoStackReady();
	setupPowerOff();
	loadAtaBlockDriver();
	if (have_ata_bd) {
		prepareDev9Poweroff();
		block_storage_stack_mode |= BLOCK_STACK_ATA;
	}
	return have_ata_bd;
}
#endif

void loadHdlInfoModule(void)
{
	int ret, ID __attribute__((unused));

	if (!have_hdl_info) {
		drawMsg(LNG(Loading_HDL_Info_Module));
		ID = SifExecModuleBuffer(hdl_info_irx, size_hdl_info_irx, 0, NULL, &ret);
		DPRINTF(" [HDL_INFO]: ID=%d, ret=%d\n", ID, ret);
		ret = Hdl_Info_BindRpc();
		have_hdl_info = 1;
	}
}
//------------------------------
//endfunc loadHdlInfoModule
//---------------------------------------------------------------------------
// CDVDFSV can report POFFRDY together with command completion, which the
// normal poweroff.irx callback may miss. Neither callback may touch storage.
static void requestPowerOff(void *arg)
{
	(void)arg;
	powerRequested = 1;
}

static void onCdPowerCommand(void *packet, void *arg)
{
	(void)packet;
	requestPowerOff(arg);
}

void closeAllAndPoweroff(void)
{
	u32 status = 0;
	int retry;

	if (!is_early_init)
		drawPowerOffMessage();
	waitForHddUsageProbe();

	if (ps2dev9_loaded) {
		if (have_ps2fs)
			fileXioDevctl("pfs:", PDIOC_CLOSEALL, NULL, 0, NULL, 0);
#ifdef DVRP
		if (have_dvrfile)
			fileXioDevctl("dvr_pfs:", PDIOC_CLOSEALL, NULL, 0, NULL, 0);
#endif
		idleDev9StorageForPoweroff();
	}

	// mass: may include ATA under BDM, so stop it while DEV9 is still on.
	stopUsbMassForPoweroff();
	if (ps2dev9_loaded) {
		for (retry = 0; retry < 100; retry++) {
			if (fileXioDevctl("dev9x:", DDIOC_OFF, NULL, 0, NULL, 0) >= 0)
				break;
		}
	}

	if (powerRpcReady)
		poweroffShutdown();
	else if (psxPowerHandler && (!sceCdPowerOff(&status) || status != 0))
		DPRINTF(" [POWEROFF]: CDVD shutdown failed (status=%u)\n", (unsigned)status);
}

void pollPowerOff(void)
{
	if (hddFormatInProgress())
		return;
	if ((powerRpcReady || psxPowerHandler) && (psxRemotePowerPressed() || powerRequested)) {
		powerRequested = 0;
#ifdef FTP_SERVER
		if (ftpRequestPowerOff())
			return;
#endif
		closeAllAndPoweroff();
	}
}

void stopConsoleServices(void)
{
	pollPowerOff();
	psxRemoteStop();
	if (psxPowerHandler) {
		sceSifRemoveCmdHandler(CD_POWER_COMMAND);
		psxPowerHandler = 0;
	}
	if (powerRpcReady) {
		poweroffSetCallback(NULL, NULL);
		powerRpcReady = 0;
	}
}

static int waitForRpcServer(int server, int attempts)
{
	SifRpcClientData_t client __attribute__((aligned(64))) = {0};

	while (attempts-- > 0) {
		if (sceSifBindRpc(&client, server, 0) >= 0 && client.server != NULL)
			return 1;
		if (attempts)
			DelayThread(1000);
	}
	return 0;
}

int setupPowerOff(void)
{
	int id, ret = -1;
	ee_thread_status_t ui;
	int thread;

	if (powerRpcReady)
		return 1;

	if (console_is_PSX && !psxPowerHandler) {
		u32 status = 0;

		// loadCoreCdvdModule has already initialized CDVD. Restore front-panel
		// operation before any DVR drivers start, even on a memory card boot.
		sceSifAddCmdHandler(CD_POWER_COMMAND, onCdPowerCommand, NULL);
		psxPowerHandler = 1;
		if (!sceCdNoticeGameStart(0, &status) || status != 0)
			DPRINTF(" [POWEROFF]: DESR game-mode reset failed (status=%u)\n", (unsigned)status);
	}

	// Reuse a resident service. poweroffInit waits forever for a missing server.
	if (!waitForRpcServer(PWROFF_IRX, 1)) {
		id = SifExecModuleBuffer(poweroff_irx, size_poweroff_irx, 0, NULL, &ret);
		DPRINTF(" [POWEROFF]: ID=%d, ret=%d\n", id, ret);
		if (id < 0 || ret != 0 || !waitForRpcServer(PWROFF_IRX, 50))
			return psxPowerHandler;
	}
	if (poweroffInit() < 0)
		return psxPowerHandler;
	poweroffSetCallback(requestPowerOff, NULL);
	powerRpcReady = 1;

	// The RPC thread must preempt a menu busy-waiting for vsync.
	thread = GetThreadId();
	if (ReferThreadStatus(thread, &ui) < 0 || ui.current_priority < 2) {
		if (ChangeThreadPriority(thread, 2) < 0)
			return 1;
		ui.current_priority = 2;
	}
	if (ui.current_priority <= POWEROFF_THREAD_PRIORITY)
		poweroffChangeThreadPriority(ui.current_priority - 1);
	return 1;
}
//------------------------------
//endfunc setupPowerOff
//---------------------------------------------------------------------------
int loadHddModules(void)
{
#ifdef DVRP
	switchPsxHddDriverStack(0);
#endif
	if ((block_storage_stack_mode & BLOCK_STACK_HDD) && have_HDD_modules)
		return 1;

	switchBlockStorageStack(BLOCK_STACK_HDD);
	ensureCoreIoStackReady();
	if (!have_HDD_modules) {
		showLoadingModulesMsg("hdd");
		setupPowerOff();
		load_ps2hdd_stack(1);  //also loads ps2hdd & ps2fs
		have_HDD_modules = (have_ps2hdd && have_ps2fs);
		if (!have_HDD_modules) {
			DPRINTF(" [HDD]: stack incomplete (HDD=%d FS=%d)\n",
			        have_ps2hdd, have_ps2fs);
		}
	}
	if (have_HDD_modules)
		block_storage_stack_mode |= BLOCK_STACK_HDD;
	return have_HDD_modules;
}
//------------------------------
//endfunc loadHddModules
//---------------------------------------------------------------------------
#ifdef XFROM
int loadFlashModules(void)
{
	if (!console_is_PSX)
		return 0;
	if (have_Flash_modules)
		return 1;
	ensureCoreIoStackReady();
	showLoadingModulesMsg("flash");
	load_ps2dev9();
	setupPowerOff();
	have_Flash_modules = ps2dev9_loaded && load_pflash();
	return have_Flash_modules;
}
//------------------------------
//endfunc loadFlashModules
//---------------------------------------------------------------------------
#endif
#ifdef DVRP
int loadDVRPHddModules(void)
{
	int id, ret = -1;

	// Bring up hdd0: and record the APA/PFS stack before accessing DVR files.
	if (!console_is_PSX || !loadHddModules())
		return 0;
	if (have_dvrfile)
		return 1;

	switchPsxHddDriverStack(1);
	showLoadingModulesMsg("dvr_hdd");
	if (!loadDvrDriver())
		return 0;
	id = SifExecModuleBuffer(dvrfile_irx, size_dvrfile_irx, 0, NULL, &ret);
	DPRINTF(" [DVRFILE]: ID=%d, ret=%d\n", id, ret);
	have_dvrfile = (id >= 0 && ret >= 0 && ret != 1);
	return have_dvrfile;
}
//------------------------------
//endfunc loadDVRPHddModules
//---------------------------------------------------------------------------
#endif


// Load Network modules by EP (modified by RA)
//------------------------------
#ifdef ETH
void loadNetModules(void)
{
	ensureCoreIoStackReady();
	if (!have_ps2netfs) {
		showLoadingModulesMsg("ps2net");

		getIpConfig();  //RA NB: I always get that info, early in init
		//             //But sometimes it is useful to do it again (HDD)
		// Also, my module checking makes some other tests redundant
		load_ps2netfs();  // loads ps2netfs from internal buffer
	}
}
#endif
//------------------------------
//endfunc loadNetModules
//---------------------------------------------------------------------------
int reloadNetworkModulesIfNeeded(void)
{
	// Both stacks read their settings at module startup. Compare against
	// what the running driver received, even if saving switched devices.
#ifdef UDPFS
	if (have_udpfs_ministack && strcmp(active_udpfs_ip, ip)) {
#ifdef NO_IOP_RESET
		return 0;
#else
		resetRuntimeDeviceState(TRUE);
		return load_udpfs();
#endif
	}
#endif
#ifdef ETH
	if (have_ps2smap && memcmp(active_smap_config, if_conf, sizeof(if_conf))) {
#ifdef NO_IOP_RESET
		return 0;
#else
		int restore_host = have_ps2host;
		int restore_netfs = have_ps2netfs;

		resetRuntimeDeviceState(TRUE);
		if (restore_host)
			load_ps2host();
		if (restore_netfs)
			loadNetModules();
		if (!restore_host && !restore_netfs)
			load_ps2ip();
		return have_ps2smap && (!restore_host || have_ps2host) &&
		       (!restore_netfs || have_ps2netfs);
#endif
	}
#endif
	return 1;
}
//---------------------------------------------------------------------------
void startKbd(void)
{
	int kbd_fd;
	void *mapBase;
	int mapSize;

	DPRINTF("Entering startKbd()\r\n");
	if (!setting->usbkbd_used || ps2kbd_opened)
		return;

	loadKbdModules();
	if (!have_ps2kbd)
		return;

	PS2KbdInit();
	ps2kbd_opened = 1;
	if (setting->kbdmap_file[0]) {
		if (pathUsesUsbMass(setting->kbdmap_file))
			loadUsbModules();
		if ((kbd_fd = fileXioOpen(PS2KBD_DEVFILE, FIO_O_RDONLY, 0)) >= 0) {
			DPRINTF("kbd_fd=%d; Loading Kbd map file \"%s\"\r\n", kbd_fd, setting->kbdmap_file);
			if (loadExternalFile(setting->kbdmap_file, &mapBase, &mapSize)) {
				if (mapSize == 0x600) {
					fileXioIoctl(kbd_fd, PS2KBD_IOCTL_SETKEYMAP, mapBase);
					fileXioIoctl(kbd_fd, PS2KBD_IOCTL_SETSPECIALMAP, mapBase + 0x300);
					fileXioIoctl(kbd_fd, PS2KBD_IOCTL_SETCTRLMAP, mapBase + 0x400);
					fileXioIoctl(kbd_fd, PS2KBD_IOCTL_SETALTMAP, mapBase + 0x500);
				}
				DPRINTF("Freeing buffer after setting Kbd maps\r\n");
				free(mapBase);
			}
			fileXioClose(kbd_fd);
		}
	}
}
//------------------------------
//endfunc startKbd
//---------------------------------------------------------------------------
int ensureUsbKeyboardReady(void)
{
	startKbd();
	return ps2kbd_opened;
}
//------------------------------
//endfunc ensureUsbKeyboardReady
//---------------------------------------------------------------------------
static void clearIopModuleState(void)
{
	have_basic_modules = 0;
	have_filexio_ready = 0;
	have_mc_rpc_ready = 0;
	have_cdvd = 0;
	have_usbd = 0;
	have_usb_mass = 0;
#ifdef DS34
	have_ds34 = 0;
#endif
	have_ps2smap = 0;
	have_ps2host = 0;
	have_ps2ip = 0;
	have_ps2netfs = 0;
#ifdef UDPFS
	have_udpfs_smap = 0;
	have_udpfs_ministack = 0;
	have_udpfs_ioman = 0;
#endif
	have_vmcman = 0;
	have_ps2kbd = 0;
	have_hdl_info = 0;
	have_HDD_modules = 0;
	have_ps2hdd = 0;
	have_ps2fs = 0;
#ifdef EXFAT
	have_bdm = 0;
	have_bdmfs = 0;
	have_ata_bd = 0;
#endif
#ifdef MMCE
	have_mmce = 0;
#endif
#ifdef MX4SIO
	have_mx4sio = 0;
	mx4sio_driver_running = 0;
#endif
	resetDriverStackLoadTracking();
	ps2dev9_loaded = 0;
	powerRpcReady = 0;
	ps2kbd_opened = 0;
#ifdef XFROM
	have_Flash_modules = 0;
	extflash_loaded = 0;
	xfromman_loaded = 0;
	xfromserv_loaded = 0;
#endif
	have_secrsif = 0;
	have_exploit_signer_iop = 0;
#if defined(DVRP) || !defined(EXFAT)
	have_ps2atad = 0;
#endif
#ifdef DVRP
	have_dvrdrv = 0;
	have_dvrfile = 0;
	have_dvrmisc = 0;
	have_rmmanx = 0;
#endif
	resetUsbMassRuntimeState();
	invalidatePartitionCaches();
}
//------------------------------
//endfunc clearIopModuleState
//---------------------------------------------------------------------------
// reboot IOP (original source by Hermes in BOOT.c - cogswaploader)
// dlanor: but changed now, as the original was badly bugged
void Reset()
{
#ifndef NO_IOP_RESET
	stopConsoleServices();
	resetUsbHostControllerBeforeIopReset();
	SifInitRpc(0);
	while (!SifIopReset("", 0)) {
	};
	while (!SifIopSync()) {
	};
	SifInitRpc(0);
#endif
	SifLoadFileInit();
	initsbv_patches();

	clearIopModuleState();

#ifdef POWERPC_UART
int i, d;
    i = SifExecModuleBuffer(&ppctty_irx, size_ppctty_irx, 0, NULL, &d);
    DPRINTF(" [PPCTTY]: id=%d, ret=%d\n", i, d);
#endif

#ifdef UDPTTY
	// UDPTTY uses the direct SMAP stack, which conflicts with FTP's NetMan.
	if (!ftpSessionActive()) {
		int id __attribute__((unused)), result;
		load_ps2ip();
		id = SifExecModuleBuffer(udptty_irx, size_udptty_irx, 0, NULL, &result);
		DPRINTF(" [UDPTTY]: id=%d, ret=%d\n", id, result);
	}
#endif
	ensureCoreIoStackReady();
	iop_reset_generation++;
	DPRINTF("RESET FINISHED\n");
	//	setupPad();
}
//------------------------------
//endfunc Reset
