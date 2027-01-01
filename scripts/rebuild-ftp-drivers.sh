#!/bin/sh
# Recreate the optional FTP storage images from a local R3LaunchELF checkout.
# Run with PS2SDK and PS2SDKSRC set, using the same toolchain as wLE-R3Z.
set -eu
revision=b0e683efd9f6a18708b2c9152dd4e251125f8c1e
repo=${1:?Usage: sh scripts/rebuild-ftp-drivers.sh /path/to/R3LaunchELF}
dest=$(cd "$(dirname "$0")/../iop/__precompiled" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
git -C "$repo" archive "$revision" iop/Rules.make iop/usbd-ra iop/vmcman iop/ata_bd iop/ps2hdd_osd include > "$work/source.tar"
cd "$work"
tar -xf source.tar

: "${PS2SDK:?Please set PS2SDK to your PS2SDK installation}"
: "${PS2SDKSRC:?Please set PS2SDKSRC to your PS2SDK source tree}"
# Run inside a clean archive of R3LaunchELF.
out="$PWD/out"
mkdir -p "$out"
make -C iop/usbd-ra -f - <<'MAKE'
IOP_SRC_DIR := src/
IOP_BIN := usbd.irx
IOP_OBJS := exports.o hcd.o hub.o interface.o mem.o usbd.o usbio.o driver.o imports.o
IOP_INCS := -Isrc -Iinclude
IOP_CFLAGS := -DMINI_DRIVER -DUSE_GP_REGISTER=0
all: $(IOP_BIN)
include $(PS2SDK)/Defs.make
include ../Rules.make
MAKE
make -C iop/vmcman -f - PS2SDK="$PS2SDKSRC" IOP_OBJS_DIR="$out/mcman_obj/" IOP_BIN_DIR="$out/" IOP_BIN="$out/mcman.irx" <<'MAKE'
IOP_OBJS := exports.o main.o mcdev.o mcsio2.o ps2mc_fio.o ps1mc_fio.o imports.o
IOP_IMPORT_INCS := cdvd/cdvdman debug/sior security/secrman sio/sio2man system/intrman system/ioman system/loadcore system/modload system/stdio system/sysclib system/threadman system/timrman
IOP_CFLAGS := -DBUILDING_XMCMAN
include $(PS2SDKSRC)/Defs.make
include $(PS2SDKSRC)/iop/Rules.bin.make
include $(PS2SDKSRC)/iop/Rules.make
include $(PS2SDKSRC)/iop/Rules.release
MAKE
make -C iop/ata_bd PS2SDK="$PS2SDKSRC" IOP_OBJS_DIR="$out/ata_obj/" IOP_BIN_DIR="$out/" IOP_BIN="$out/ata_bd.irx"
make -C iop/ps2hdd_osd
cp iop/usbd-ra/usbd.irx "$out/"
cp iop/ps2hdd_osd/ps2hdd-osd.irx "$out/ps2hdd.irx"
for driver in usbd mcman ata_bd ps2hdd; do
    cp "$out/$driver.irx" "$dest/ftp_$driver.irx"
done
