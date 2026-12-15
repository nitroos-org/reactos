<!-- SPDX-License-Identifier: GPL-2.0-only -->
<!-- Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com> -->

# refs.sys: read-only ReFS

This driver mounts ReFS volumes made by Windows and serves them **read-only**:
files, directories, reparse points and security descriptors, through the NT
file, cache and section interfaces.

## Where the code comes from

- `core/`: the on-disk ReFS reader of **linux-refs**, imported unchanged.
  - URL: https://github.com/nvaert1986/linux-refs
  - Version 1.6.0, commit `069d374c2ac6cae45797c670fa59d380dfe42dc6`
  - Each file is byte-identical to the file of the same name under `fs/refs/`
    in that commit, except `refs_sha256.c` and `refs_sha256.h`, which come from
    `userspace/`.
  - Do not edit these files here. To update, import a newer upstream commit
    as a whole and adapt the files outside `core/`.
- Everything else in this directory is new code for NT:
  - the I/O and allocation adapter: `backend.c`, `device.c`, `shim.c`, `port.h`;
  - the file system front end: `volume.c`, `create.c`, `directory.c`, `read.c`,
    `info.c`, `security.c`;
  - an LZ4 block decoder: `lz4.c`.
  - The zstd decoder is shared with the btrfs driver (`../btrfs/zstd`);
    `fse.c` builds its FSE part with this driver's allocator.

## Licence

The upstream core and the new files are all GPL-2.0-only (see the SPDX line
at the top of each file).

## What the driver does and does not do

- **Read-only, always.**
  - Nothing is ever written to the disk; the core has no write path.
  - Requests that would change the volume get `STATUS_MEDIA_WRITE_PROTECTED`.
  - Only read-only device controls are passed down to the disk.
  - Free space is reported as 0, with the real total.
- **The volume as of its last checkpoint.**
  - The redo log is not replayed.
  - A volume that Windows did not shut down cleanly is shown as it was at its
    last checkpoint. Changes that only reached the log are not visible.
- **Not supported:**
  - writing;
  - log replay;
  - opening named streams (they are listed, not opened);
  - hard links (not claimed);
  - object IDs;
  - oplocks (never granted).
- **Lock, unlock and dismount** need a volume handle with manage-volume access.

## How it is delivered

- Beta, through Optional Features: entry "ReFS (read-only, beta)", id `refs`, catalog file `refs.ini` (group "File systems").
  `featmgr /enable refs` or the Optional Features window installs it; `featmgr /disable refs` removes it.
- The image carries the files only in `%SystemRoot%\Featmgr\Payload\refs\` (`refs.sys`, `refsutil.exe` and this file).
  Turning the entry on copies them to `System32\drivers\refs.sys`, `System32\refsutil.exe` and `System32\refs-readme.txt`,
  and creates the on-demand file system service `ReFS`.
- The recognizer in fs_rec (`../fs_rec/refs.c`) reports a ReFS volume only while that service exists and is not disabled;
  without the entry a ReFS volume stays unrecognised (RAW), as ext2/3/4 and btrfs do while their services are disabled.
- Turning the entry off deletes the service and the files. A file system driver that is loaded stays loaded until the
  restart, but from then on it mounts no new volume: it checks its service before each mount and refuses while the service
  key is gone or disabled (Start = 4; the service is left that way, its key deleted at the restart, when the service manager
  reports the driver as running). A volume mounted earlier stays until it is removed or dismounted.
- Turning the entry on again before the restart installs it again, and the driver that is still loaded mounts new volumes
  again. If Optional Features still has the earlier removal pending, it refuses and asks for a restart first.
