/* OSDMenu 1.4-style final disc handoff. Copied to discExec before use.
 * Only local branches and absolute linker symbols are safe here. The wipe
 * includes our stack, so no stack accesses or library calls are possible. */
#include <syscallnr.h>

	.section .disc_stub,"ax",@progbits
	.set noreorder
	.set noat
	move  $16, $4

	.macro wipe
1:
	sq    $0, 0($8)
	sq    $0, 16($8)
	sq    $0, 32($8)
	sq    $0, 48($8)
	addiu $8, $8, 64
	bne   $8, $9, 1b
	nop
	.endm

	li    $8, 0x80000
	la    $9, discExec
	wipe
	la    $8, loaderStart
	la    $9, loaderEnd
	wipe

	move  $4, $0                  /* Write back data cache */
	li    $3, __NR_FlushCache
	syscall
	li    $4, 2                   /* Invalidate instruction cache */
	li    $3, __NR_FlushCache
	syscall

	/* struct disc_exec_args */
	lw    $4, 0($16)
	lw    $5, 4($16)
	lw    $6, 8($16)
	addiu $7, $16, 12
	li    $3, __NR__ExecPS2
	syscall
	break                         /* No loader to return to */
