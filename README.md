# __wLaunchELF_R3Z__

wLaunchELF, formerly known as uLaunchELF, also known as wLE or uLE (abbreviated), is an open source file manager and executable launcher for the Playstation 2 console based off of the original LaunchELF. It contains many different features, including a text editor, hard drive manager, as well as network support, and much more.

## Supported devices:
| Device | Description | Visibility |
|---|---|---|
| __mc:/__ | Memory Cards | Always |
| __usb:/__ | Fat/exFAT (BDM) USB | Always |
| __mmce:/__[^1] | Multi Purpose Memory Card Emulator IE SD2PSX, PSxMemCard Gen2 or MemCard Pro 2. | Always |
| __mx4sio:/__[^1] | SD card interface over memory card port. | Always |
| __hdd:/__[^2] | APA formatted internal HDD | Hidden on deckard |
| __ata:/__[^2] | BDM hard drive, exFAT for now till more are supported | Hiddon on deckard |
| __xfrom0:/__ | PSX DESR-XXXX flash storage | Hidden on non-PSX |
| __dvr_hdd0:/__ | PSX DESR-XXXX digital video recorder hdd partition/side | Hidden on non-PSX |
| __cdfs:/__ | CD/DVD File System | Always |
| __udpfs:/__ | Network interface used with [PCM720s UDPFSD Server](https://github.com/pcm720/udpfsd) | Always |

Drivers load on demand for maximum compatibility and initial boot speed.

UDPFS uses a [source-built SMAP driver](iop/udpfs_smap/ORIGIN.md) that preserves the final byte of odd-length network reads.

In **Network Settings**, Save writes `IPCONFIG.DAT` and applies the changes immediately. Return or Triangle applies edits for the current session only. If a running network driver needs new settings, wLE-R3Z resets the IOP and restarts networking. This interrupts active transfers and unmounts partitions and virtual memory cards. UDPFS uses only the IP address. The optional Ethernet stack also uses the netmask and gateway.

[^1]: MMCE and MX4SIO will incure an IOP reboot as the 2 are incompatible.

[^2]: Dual HDD/ATA support is built in for future development.

## Features:
- LoadBOOTer MC Exploit installer, supports Retail PS2/PSX and DEX(DTL-HXXXXX)
- [Bind any ELF to memory card](#Bind-ELF-to-Memory-Card-as-exploit-update), just provide PS2KEYS.dat (kelftool no longer needed on pc)
- RetroGem Game ID for [PIXEL FX RetroGem](https://www.pixelfx.co/hdmi-retro-gem)
- Supports launching disc images via Neutrino, POPStarter and Ember
- Writes to history file for disc launches for mmce vmc change
- Applies deckard disc patches
- X/0 applied per region if no config file is found so O is only default for Japan
- Keyboard layout choices: QWERTY, DVORAK, AZERTY, QWERTZ, ABNT, ABC
- Language built: English, Spanish, Italian, French, German, Polish, Portuguese, Portuguese Brazilian, Hungarian
- All config options exposed in gui
- HDD/ATA drives hidden for deckard ps2 (SCPH-75K+)
- Xfrom/dvr_hdd0 hidden from non-PSX consoles
- On PSX DESR consoles, press Power on the front panel or remote to shut down from wLE-R3Z, even when booted from a memory card or USB. The top status line shows **Powering off...** before storage shuts down.
- Both R3Z builds support the built-in PSX DESR infrared receiver in remote modes 1, 2 and 3. Enter confirms and Return cancels. Cross/Back and Circle follow the controller's Pad mapping setting. View acts as Square and Option acts as Triangle.
- Dual hdd support
- multi-usb support
- HDD Manager can inject APA partition headers
- View/edit APA partiion header `system.cnf`
- All drivers besides core lazy loading for faster boot and support of all devices.
- [PS1/PS2 save imports and backups](docs/save-formats.md), including PSU, PSV, MAX, CBS, XPS/SPS and PS1 save formats
- Browse and edit PS1 virtual cards for Ember, POPStarter, PS3, PSP/Vita and emulators
- Extra file extensions for Text Editor ShortCuts
- [Sort by type](<docs/FileBrowser sort+display modes.txt>): press Cross in the L1 menu to group folders, executables, text files and other files.
- Timestamp manipulation feature to fix the date of any memory card folder containing any icon-based exploit _(\*tuna)_
- Launch KELFs (encrypted elfs)
- [LaunchELF with Args](#launchelf-with-args)
- [APA Header injection](#HDD-APA-header-injection) from usb, mmce and udpfs. Thanks to Alex Parrado and @israpps
- warnings when modifying/deleting exploit folders on PS2/PSX
- Support for PS3/PS4 Dualshocks thanks to Alex Parrado (DS34 build)
- Organize OSDSYS/HOSDSYS MC/HDD browser by altering timestamps on root of memcard and `hdd0:__common:pfs:/*`
  - Sort order: Manual, A-Z, Z-A, SAS Timestamps (should ignore game saves)


### FTP Server

Open **File Browser → MISC → FTP Server**. Connect to the displayed IP address on port **21** with an anonymous FTP login. Use a trusted LAN. Anyone who can reach the server can read, change or delete files on the exported devices, including PSX flash.

The panel shows the number of connected PCs, active transfers, bytes transferred in KB and the three most recent commands in console time. Login commands are omitted. Press **Cancel** to close connections, release mounted partitions and return to wLE-R3Z. Cancel follows the Circle/Cross swap setting. Stopping during an upload can leave a partial file.

FTP takes exclusive control until it stops. The browser, launches, HDD tools and background memory-card polling are paused. The IOP resets on entry and exit. UDPFS, HOST, NetFS and UDP debug output are unavailable during FTP. MMCE, MX4SIO, virtual cards and raw device aliases are excluded. The configured Cancel button and power controls remain available.

| FTP path | Availability |
| --- | --- |
| `/mc0/`, `/mc1/`, `/usb0/`, `/usb1/` | Available memory cards and USB filesystems |
| `/hdd0/<partition>/`, `/hdd1/<partition>/` | Existing PFS partitions on supported consoles |
| `/ata0/`, `/ata1/` | Mounted FAT/exFAT filesystems on supported consoles |
| `/xfrom0/`, `/dvr_hdd0/__xcontents/`, `/dvr_hdd0/__xdata/` | PSX DESR only, when the corresponding drivers are available |

The HDD roots only list partitions. Upload to a path such as `/hdd0/__common/file.elf`. FTP cannot create or overwrite a partition. The console ROM check applies even when the browser is set to show all devices.

The FTP service and status protocol are adapted from [R3LaunchELF](https://github.com/saildot4k/R3LaunchELF/tree/b0e683efd9f6a18708b2c9152dd4e251125f8c1e/iop/oldlibs/ps2ftpd). FTP loads NetMan, SMAP, PS2IP-NM and PS2FTPD in that order. PS2FTPD reads and writes devices directly on the IOP with a shared 32 KiB buffer. The file browser's 1 MiB copy buffer lives on the EE and is separate from FTP.

The FTP-only USB host, physical memory-card, ATA and HDD modules in `iop/__precompiled/ftp_*.irx` come from [R3LaunchELF's driver sources](https://github.com/saildot4k/R3LaunchELF/tree/b0e683efd9f6a18708b2c9152dd4e251125f8c1e/iop). Normal builds use the included modules. To regenerate them with the PS2 toolchain, run `sh scripts/rebuild-ftp-drivers.sh /path/to/R3LaunchELF` with a local checkout containing the pinned revision.

### ELF launch IOP reset override

When launching an ELF, tap Confirm to use your configured **Reboot IOP when loading ELF** choice. Hold Confirm for two seconds to use the opposite choice for that launch. Confirm follows the Circle/Cross button setting. A short press launches when you release the button; a long press launches after two seconds. The saved setting stays the same.

### Neutrino ISO launch options

Selecting an ISO opens a launch-options screen with game compatibility toggles, Video Mode and Video Compatibility selectors, Debug Colors, and PS2 Logo. Use Left/Right or Confirm to cycle selectors, then choose Run or Cancel. Choices reset each time and are never saved.

For ISO paths starting with `ata`, `udpbd`, or `udpfs`, the **DEV9** selector controls which hardware the game can use.

| Setting | Effect |
| --- | --- |
| Auto | Omits `-dev9` so Neutrino can apply its defaults and per-game settings. |
| Hide | `-dev9=hide` hides the network adapter and internal HDD from the game. |
| Share | `-dev9=share` lets the game use the hardware Neutrino leaves free. |
| Online | `-dev9=online` lets the game share Neutrino's network connection. This is experimental and behaves like Share when Neutrino uses only the HDD. |

On PSX DVR, the launcher passes ISOs in `__xcontents` and `__xdata` to Neutrino as `dvr_pfs0:` and `dvr_pfs1:` respectively. Neutrino always shares DEV9 on DVR, so the selector is hidden.

Configure the Neutrino ELF path in Startup Settings. Supported compatibility modes are 0, 2, 3, 5, and 7; mode 1 is Neutrino's dummy entry and is omitted. The available arguments follow [Neutrino's usage documentation](https://github.com/ps2max32/neutrino#usage-instructions).

Before launch, the game ID is read from the ISO's `SYSTEM.CNF` (`BOOT2`). When **Disable RetroGem Game ID for Discs** is OFF, a valid ID is displayed using RetroGem's visual Game ID, including on MX4SIO and builds without MMCE support.

MMCE builds also send a valid serial such as `SLUS_123.45` to responding MMCE devices in both slots. Each card is given up to 15 seconds to finish switching. The slot containing Neutrino's ELF on `mc0:` or `mc1:` is skipped. Unknown IDs and MMCE errors do not prevent launch. MMCE switching is skipped when the ISO or Neutrino ELF uses MX4SIO because the drivers conflict.

### LaunchELF with Args

<details>

In FileBrowser, select a file type that opens automatically in TextEditor, press `R1`, then choose `LaunchELF with Args`.
For other file types, the action uses Color 2/Frames and cannot be selected.
wLaunchELF parses the file immediately, caches the args in memory, and leaves you in FileBrowser to select the target `ELF`.

The same action is available from TextEditor's `R1` menu for the active opened file.
From TextEditor the current in-memory buffer is parsed, so unsaved edits are used.
After caching args, wLaunchELF returns to FileBrowser so you can choose the target executable.

For normal executable launches, wLaunchELF also checks for a sidecar arg file named `<elf name>.arg` in the same folder, for example `BOOT.arg` for `BOOT.ELF`.
Sidecar args use the same parser and limits.
If args were already cached through `R1` -> `LaunchELF with Args`, the sidecar `.arg` file is ignored.

Each non-empty line becomes one argument.
Line endings are stripped; other characters on the line are preserved.

| Limit | Value |
|---|---:|
| User arguments | 12 lines |
| Characters per argument | 255 |
| Total cached argument text | 2,048 bytes including terminators |

The target receives the normal selected/handoff path as `argv[0]`, followed by the cached line arguments.

</details>

### HDD formatting

**HDD Status** shows the detected format. Press **L1** to see the driver status and the filesystems present on an APA-Jail drive. A standalone exFAT drive shows as formatted even when the APA driver reports `NO APA`. Browse its files under `ata0:/`.

When HDD Manager opens, it checks the APA system partitions and the console HDD boot setting. The R1 menu dims actions that are unnecessary or unavailable. **Repair APA passwords** restores missing password pairs on `__net` and `__system` without reformatting. It leaves custom or partially set passwords untouched. **Enable HDD boot flag** enables and verifies HDD boot on a standard PS2. Both actions require confirmation.

HDD Manager counts free APA space in 8 MiB units. **R1 → Create** offers 8 MiB, then 128 MiB, 256 MiB and larger sizes in 128 MiB steps. With 8 to 127 MiB free, only the 8 MiB option is available. The same choices apply when creating missing partitions during APA header injection.

Open **HDD Manager → R1 → Format HDD**. Back up the drive first and unmount any virtual memory cards. Review the summary and confirm again to start. Both prompts default to Cancel. Keep power connected until the operation finishes.

On a standard PS2, formatting erases **all data on hdd0**. The available layouts are

- **APA** creates the standard PS2 partitions and uses the rest of the drive for APA.
- **exFAT** creates one exFAT volume with 32 KiB clusters.
- **APA-Jail A2** creates the PS2 system partitions, extra APA space in 128 MiB steps, a 32 MiB ext2 RECOVERY volume and an exFAT volume. The extra space defaults to zero. Reserve some if you plan to add APA partitions. RECOVERY contains a snapshot from format time. Later changes require a new backup.

APA and APA-Jail set the standard partition passwords for `__mbr`, `__net` and `__system`. After a successful format, the app enables HDD boot on the console if needed and verifies the setting. If verification fails, the disk is still formatted. You must install boot software separately.

The exFAT layouts require an exFAT build. Formatting requires IOP resets.

On a **PSX DESR**, both options erase **all DVR recordings and data**. After choosing a partition layout, select the PS2 area size on the next screen. Left and Right change it by 1 GB, Down and Up or L1 and R1 by 10 GB, and L2 and R2 by 100 GB. The initial selection is 40 GB within the permitted range. Confirm the size to review the changes. The app queries DVRP for LBA48 support and uses the LBA28 limit if the command is unavailable.

- **Keep default partitions** preserves partitions through `__common` and reserved `__` partitions. It deletes later user partitions. This option requires a compatible layout.
- **Erase entire HDD** recreates the default PS2 partitions. You may need to reinstall the XMB.

The formatter writes the restore flag to internal flash for XMB 2.x and returns to the PSX system menu. APA-Jail is unavailable on PSX.

Adapted from [R3LaunchELF](https://github.com/saildot4k/R3LaunchELF/tree/b0e683efd9f6a18708b2c9152dd4e251125f8c1e) and pcm720's [psxrepart](https://github.com/pcm720/psxrepart) ([AFL-3.0](licenses/psxrepart-LICENSE.txt)).

### HDD APA header injection

<details>

The HDD Manager R1 menu includes `Inject Header` for PFS partitions.
Source devices are `usb:`, `mmce0:`, `mmce1:`, and `udpfs:`.
After choosing a source device, choose one injection mode:

| Mode | Behavior |
|---|---|
| `This partition only` | Injects only the currently selected PFS partition from `device:/__Headers/<selected partition>/`. |
| `Matching partitions` | Scans `device:/__Headers/` and injects every existing PFS partition with a matching folder name. |
| `Matching and create missing partitions` | Injects existing matches, then prompts for each valid header folder that has no matching partition. `No` skips that folder and continues; cancel stops the bulk operation. |

Header files must be placed in a flat folder matching the partition name:

`device:/__Headers/<matching partition name>/`


| File | Requirement | Destination | Maximum File Size | Format / Purpose | Notes |
|---|---|---|---:|---|---|
| `system.cnf` | Required | APA header | 512 bytes | Partition configuration | See [example](#example-systemcnf). |
| `icon.sys` | Required on PS2 | APA header | 1,024 bytes | Icon metadata | Not listed as required for PSX/DVR environments. |
| `list.ico` | Required on PS2 | APA header | 1,112,064 bytes | HDD-OSD icon | [Icon Generator](https://github.com/CosmicScale/HDD-OSD-Icon-Generator)  |
| `boot.kelf` or `BOOT.KELF` | Optional | APA header | 978,944 bytes | Executable KELF | Use KELFTool. |
| `BOOT.ELF` | Optional | `pfs:/BOOT.ELF` | N/A | Partition executable | Useful when the injected `boot.kelf` or `BOOT.KELF` is a KELF forwarder such as [OSDMenu Launcher](https://github.com/pcm720/OSDMenu/tree/main/launcher) |
| `info.sys` | Optional | `pfs:/res/info.sys` | N/A | Partition information used by PSBBN or PSX XMB | See [example](#example-infosys). |
| `jkt_001.png` | Optional | `pfs0:/res/jkt_001.png` | N/A | PSBBN image | 256x256 PNG 8-bit indexed color 32-bit RGBA palette. |
| `jkt_002.png` | Optional | `pfs0:/res/jkt_002.png` | N/A | PSX XMB image | 76x108 PNG 8-bit indexed color 32-bit RGBA palette. |
| `jkt_cp.png` | Optional | `pfs0:/res/jkt_cp.png` | N/A | PSX XMB copyright image | 290 pixels wide, 46-300 pixels high, 32-bit RGBA PNG. |

#### Example system.cnf

```ini
BOOT2 = pfs:/boot.kelf
VER = 1.00
VMODE = NTSC
HDDUNITPOWER = NICHDD
```

#### Example info.sys

```ini
title = [SYS] R3CONFIGURATOR
title_id = SYS-R3CONFI
title_sub_id = 0
release_date =
developer_id =
publisher_id = pcm720, R3Z3N
note =
content_web =
image_topviewflag = 0
image_type = 0
image_count = 1
image_viewsec = 600
copyright_viewflag = 0
copyright_imgcount = 0
genre =
parental_lock = 1
effective_date = 0
expire_date = 0
violence_flag = 0
content_type = 255
content_subtype = 0
```

</details>


### Bind ELF to Memory Card as exploit update

<details>

In `MISC` -> `MC Exploit Installer`, choose a supported installation mode and then choose `Choose other ELF`.
Select a native `ELF` file. Its accompanying `PS2KEYS.dat` must be in the same source folder, for example:

```text
usb0:/APPS/MyApp.ELF
usb0:/APPS/PS2KEYS.dat
```

`PS2KEYS.dat` is user-provided, is required to sign a custom ELF, and is intentionally not included in this repository. It remains at the source location; it is not copied to the memory card.

The installer chooses the signing configuration from the detected console model:

| Console model | Key section | Header | System type |
|---|---|---|---|
| `SCPH-*` | `retail` | DNASLOAD | PS2 |
| `DESR-*` | `retail` | FMCB | PSX |
| `DTL-H*` or `DTL-T*` | `dev` | DNASLOAD | PS2 |
| `COH-*`, System 246/256, or Python 1 | `arcade` | DONGLE | PS2 |
| `SCPH-50000MB` / Python 2 | `retail` | DONGLE | PS2 |

The values below are SHA-256 fingerprints of the expected uppercase hexadecimal values, calculated from the ASCII value with no trailing newline. They identify the required format only: `sha256:<digest>` is **not** a valid `PS2KEYS.dat` value. Replace every fingerprint with the corresponding user-provided uppercase hexadecimal value. The `arcade` section requires both `OVERRIDE_KBIT` and `OVERRIDE_KC`.

PS2KEYS.dat example but replaced with hashed values:  
```ini
[retail]
MG_CARDKEY_0=10b3e77ebefdfc5799437702728daf8cfb690478f1609091b162df010a2c312d
MG_CARDIV_0=32a05c2d8df0a2f09c46a771797a8165fc4ed3bff287aa8eff2f5b32d80aea32
MG_CARDKEY2_0=f8fca3262cefaa7c2a395550f0db2e401f9f6227fdebe7426ee23f1c535a0371
MG_CARDIV2_0=e77db0f555df1cd15727e262572105d71f33b5b6728998cf5dba142b7332b859
MG_CARDKEY_1=095c3a5a9524c1718a0a486cdeb5674b6dbc43f0327facc83a8dad6adc9468c5
MG_CARDIV_1=563ae74b29f816162f9e74bae8aa41c782e68f19cdb9e17a500b8e95f0a467c2
MG_CARDKEY2_1=2c8329f3fc5b861cfe647b99cb7bebf3f92af3a95c08072afd9beea2a281b454
MG_CARDIV2_1=3cc5259d406637502de781af3658418a9988078fbd103cab43d55c26f42aaffb
MG_CARDKEY_2=34505998124831ce8cb5b2c86c80162d485653fc8c2b4a5025f6bfc1750d89f6
MG_CARDIV_2=9d3e9e8b18c8cd86bc28b7e8699169b0334241ac217303cfb7c3f98cb23d11ba
MG_CARDKEY2_2=c5333cf25cacef73597d73ba1fe1de988b8bf0138aee8f5085a5fdbc34e0fd59
MG_CARDIV2_2=0d27a23fd7154fe795aa0aa1f23209996ee7251ce6b7dc050bde21c20c4c2faa
MG_KBIT_MASTER_KEY=fcc2366ae3437b38425e16b01072be2c878e614f66b9c86899e912837c1f5973
MG_KC_MASTER_KEY=a0a827e712a19e541adc9ffee921a7c45240ef8137412a94227ec0a1f4b41dc0
MG_KBIT_IV=83f7bf81eb2513bde54522c4b18289ce259b81685ff55f021a533583da54a739
MG_KC_IV=5ec05c6613eb8c0f278070f9e36f610134021b7f29db548c9e26fed154191705
MG_SIG_MASTER_KEY=9a374c2a012666f3117fc11dfe2640ccff9b7c616af1defb70045ac08f193259
MG_SIG_HASH_KEY=b14de37e8381040ba0721129b87ab0f0d4d60f081f5d113675500ff941e500f0
MG_ROOTSIG_HASH_KEY=68b1ecec391291714f819e6974bfd22398b06c08fdd6546ddd7d066f42c32d30
MG_ROOTSIG_MASTER_KEY=ad77c6d5162de9004e684a609154131f8a92e41212374b0ae62a81fbfe3bf7a0
MG_CONTENT_IV=5f40d05a6b00218d000938172a90b17de5c13cdcc92e9d9bf24f892947206715
MG_CONTENT_TABLE_IV=8697f69515b4f7abb69c8e45283076da678aa6165cc3099306f6c0dd55a4e591
MG_CHALLENGE_IV=11569b681f98ebe5c9fab2cf670ee97e380a94ee9d85e69d99aa32d6ab2471b7


[dev]
MG_CARDKEY_0=5b3e6b167257de9607cb5a740a45dd91e64c63e7daaaea0b519ee422ccc3df2d
MG_CARDIV_0=75dce6aea56243fbc3a050e5c3e1efa54d6d172b7fdedcd624ebb47789ff7b59
MG_CARDKEY2_0=6e16dd5299ebd48f9e4ca454f308a0ac5a7e3e8e1ce982de0effcdc156f835c6
MG_CARDIV2_0=82f0055bdd2fd5504529f478f0ffad8a3b257b46b4b5df4b13085afc28ee212d
MG_CARDKEY_1=2fd64443f8baf1f1d515d1d29d67cf812dd607c54db9c1072d944531fad8eb16
MG_CARDIV_1=c086bc63539695c04b7ad0e3191ffca581edca16077398f55cc1099aa25e01d0
MG_CARDKEY2_1=2fd64443f8baf1f1d515d1d29d67cf812dd607c54db9c1072d944531fad8eb16
MG_CARDIV2_1=c086bc63539695c04b7ad0e3191ffca581edca16077398f55cc1099aa25e01d0
MG_CARDKEY_2=2fd64443f8baf1f1d515d1d29d67cf812dd607c54db9c1072d944531fad8eb16
MG_CARDIV_2=c086bc63539695c04b7ad0e3191ffca581edca16077398f55cc1099aa25e01d0
MG_CARDKEY2_2=2fd64443f8baf1f1d515d1d29d67cf812dd607c54db9c1072d944531fad8eb16
MG_CARDIV2_2=c086bc63539695c04b7ad0e3191ffca581edca16077398f55cc1099aa25e01d0
MG_KBIT_MASTER_KEY=fcc2366ae3437b38425e16b01072be2c878e614f66b9c86899e912837c1f5973
MG_KC_MASTER_KEY=a0a827e712a19e541adc9ffee921a7c45240ef8137412a94227ec0a1f4b41dc0
MG_KBIT_IV=83f7bf81eb2513bde54522c4b18289ce259b81685ff55f021a533583da54a739
MG_KC_IV=5ec05c6613eb8c0f278070f9e36f610134021b7f29db548c9e26fed154191705
MG_SIG_MASTER_KEY=9a374c2a012666f3117fc11dfe2640ccff9b7c616af1defb70045ac08f193259
MG_SIG_HASH_KEY=b14de37e8381040ba0721129b87ab0f0d4d60f081f5d113675500ff941e500f0
MG_ROOTSIG_HASH_KEY=68b1ecec391291714f819e6974bfd22398b06c08fdd6546ddd7d066f42c32d30
MG_ROOTSIG_MASTER_KEY=ad77c6d5162de9004e684a609154131f8a92e41212374b0ae62a81fbfe3bf7a0
MG_CONTENT_IV=5f40d05a6b00218d000938172a90b17de5c13cdcc92e9d9bf24f892947206715
MG_CONTENT_TABLE_IV=8697f69515b4f7abb69c8e45283076da678aa6165cc3099306f6c0dd55a4e591
MG_CHALLENGE_IV=11569b681f98ebe5c9fab2cf670ee97e380a94ee9d85e69d99aa32d6ab2471b7


[arcade]
MG_CARDKEY_0=56b688be9e3f4019986886c25c46ba881a72c167dfe4c7ab9a4b82ce90ee3d90
MG_CARDIV_0=f04115dc7b5e97624e9ee1fcebae9db330401cda3bdc8eb7de85a67c653d1acb
MG_CARDKEY2_0=55ef86747f1b8a6c746c85d429528afbdee934c9a5dcb52421cfba41875b2a78
MG_CARDIV2_0=89fd514976db406b9f53a76a3d27d3b59dc21486b1b71dc62d3488fac2c61c5d
MG_CARDKEY_1=bf670992348132010f10d3061728d5f8057b3e8575939fd1d7187e7664faa16c
MG_CARDIV_1=5ae0acd2dccfff45d6ef4ada82b8caf4b7b0fb84841bc6c56a986505d45e1c38
MG_CARDKEY2_1=810f0861759a757f098e04335fa584618ac8e461688bfee4cd8bc03e9f4efefc
MG_CARDIV2_1=c96656e1d9a02fc575148f4a734fa669ddeab346504c48017c21645e4d1da2d8
MG_CARDKEY_2=bf670992348132010f10d3061728d5f8057b3e8575939fd1d7187e7664faa16c
MG_CARDIV_2=5ae0acd2dccfff45d6ef4ada82b8caf4b7b0fb84841bc6c56a986505d45e1c38
MG_CARDKEY2_2=810f0861759a757f098e04335fa584618ac8e461688bfee4cd8bc03e9f4efefc
MG_CARDIV2_2=c96656e1d9a02fc575148f4a734fa669ddeab346504c48017c21645e4d1da2d8
MG_KBIT_MASTER_KEY=0ce7ef3379dc65192146c2acc19629a90db151ceda32ad5ed4b3646f6b5c688a
MG_KC_MASTER_KEY=d084d40e43a93d4f71de4e1cebfc565eec06411b9de6a6676e5a2baa078f2f3f
MG_KBIT_IV=7f233e2abe0609bd985a6d73126f8fa88408809454905875bc608681fd0850a4
MG_KC_IV=e234051a356ab9ddd49cc6498a3b5d225ecdfd4dfa0bc9ac89fb8a8d686b8a5c
MG_SIG_MASTER_KEY=b9294362296593489a96587d9e808097ecfb81c303466ec8270af583fa52267c
MG_SIG_HASH_KEY=29ebbbab992cf16081434bd9ea5c6aed0bd5ee6f10f8dba999c6554a617c3b8e
MG_ROOTSIG_HASH_KEY=fcd17bcaea888de254bd43d32011ade6c5a38739d690b1b5a7d344efb619664c
MG_ROOTSIG_MASTER_KEY=a073ee8a155a43b5ab879926efe048930e6e1d7388d552329f18ccb73d852777
MG_CONTENT_IV=9939fd347b26baa1e5ed8a89db9fa865f70ac9b53a14bccde18b1a1b86ee949f
MG_CONTENT_TABLE_IV=62b40bbd0f9a3ff72c0794e07a20c51537d08a8b93fdfa11433aa0c6413c9c90
MG_CHALLENGE_IV=11569b681f98ebe5c9fab2cf670ee97e380a94ee9d85e69d99aa32d6ab2471b7
OVERRIDE_KBIT=d45a3ffcbef644059e7a5b3171e61307f82706030c2aed2ad06b486190b934c0
OVERRIDE_KC=8ed5233f34040e6a60ef1cee714913e898d558cf552e2bbef147378fcc2539d0


[prototype]
MG_CARDKEY_0=0408351013a632af3b9942f861c128bdc036267d43f84c025d3a26fcc575cc7e
MG_CARDIV_0=26a8ecd3271975ac8ec60b7e55137fe332de7f2a6666c9ff5c6124e9ff308688
MG_CARDKEY2_0=ac1d5ea8aedb8ed6bbd7c703fd4a12618dd417fec67f12ae9d72f00a4feab0b5
MG_CARDIV2_0=0471eaff23672149fb328744837d9ff0031c557ba339a375877e3e9ab397bc9d
MG_CARDKEY_1=3b5102e174acca23b2c5f9cb420f84995ec96626da4b0af7adf5b4688dfe9728
MG_CARDIV_1=27a103b77fa24bc84fee78848adf3f86c009e165164cab9da788e83cb575acf1
MG_CARDKEY2_1=640da93499ed0fc938db5b4868fdbf9d1a755732e5c244ff4980c42bd2d62e67
MG_CARDIV2_1=73da8e3d8fbb243fb0d43c717790ee23148524e3e2608e0d650f07eaa0d741e4
MG_CARDKEY_2=7372c53892a720abe2e7d42a4e8b31c87bd5213579c513c539ecf8e9acb30ac5
MG_CARDIV_2=c33052107a3c3109722723301112609df51aa11ccf68a74f7a3ef8d64e996747
MG_CARDKEY2_2=a74a56fff8d44406bd9f2317583f7f28d62da49ec5649d7ab18d9cdec0de66da
MG_CARDIV2_2=49f11bb7a40ed48e55efb61b166f86a5b492e1e3dc8b2909b4defba9a2d70f59
MG_KBIT_MASTER_KEY=24f91d27cd4b60f843f08b83d8a3840a1c1eeb8cb2f6fad301feedea3a693b5b
MG_KC_MASTER_KEY=01d02a712965de548a60d8f6d6e99078d7e2097b3fa5fe245d8817585b29fc48
MG_KBIT_IV=6b8682420158660d3e5813e11aac50f89216fe0012dc4665b9ca8114065f12e8
MG_KC_IV=dc05524b2925091e103205959f608e21b71228938b390058e9c614de0306cbb5
MG_SIG_MASTER_KEY=6f7b5925f018c5d2ed24950a58e06daacc4638003f9fe6660f15a06ebb89f830
MG_SIG_HASH_KEY=969229b7cced83355317ae625aec8f2b9fb89606ea95c3b6cff32798be5f4e39
MG_ROOTSIG_HASH_KEY=6922fdef36385473e89660febc23471bfee20a02bf6587918f5d78d3767529df
MG_ROOTSIG_MASTER_KEY=560e50a8b9b4ca735b83248dddbaedda73fec20bbcc092d81e2b60c8d9fa232f
MG_CONTENT_IV=8224540de8460eb4bc26f25cadd39350ef9b5f64887a9afc1ac8bde5d4d69e3f
MG_CONTENT_TABLE_IV=6d187c4758f828b1bc228bd0ad7679978558501578cf0f9bbb3cdbd967523b95
MG_CHALLENGE_IV=11569b681f98ebe5c9fab2cf670ee97e380a94ee9d85e69d99aa32d6ab2471b7
```

</details>

### Build shortcuts

Release builds use `-Os -flto` for the main EE executable. The embedded loader and IOP modules keep their own build flags. Use `make rebuild EE_OPTFLAGS=-O2` to compare with the previous optimization level. Clean the variant object directories with `make clean-ds34-variants` when switching flags for the shortcuts below.

- `make all-ds34-off` builds a dedicated ELF without DS34 support.
- `make all-ds34-on` builds a dedicated ELF with DS34 support.
- `make all-ds34-variants` builds both variants in one run.

