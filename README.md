# rhapsody-patcher-common

The patch logic shared by the two patchers that prepare Rhapsody 5.6 (Mac OS X
Server 1.2v3) for the Power Mac G4 MDD:

- [rhapsody-patcher-mdd-macos9](https://github.com/tin-can-tomatoes/rhapsody-patcher-mdd-macos9):
  the Mac OS 9 app "Rhapsody MDD Patcher", which patches a disk holding an
  installed Rhapsody system through the Mac OS 9 ATA Manager;
- [rhapsody-patcher-mdd-linux](https://github.com/tin-can-tomatoes/rhapsody-patcher-mdd-linux):
  `rhap-mdd-patch`, the same patches from a Linux command line (disk, disk
  image or installer CD image), and a script that builds an MDD-ready
  installer disc image.

This repository holds portable C code with no user interface and no I/O of its
own: it finds the patch targets on a disk, recognises their state, and applies
or removes each patch. All disk access goes through a pair of callbacks that
the front end supplies. Version 0.8, the same as the two front ends.

Nothing of Apple's or ATI's is stored here. The patches that need Apple or ATI
data take it at run time from the disk or file being patched.

## API in brief

`src/core.h` is the whole interface:

- `Disk`: `read` and `write` callbacks for 512-byte sectors, plus a context
  pointer. `disk_read_range` and `disk_write_range` work on byte ranges
  (writes are read-modify-write, then read back and compared);
  `disk_sectors_read`/`disk_sectors_written` count sectors, and the optional
  `disk_progress` hook is called after every transfer.
- `rhap_locate(Rhap *, Disk *)`: finds the partitions, the UFS file system,
  `/mach_kernel`, `ATYRage_ndrv` and BootX (see below). `rhap_lookup`,
  `rfile_read`, `rfile_write` and `rfile_extents` give file access by path
  and block map; `rhap_open_hfs` opens a bare HFS volume (used for the
  installer CD's booter image).
- One `*_state` / `*_apply(r, undo)` pair per patch: `clock_`, `mode1080_`,
  `nvram_`, `bootx_` (with the backup and previous header buffers, see
  below) and `rage_` (`rage_prepare`, `rage_install`, `rage_restore`).
- States: `ST_ORIGINAL`, `ST_PATCHED`, `ST_OLDPATCH` (an earlier patched
  version that can be updated), `ST_OLDPATCH_STUCK` (an earlier version this
  build cannot update), `ST_UNKNOWN`, `ST_ERROR`. Errors: `E_OK`, `E_IO`,
  `E_UNEXPECTED`, `E_VERIFY`, `E_NOBACKUP`, `E_BADSOURCE`. `state_name()` and
  `error_name()` give the texts the front ends show.
- `kAtiSiteOffset`, `kAtiSiteOrig`, `kAtiSiteNew`, `ati_state()`,
  `kAtiDriver`, `ati_site_offset()`: the 1920x1080 timing bytes in Mac OS 9's
  "ATI Driver Update" (used by the Mac app's "Mac OS 9 ATI driver" row and by
  `rage_prepare`).

## The patches

| Patch | What changes | Where | Undo |
|---|---|---|---|
| Kernel clock fix (`clock`) | 5 instruction words in `/mach_kernel`. Stops the CPU speed measurement overflowing a signed 32-bit value above about 1.07 GHz, which otherwise makes the kernel timer run far too slowly | Rhapsody UFS | Apple's original words, built in |
| Boot loader (`bootx`) | Replaces the 10429-byte Open Firmware script header of BootX. The new header (v4) adds `PowerMac3,6` to the `<COMPATIBLE>` list and, on that model only, sets the Sawtooth identity, deletes the display cards' `Sime` property and opens the Ethernet port. It does not read or change `boot-args`. It is made at run time from the original header on the disk (or from an earlier v2 or v3 header) and checked against a known MD5 before it is written | BootX in the HFS booter partition | Apple's original header: built in if the build has it, otherwise from the backup the front end saved; without either, the v2 or v3 header from the "previous" file |
| Rage 128 driver (`rage`) | Replaces `/private/Drivers/ppc/IONDRV.config/ATYRage_ndrv` with the `ATY,Rage128y` driver taken from the user's own "ATI Driver Update", with the standard 1920x1080 timing, a raised version byte so that BootX prefers it over the card's ROM driver, and two instruction words in its start-up code made unconditional branches so that it should keep the saved screen resolution across restarts | Rhapsody UFS | The original file, from the backup the front end saved |
| Kernel 1920x1080 (`mode1080`) | 2 data words in the kernel's monitor timing table: the 512x384 60 Hz entry becomes 1920x1080 60 Hz (timing ID 510), so the mode can be offered when the monitor's EDID lists it | Rhapsody UFS | Original words, built in |
| Kernel: find NVRAM areas early (`nvram`) | 1 instruction word in `/mach_kernel` (file offset 0x220F8C, `48000441` becomes `4BFFF689`): in `ppc_init`, the call that only prints the machine class becomes a call to `InitNVRAMPartitions`, so that the kernel knows where the NVRAM partitions are before devices read their saved NVRAM properties | Rhapsody UFS | Original word, built in |
| Mac OS 9 ATI timing | 8 bytes of the 1920x1080 60 Hz timing entry of the `ATY,Rage128y` driver (2368-pixel line, 159.84 MHz becomes 2200-pixel line, 148.50 MHz) | "ATI Driver Update" 2.4.4 (data fork of 3010576 bytes) | ATI's bytes, built in |

The table says what each patch is meant to do; the front ends' READMEs say
what has been confirmed on real hardware. In short: the boot loader patch
(updating an earlier header) and the kernel 1920x1080 patch were confirmed on
the owner's MDD with an earlier version of the Mac app; the `Sime` deletion
was confirmed there by hand at the Open Firmware prompt and then, as part of
the v3 header, with the Mac app 0.7; the v4 header was confirmed there with
the Mac app 0.8 (it starts the MDD, there is no restart loop, and the chosen
resolution persists with every patch applied); the Rage 128
driver's start-up change and the early-NVRAM patch are aimed at the saved
screen resolution not coming back after a restart, and whether they achieve
that has not been confirmed on hardware.

## How the targets are found

Nothing is taken from fixed disk offsets. `rhap_locate`:

1. reads the Apple partition map (512-byte entries; a device block size of 512
   or 2048 in block 0) and takes the `Apple_Rhapsody_UFS` partition (there
   must be exactly one) and the booter: the `Apple_Boot` partition if there is
   one (there must not be more), otherwise the one `Apple_HFS` partition whose
   blessed folder holds a file of type `tbxi` that starts with a BootX header
   this code knows (Apple's original, v4, v3, v2 or v1) and the XCOFF magic. That
   is how the installer CD's booter, typed `Apple_HFS`, is found; a Mac OS
   volume's `Mac OS ROM` does not qualify, and if two partitions qualified
   nothing would be guessed;
2. reads the NeXT disk label at the start of the UFS partition; the file
   system starts after its front porch (`dl_front` sectors of `dl_secsize`
   bytes: 160 x 1024 on a hard disk, 160 x 2048 on the installer CD), where
   the UFS superblock must be found;
3. reads Rhapsody's UFS (big-endian 4.3BSD FFS) read-only: directories are
   looked up by path (symbolic links are not followed), and file offsets are
   mapped to the disk through each inode's direct, single- and
   double-indirect blocks, including a partial last block;
4. reads the booter's HFS catalog to find BootX (the file of type `tbxi` in
   the blessed folder, as Open Firmware does) and its data fork extents.

All reads and writes then go through the files' block maps, so the files may
be anywhere and need not be contiguous; a patch that crosses a block or
extent boundary is written piece by piece, and nothing is written unless the
whole range could be mapped. Block addresses outside the file system, holes
and damaged directory entries are refused. If one file cannot be found or
identified, only that patch reads "unrecognised" (with the reason in
`Rhap.info[]`); the others still work.

Supported: a hard disk (or image) with an installed Rhapsody 5.6 / Mac OS X
Server 1.2v3 system, wherever its partitions and files lie, and the 1.2v3
installer CD image. Refused: disks without the partitions above, with two
Rhapsody systems, with an HFS+ or damaged booter, with partitions beyond
128 GB, or with a UFS that is not where the label says.

## Boot loader header versions

| Version | MD5 | Written by | Notes |
|---|---|---|---|
| Apple's original | `2f6ac954858b4d776ac10ca590f456e6` | Apple | |
| v4 (current) | `fc29bfff1cb6ea1a0d2007d3a081dbc6` | patchers 0.8 | as v3, but the boot script no longer touches `boot-args` |
| v3 | `5388633d06639c53083924a33cb071ce` | patchers 0.7 | adds the `Sime` deletion; also adds `srv=1` to `boot-args` (see below); updated to v4 in every build, the front end saves it as "previous" first |
| v2 | `c4ef4ddecc968378a9622c8b3d304e9f` | Mac app 0.2-0.6 | updated to v4 in every build; the front end saves it as "previous" first |
| v1 | `658aa46f6ae5fbcf7ab624acfa741cfa` | the first patched header | updated only when Apple's original is available (built in, or a valid backup) |

v2, v3 and v4 differ only in our region (from just after `<BOOT-SCRIPT>` to
the last 272 bytes, Apple's boot script), so v2 and v3 are turned into v4 by
replacing that region, without Apple's original; the result is checked
against the v4 MD5 before it is written. Undo of v4 without an original puts
back the saved "previous" header (v2 or v3, recognised by MD5).

### Why v4 replaces v3 (0.7 is superseded)

v2 and v3 added `srv=1` to Open Firmware's `boot-args` at every boot when no
`srv=` was present. Rhapsody manages that flag itself: its startup script
`/etc/startup/0200_Tune` adds `srv=1` and restarts once on a system configured
as a server (AFP or QuickTime streaming server on), and removes it and
restarts once ("Rebooting without server configuration") on a system that is
not. On an installation not configured as a server the two fought: the boot
script put the flag back at every boot and Rhapsody removed it and restarted,
an endless restart loop. This was observed on the owner's MDD with a clean,
non-server installation and the v3 header. The step had been added when the
machine was started with Open Firmware words that overwrote `boot-args` on
every boot; NVRAM writes from Rhapsody are now known to persist on the MDD.
v4 leaves `boot-args` alone, so `0200_Tune` settles the flag with its own
single restart on the first boot, as on a supported machine. Apart from
removing that step (the words `srv?` and `rhap-args` and their call), the
additions are unchanged from v3.

Our part of the header is the Forth text in `src/bootx-additions.fs` (MD5
`4c1b65223706d526ccddf3f276690742` in v4; v3's was
`93dc0f81f87f942fae8f27d73055822f`). The
build turns it into `bootx_additions.h` with `tools/gen-bootx-data.py`, which
also checks the result against the known MD5s. Each byte is stored XORed with
`0xA5` so that archive tools do not mistake the Forth text for an embedded
uuencoded file.

### Building Apple's original header in (optional, off by default)

The patched header is derived at run time from the original on the disk, so
no build needs Apple's text. Built without it (the default), undo of the boot
loader patch needs the backup of the original that the front end saves when
it applies the patch, and a v1 header can only be updated with that backup.
Built with it, undo and the v1 update also work without the backup, but every
binary built that way contains Apple's header and must not be published.

The original is taken, in this order, from `-Dbootx_source=<unpatched
Rhapsody 1.2v3 disk image or /dev/sdX>` (extracted at setup), the
`BOOTX_SOURCE` environment variable (same), or an already extracted file
named by `-Dbootx_header` (default `bootx/BootX-header.orig`, if it exists;
empty: never). As a subproject the options are spelled
`-Dcommon:bootx_source=...`. To extract by hand:

```sh
python3 tools/extract-bootx.py hd0.img
sudo python3 tools/extract-bootx.py /dev/sdX
```

`tools/extract-bootx.py` needs only Python 3, only reads its input, and
writes only a header with the MD5 of Apple's original. `bootx/` and every
generated header are ignored by git. `meson setup` reports the choice
("Apple's original BootX header built in: YES/NO").

## Safety properties

The front ends are raw disk writers. The code here is written to be careful:

- It only acts on a disk with exactly one `Apple_Rhapsody_UFS` partition and
  one Rhapsody booter, and only on files it has found by path and identified.
  The front ends refuse to write the first 64 sectors, so the partition map is
  never touched.
- The kernel patches only act on a `/mach_kernel` of exactly 2983828 bytes
  whose MD5, with every patch site set to Apple's word, is that of Apple's
  1.2v3 kernel; each site must then hold exactly the original or the patched
  word.
- Before any write, every patch checks that the bytes on disk are exactly
  Apple's original or exactly the patched version (by value or MD5).
  Anything else is "unrecognised" and nothing is written.
- Every write is read back and compared, and the patch state is checked
  again afterwards.
- Backups handed in by the front end are checked by MD5 before use; the
  "previous" header is accepted only with the v2 or v3 MD5.
- The driver taken from "ATI Driver Update" must hold ATI's (or the
  already changed) bytes at every site it changes, and the prepared driver
  must have the known MD5 (`E_BADSOURCE` otherwise).
- A disk whose Rhapsody partitions extend beyond the first 128 GB is refused,
  because the Mac app addresses sectors with 28-bit LBA.

## Building and testing

The two front ends build this code as a Meson subproject. Stand-alone it
builds natively and runs the host test:

```sh
meson setup build
meson compile -C build
./build/host_test rhapsody.img other.img "ATI Driver Update" [header-v1 [header-v2 [header-v3]]]
```

`tools/host_test.c` runs the patch logic against disk image files: locating
the targets, apply, re-apply, undo and read-back for every patch, refusal
without writing on damaged or different disks (another kernel, a corrupt
patch site, a damaged directory, a missing file, a truncated or damaged
inode, a damaged superblock; each change is undone afterwards), and a check
that a non-Rhapsody disk is refused. It needs files that are not in this
repository: an image of a disk with an installed Rhapsody 1.2v3 system (or of
the installer CD), an image of any other disk, a copy of "ATI Driver Update",
and optionally the earlier patched boot loader headers v1, v2 and v3 (they
contain Apple's text, so they are not here either). It modifies
the images while it runs (and undoes its changes), so use copies. When
Apple's header is built in, `host_test_noembed` is built as well and tests
the configuration without it. In a subproject, build the test with
`-Dcommon:host_test=enabled`.

Release 0.8 was checked with native builds (GCC 13) against an image of an
installed 1.2v3 disk, with the v1, v2 and v3 headers given: all checks passed
without Apple's header built in (131 checks) and with it (121 checks, plus
131 in `host_test_noembed`). The checks for v2 and v3 include updating to v4
(equal byte for byte to original -> v4), Undo through the "previous" file, and
refusal of damaged or wrong headers without writing.

## How the front ends use it

Both keep this repository as a git submodule in `common/` and point Meson at
it through a symbolic link `subprojects/common -> ../common`:

```meson
common = subproject('common')
patchcore_dep = common.get_variable('patchcore_dep')
executable('rhap-mdd-patch', 'src/rhap-mdd-patch.c', dependencies : patchcore_dep)
```

`patchcore_dep` is the static library `patchcore` built for the host machine
(PowerPC Mac OS 9 under the Retro68 cross file, or native), with the include
directory of `core.h`. A parent that has to compile the sources itself can
take `core_sources`, `embed_sources`, `embed_args` and `core_inc` instead;
`bootx_embed` says whether Apple's header is built in. The Linux repository's
installer script also builds `rhap-mdd-patch` without Meson, from
`common/src` and `common/tools`.

## Layout

```
meson.build, meson.options   build definition (stand-alone or subproject)
src/core.c, core.h           patch logic and the interface
src/rhapdisk.c               partition map, NeXT label, UFS and HFS readers, block maps
src/md5.c, md5.h             MD5, used to recognise disk contents
src/bootx-additions.fs       Forth words added to the BootX script header
tools/gen-bootx-data.py      build step: makes the BootX headers core.c includes
tools/extract-bootx.py       extracts Apple's BootX header (optional)
tools/host_test.c            native test harness
```

Licensed under the MIT License; see [LICENSE](LICENSE).
`src/md5.c` is derived from Alexander Peslyak's public-domain MD5
implementation.
