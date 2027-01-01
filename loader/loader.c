//--------------------------------------------------------------
// File name: loader.c
//--------------------------------------------------------------
// Reduced embedded loader for wLaunchELF R3Z.
// Based on the OSDMenu embeddable loader design, with wLE-specific
// argv handoff and without GSM, PATINFO, title ID, or CNF support.

#include "tamtypes.h"
#include "kernel.h"
#include "iopcontrol.h"
#include "sifrpc.h"
#include "loadfile.h"
#include "string.h"
#include "errno.h"
#include <elf.h>
#include <stddef.h>
#include <ps2sdkapi.h>

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <hdd-ioctl.h>

#define USER_MEM_START_ADDR 0x100000
#define PFS_MOUNTPOINT_COUNT 4
#define DISC_MAX_ARGS 16

enum dev9_cleanup_mode {
	DEV9_CLEANUP_NONE = 0,
	DEV9_CLEANUP_HDD,
	DEV9_CLEANUP_ALL
};

void _libcglue_init(void)
{
}

void _libcglue_deinit(void)
{
}

void _libcglue_args_parse(int argc, char **argv)
{
	(void)argc;
	(void)argv;
}

void _libcglue_timezone_update(void)
{
}

void _libcglue_rtc_update(void)
{
}

DISABLE_PATCHED_FUNCTIONS();
DISABLE_EXTRA_TIMERS_FUNCTIONS();
PS2_DISABLE_AUTOSTART_PTHREAD();

static int parseHex8(const char *text, u32 *value)
{
	u32 out;
	int i;

	if (text == NULL || value == NULL)
		return -EINVAL;

	out = 0;
	for (i = 0; i < 8; i++) {
		char c = text[i];
		u32 digit;

		if (c >= '0' && c <= '9')
			digit = c - '0';
		else if (c >= 'A' && c <= 'F')
			digit = c - 'A' + 10;
		else if (c >= 'a' && c <= 'f')
			digit = c - 'a' + 10;
		else
			return -EINVAL;

		out = (out << 4) | digit;
	}

	*value = out;
	return 0;
}

static int parseMemPath(const char *path, u32 *addr, u32 *size)
{
	if (path == NULL || strncmp(path, "mem:", 4) != 0)
		return -EINVAL;
	if (parseHex8(path + 4, addr) < 0)
		return -EINVAL;
	if (path[12] != ':')
		return -EINVAL;
	if (parseHex8(path + 13, size) < 0)
		return -EINVAL;
	return 0;
}

extern u8 loaderEnd[], discStubStart[], discStubEnd[];
extern void discExec(void *arg) __attribute__((noreturn));

static void clearUserMem(u32 start)
{
	u32 addr, end;

	end = GetMemorySize();
	for (addr = start; addr < end; addr += 64) {
		asm volatile(
		    "\tsq $0, 0(%0) \n"
		    "\tsq $0, 16(%0) \n"
		    "\tsq $0, 32(%0) \n"
		    "\tsq $0, 48(%0) \n" ::"r"(addr) : "memory");
	}
}

static void clearUserMemPreserving(u32 preserve_addr, u32 preserve_size)
{
	u32 end, preserve_end;

	end = GetMemorySize();
	if (preserve_addr < USER_MEM_START_ADDR || preserve_addr >= end || preserve_size == 0) {
		clearUserMem(USER_MEM_START_ADDR);
		return;
	}

	preserve_end = preserve_addr + preserve_size;
	if (preserve_end < preserve_addr || preserve_end > end)
		preserve_end = end;

	if (preserve_addr > USER_MEM_START_ADDR)
		memset((void *)USER_MEM_START_ADDR, 0, preserve_addr - USER_MEM_START_ADDR);
	if (preserve_end < end)
		memset((void *)preserve_end, 0, end - preserve_end);
}

static void cleanupDev9ForLaunch(int mode)
{
	char pfs_dev[] = "pfs0:";
	int i;

	if (mode == DEV9_CLEANUP_NONE)
		return;

	fileXioDevctl("pfs:", PDIOC_CLOSEALL, NULL, 0, NULL, 0);
	for (i = 0; i < PFS_MOUNTPOINT_COUNT; i++) {
		pfs_dev[3] = '0' + i;
		fileXioSync(pfs_dev, FXIO_WAIT);
		fileXioUmount(pfs_dev);
	}

	fileXioDevctl("hdd0:", HDIOC_IDLEIMM, NULL, 0, NULL, 0);
	fileXioDevctl("hdd1:", HDIOC_IDLEIMM, NULL, 0, NULL, 0);

	if (mode == DEV9_CLEANUP_ALL)
		fileXioDevctl("dev9x:", DDIOC_OFF, NULL, 0, NULL, 0);
}

static int loadELFImage(u32 elf_addr, u32 *entry)
{
	Elf32_Ehdr *eh;
	Elf32_Phdr *ph;
	void *src;
	int i;

	if (entry == NULL)
		return -EINVAL;

	eh = (Elf32_Ehdr *)elf_addr;
	if (memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0)
		return -ENOEXEC;
	if ((eh->e_type != ET_EXEC) && (eh->e_type != ET_DYN))
		return -ENOEXEC;
	if (eh->e_machine != EM_MIPS)
		return -ENOEXEC;
	if (eh->e_entry == 0 || (eh->e_entry & 0x3) != 0)
		return -ENOEXEC;

	ph = (Elf32_Phdr *)(elf_addr + eh->e_phoff);
	for (i = 0; i < eh->e_phnum; i++) {
		if (ph[i].p_type != PT_LOAD)
			continue;

		src = (void *)(elf_addr + ph[i].p_offset);
		memcpy((void *)ph[i].p_vaddr, src, ph[i].p_filesz);
		if (ph[i].p_memsz > ph[i].p_filesz)
			memset((void *)(ph[i].p_vaddr + ph[i].p_filesz), 0, ph[i].p_memsz - ph[i].p_filesz);
	}

	*entry = eh->e_entry;
	FlushCache(0);
	FlushCache(2);
	return 0;
}

static void resetIOP(void)
{
	while (!SifIopReset("", 0)) {
	}
	while (!SifIopSync()) {
	}
	SifInitRpc(0);
}

static int loadEmbeddedPayload(char *elf_path, int argc, char *argv[], int reset_iop, int dev9_cleanup)
{
	u32 elf_addr, elf_size, entry;
	int ret;

	ret = parseMemPath(elf_path, &elf_addr, &elf_size);
	if (ret < 0)
		return ret;
	if (elf_addr < USER_MEM_START_ADDR || elf_size == 0)
		return -EINVAL;

	clearUserMemPreserving(elf_addr, elf_size);

	cleanupDev9ForLaunch(dev9_cleanup);

	if (reset_iop)
		resetIOP();

	ret = loadELFImage(elf_addr, &entry);
	if (ret < 0) {
		entry = USER_MEM_START_ADDR;
		memcpy((void *)entry, (void *)elf_addr, elf_size);
		FlushCache(0);
		FlushCache(2);
	}

	SifExitRpc();
	ExecPS2((void *)entry, NULL, argc, argv);
	return 0;
}

// ExecPS2 preserves the caller's thread ID. Some retail games wake thread 1
// explicitly. Keep the arguments outside both the loader and its stack.
struct disc_exec_args {
	void *entry;
	void *gp;
	int argc;
	char *argv[DISC_MAX_ARGS + 1];
	char strings[4096];
};
_Static_assert(offsetof(struct disc_exec_args, argv) == 12, "disc_exec.S argument layout");

static struct disc_exec_args discArgs __attribute__((section(".disc_args")));
static u8 discThreadStack[2048] __attribute__((aligned(16)));

static int startDiscThread(void)
{
	ee_thread_status_t status = {0};
	ee_thread_t thread = {0};
	int reserved[MAX_THREADS];
	int count = 0, tid, ret;

	tid = GetThreadId();
	if (tid <= 0)
		return -EAGAIN;
	if (tid == 1)
		discExec(&discArgs);

	if (ReferThreadStatus(1, &status) >= 0 && status.status != 0) {
		if (status.status != THS_DORMANT && TerminateThread(1) < 0)
			return -EBUSY;
		if (DeleteThread(1) < 0)
			return -EBUSY;
	}

	thread.func = discExec;
	thread.stack = discThreadStack;
	thread.stack_size = sizeof(discThreadStack);
	thread.gp_reg = &_gp;
	thread.initial_priority = 0;

	// Hold other IDs temporarily so the kernel cannot keep reissuing one ID.
	do {
		tid = CreateThread(&thread);
		if (tid <= 1)
			break;
		reserved[count++] = tid;
	} while (count < MAX_THREADS);
	while (count > 0)
		DeleteThread(reserved[--count]);
	if (tid != 1)
		return tid < 0 ? tid : -EAGAIN;

	ret = StartThread(1, &discArgs);
	if (ret < 0) {
		DeleteThread(1);
		return ret;
	}
	ExitDeleteThread();
	__builtin_unreachable();
}

static int launchDisc(const t_ExecData *elf, int argc, char *argv[])
{
	size_t used = 0;
	int i;

	if (argc < 1 || argc > DISC_MAX_ARGS)
		return -E2BIG;
	discArgs.entry = (void *)elf->epc;
	discArgs.gp = (void *)elf->gp;
	discArgs.argc = argc;
	for (i = 0; i < argc; i++) {
		size_t len = strlen(argv[i]) + 1;
		if (len > sizeof(discArgs.strings) - used)
			return -E2BIG;
		discArgs.argv[i] = memcpy(discArgs.strings + used, argv[i], len);
		used += len;
	}
	discArgs.argv[argc] = NULL;

	memcpy((void *)discExec, discStubStart, discStubEnd - discStubStart);
	FlushCache(0);
	FlushCache(2);
	return startDiscThread();
}

static int loadFilePayload(char *elf_path, int argc, char *argv[], int reset_iop, int dev9_cleanup)
{
	static t_ExecData elfdata;
	int disc = !strncmp(elf_path, "cdrom", 5) || !strncmp(elf_path, "cdfs", 4);
	int ret;

	// Clean reserved RAM above the loader before loading any game segments.
	clearUserMem(disc ? (u32)loaderEnd : USER_MEM_START_ADDR);
	FlushCache(0);

	memset(&elfdata, 0, sizeof(elfdata));
	SifLoadFileInit();
	ret = SifLoadElf(elf_path, &elfdata);
	if (ret != 0 || elfdata.epc == 0)
		ret = SifLoadElfEncrypted(elf_path, &elfdata);
	SifLoadFileExit();

	if (ret != 0 || elfdata.epc == 0 || (elfdata.epc & 0x3) != 0)
		return -ENOENT;

	FlushCache(0);
	FlushCache(2);

	cleanupDev9ForLaunch(dev9_cleanup);

	if (reset_iop)
		resetIOP();

	SifExitRpc();
	if (disc)
		return launchDisc(&elfdata, argc, argv);
	ExecPS2((void *)elfdata.epc, (void *)elfdata.gp, argc, argv);
	return 0;
}

int main(int argc, char *argv[])
{
	char *elf_path;
	int reset_iop, skip_argv0, dev9_cleanup;

	if (argc < 1)
		return -EINVAL;

	SifInitRpc(0);
	fileXioInit();

	elf_path = NULL;
	reset_iop = 0;
	skip_argv0 = 0;
	dev9_cleanup = DEV9_CLEANUP_NONE;

	if (argc > 0 && !strncmp(argv[argc - 1], "-la=", 4)) {
		char *flags;
		int i;

		/* R: reset IOP, E: memory ELF path, A: skip argv0, H/N/D: DEV9 cleanup. */
		flags = argv[argc - 1] + 4;
		for (i = 0; flags[i] != '\0'; i++) {
			switch (flags[i]) {
			case 'R':
				reset_iop = 1;
				break;
			case 'E':
				if (argc < 2)
					return -EINVAL;
				elf_path = argv[argc - 2];
				argc--;
				break;
			case 'A':
				skip_argv0 = 1;
				break;
			case 'H':
				dev9_cleanup = DEV9_CLEANUP_ALL;
				break;
			case 'N':
				dev9_cleanup = DEV9_CLEANUP_HDD;
				break;
			case 'D':
				dev9_cleanup = DEV9_CLEANUP_NONE;
				break;
			default:
				break;
			}
		}
		argc--;
	}

	if (elf_path == NULL)
		elf_path = argv[0];

	if (skip_argv0) {
		if (argc < 1)
			return -EINVAL;
		argc--;
		argv = &argv[1];
	}

	if (!strncmp(elf_path, "mem:", 4))
		return loadEmbeddedPayload(elf_path, argc, argv, reset_iop, dev9_cleanup);

	return loadFilePayload(elf_path, argc, argv, reset_iop, dev9_cleanup);
}

//--------------------------------------------------------------
// End of file: loader.c
//--------------------------------------------------------------
