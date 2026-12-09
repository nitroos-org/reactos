/* io.c - Virtual disk input/output

   Copyright (C) 1993 Werner Almesberger <werner.almesberger@lrc.di.epfl.ch>
   Copyright (C) 1998 Roman Hodek <Roman.Hodek@informatik.uni-erlangen.de>
   Copyright (C) 2008-2014 Daniel Baumann <mail@daniel-baumann.ch>
   Copyright (C) 2015 Andreas Bombe <aeb@debian.org>

   This program is free software: you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program. If not, see <http://www.gnu.org/licenses/>.

   The complete text of the GNU General Public License
   can be found in /usr/share/common-licenses/GPL-3 file.
*/

/* ReactOS: derived from dosfstools (fsck.fat), https://github.com/dosfstools/dosfstools
 * Synced to release 4.2 (697f7692c951173c1b732901e13f72bd3182d575) plus later upstream
 * fixes up to commit 289a48b9cb5b3c589391d28aa2515c325c932c7a.
 * License: GPL-3.0-or-later (see COPYING in this directory). The ReactOS adaptation
 * (NT I/O, fmifs output, no exit/stdio) is marked __REACTOS__ or lives in rosglue.h. */

/*
 * Thu Feb 26 01:15:36 CET 1998: Martin Schulze <joey@infodrom.north.de>
 *	Fixed nasty bug that caused every file with a name like
 *	xxxxxxxx.xxx to be treated as bad name that needed to be fixed.
 */

/* FAT32, VFAT, Atari format support, and various fixes additions May 1998
 * by Roman Hodek <Roman.Hodek@informatik.uni-erlangen.de> */

#include "vfatlib.h"

#define NDEBUG
#include <debug.h>


#define FSCTL_IS_VOLUME_DIRTY   CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 30, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct _change {
    void *data;
    off_t pos;
    int size;
    struct _change *next;
} CHANGE;

static CHANGE *changes, *last;
#ifndef __REACTOS__
static int fd, did_change = 0;
#else
static int did_change = 0;
static HANDLE fd;
static LARGE_INTEGER CurrentOffset;
static ULONG fs_sector = 512;  /* bytes per sector of the device (fs_open) */

/* The whole sectors around [pos, pos + size): *start and *len are multiples of fs_sector. */
static void fs_span(off_t pos, int size, off_t *start, size_t *len)
{
    *start = pos - (off_t)(pos % fs_sector);
    *len = (size_t)(pos - *start) + (size_t)size;
    if (*len % fs_sector)
        *len += fs_sector - (*len % fs_sector);
}


/**** Win32 / NT support ******************************************************/

static int WIN32close(HANDLE FileHandle)
{
    if (!NT_SUCCESS(NtClose(FileHandle)))
        return -1;
    return 0;
}
#define close	WIN32close

static int WIN32read(HANDLE FileHandle, void *buf, unsigned int len)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;

    Status = NtReadFile(FileHandle,
                        NULL,
                        NULL,
                        NULL,
                        &IoStatusBlock,
                        buf,
                        len,
                        &CurrentOffset,
                        NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtReadFile() failed (Status %lx)\n", Status);
        return -1;
    }

    CurrentOffset.QuadPart += len;
    return (int)len;
}
#define read	WIN32read

static int WIN32write(HANDLE FileHandle, void *buf, unsigned int len)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;

    Status = NtWriteFile(FileHandle,
                         NULL,
                         NULL,
                         NULL,
                         &IoStatusBlock,
                         buf,
                         len,
                         &CurrentOffset,
                         NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtWriteFile() failed (Status %lx)\n", Status);
        return -1;
    }

    CurrentOffset.QuadPart += len;
    return (int)len;
}
#define write	WIN32write

static off_t WIN32lseek(HANDLE fd, off_t offset, int whence)
{
    LARGE_INTEGER Offset;
    Offset.QuadPart = (LONGLONG)offset;

    switch (whence)
    {
        case SEEK_SET:
            break;

        case SEEK_CUR:
            Offset.QuadPart += CurrentOffset.QuadPart;
            break;

        // case SEEK_END:
            // Offset.QuadPart += FileSize.QuadPart;
            // break;

        default:
            // errno = EINVAL;
            return (off_t)-1;
    }

    if (Offset.QuadPart < 0LL)
    {
        // errno = EINVAL;
        return (off_t)-1;
    }
    // if (Offset.QuadPart > FileSize.QuadPart)
    // {
        // // errno = EINVAL;
        // return (off_t)-1;
    // }

    CurrentOffset = Offset;

    return CurrentOffset.QuadPart;
}
#define lseek	WIN32lseek

/******************************************************************************/
#endif


#ifndef __REACTOS__
void fs_open(char *path, int rw)
{
    if ((fd = open(path, rw ? O_RDWR : O_RDONLY)) < 0) {
	perror("open");
	exit(6);
    }
    changes = last = NULL;
    did_change = 0;
}
#else
NTSTATUS fs_open(PUNICODE_STRING DriveRoot, int read_write)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;

    InitializeObjectAttributes(&ObjectAttributes,
                               DriveRoot,
                               0,
                               NULL,
                               NULL);

    Status = NtOpenFile(&fd,
                        FILE_GENERIC_READ | (read_write ? FILE_GENERIC_WRITE : 0),
                        &ObjectAttributes,
                        &Iosb,
                        read_write ? FILE_SHARE_READ : (FILE_SHARE_READ | FILE_SHARE_WRITE),
                        FILE_SYNCHRONOUS_IO_ALERT);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtOpenFile() failed with status 0x%.08x\n", Status);
        return Status;
    }

    // If read_write is specified, then the volume should be exclusively locked
    if (read_write)
    {
        Status = fs_lock(TRUE);
    }

    /*
     * The volume is read and written in whole sectors of its device: 512 bytes,
     * or 4 KiB on a disk with 4 KiB sectors, which refuses anything else.
     */
    fs_sector = 512;
    {
        FILE_FS_SIZE_INFORMATION SizeInfo;
        DISK_GEOMETRY Geometry;
        ULONG Bps = 0;

        if (NT_SUCCESS(NtQueryVolumeInformationFile(fd, &Iosb, &SizeInfo, sizeof(SizeInfo),
                                                    FileFsSizeInformation)))
        {
            Bps = SizeInfo.BytesPerSector;
        }
        else if (NT_SUCCESS(NtDeviceIoControlFile(fd, NULL, NULL, NULL, &Iosb,
                                                  IOCTL_DISK_GET_DRIVE_GEOMETRY,
                                                  NULL, 0, &Geometry, sizeof(Geometry))))
        {
            Bps = Geometry.BytesPerSector;
        }
        if (Bps >= 512 && Bps <= 65536 && !(Bps & (Bps - 1)))
            fs_sector = Bps;
    }

    CurrentOffset.QuadPart = 0LL;

    changes = last = NULL;
    did_change = 0;

    return Status;
}

NTSTATUS fs_query_dirty(PBOOLEAN Dirty)
{
    NTSTATUS Status;
    ULONG DirtyMask = 0;
    IO_STATUS_BLOCK IoSb;

    /* Ask the mounted file system whether the volume is dirty */
    Status = NtFsControlFile(fd,
                             NULL, NULL, NULL, &IoSb,
                             FSCTL_IS_VOLUME_DIRTY,
                             NULL, 0, &DirtyMask, sizeof(DirtyMask));

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtFsControlFile() failed with Status 0x%08x\n", Status);
        *Dirty = FALSE;
        return Status;
    }

    /* Convert Dirty mask to a boolean value */
    *Dirty = (DirtyMask & VOLUME_IS_DIRTY) != 0;
    return STATUS_SUCCESS;
}

BOOLEAN fs_isdirty(void)
{
    BOOLEAN Dirty;

    if (NT_SUCCESS(fs_query_dirty(&Dirty)))
        return Dirty;

    /*
     * No file system has the volume mounted (autochk and chkdsk reach a damaged
     * volume through RAW), so there is nobody to ask: use the flag that the file
     * system left in the boot sector.
     */
    {
        UCHAR Boot[128];

        fs_read(0, sizeof(Boot), Boot);
        if (Boot[22] || Boot[23])
            return (Boot[0x25] & FAT_STATE_DIRTY) != 0;     /* FAT12/16 */
        return (Boot[0x41] & FAT_STATE_DIRTY) != 0;         /* FAT32 */
    }
}

NTSTATUS fs_lock(BOOLEAN LockVolume)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoSb;

    /* Check if volume is dirty */
    Status = NtFsControlFile(fd,
                             NULL, NULL, NULL, &IoSb,
                             LockVolume ? FSCTL_LOCK_VOLUME
                                        : FSCTL_UNLOCK_VOLUME,
                             NULL, 0, NULL, 0);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtFsControlFile() failed with Status 0x%08x\n", Status);
    }

    return Status;
}

void fs_dismount(void)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoSb;

    /* Check if volume is dirty */
    Status = NtFsControlFile(fd,
                             NULL, NULL, NULL, &IoSb,
                             FSCTL_DISMOUNT_VOLUME,
                             NULL, 0, NULL, 0);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtFsControlFile() failed with Status 0x%08x\n", Status);
    }
}
#endif

/**
 * Read data from the partition, accounting for any pending updates that are
 * queued for writing.
 *
 * @param[in]   pos     Byte offset, relative to the beginning of the partition,
 *                      at which to read
 * @param[in]   size    Number of bytes to read
 * @param[out]  data    Where to put the data read
 */
void fs_read(off_t pos, int size, void *data)
{
    CHANGE *walk;
    int got;

#ifdef __REACTOS__
	off_t seekpos_aligned;
	size_t readsize_aligned, seek_delta;
	char* tmpBuf;

	fs_span(pos, size, &seekpos_aligned, &readsize_aligned);
	seek_delta = (size_t)(pos - seekpos_aligned);
	tmpBuf = alloc(readsize_aligned);
    if (lseek(fd, seekpos_aligned, 0) != seekpos_aligned) pdie("Seek to %lld",pos);
    if ((got = read(fd, tmpBuf, readsize_aligned)) < 0) pdie("Read %d bytes at %lld",size,pos);
	assert((size_t)got >= seek_delta + size);
	got = size;
	memcpy(data, tmpBuf+seek_delta, size);
	free(tmpBuf);
#else
    if (lseek(fd, pos, 0) != pos)
	pdie("Seek to %lld", (long long)pos);
    if ((got = read(fd, data, size)) < 0)
	pdie("Read %d bytes at %lld", size, (long long)pos);
#endif
    if (got != size)
	die("Got %d bytes instead of %d at %lld", got, size, (long long)pos);
    for (walk = changes; walk; walk = walk->next) {
	if (walk->pos < pos + size && walk->pos + walk->size > pos) {
	    if (walk->pos < pos)
		memcpy(data, (char *)walk->data + pos - walk->pos,
		       min(size, walk->size - pos + walk->pos));
	    else
		memcpy((char *)data + walk->pos - pos, walk->data,
		       min(walk->size, size + pos - walk->pos));
	}
    }
}

int fs_test(off_t pos, int size)
{
    void *scratch;
    int okay;

#ifdef __REACTOS__
	off_t seekpos_aligned;
	size_t readsize_aligned;

	fs_span(pos, size, &seekpos_aligned, &readsize_aligned);
    scratch = alloc(readsize_aligned);
    if (lseek(fd, seekpos_aligned, 0) != seekpos_aligned) pdie("Seek to %lld",pos);
    okay = read(fd, scratch, readsize_aligned) == (int)readsize_aligned;
    free(scratch);
#else
    if (lseek(fd, pos, 0) != pos)
	pdie("Seek to %lld", (long long)pos);
    scratch = alloc(size);
    okay = read(fd, scratch, size) == size;
    free(scratch);
#endif
    return okay;
}

void fs_write(off_t pos, int size, void *data)
{
    CHANGE *new;
    int did;

#ifdef __REACTOS__

    if (FsCheckFlags & FSCHECK_IMMEDIATE_WRITE) {
        void *scratch;
        off_t seekpos_aligned;
        size_t readsize_aligned, seek_delta;
        BOOLEAN use_read;

        fs_span(pos, size, &seekpos_aligned, &readsize_aligned);
        seek_delta = (size_t)(pos - seekpos_aligned);
        use_read = (seek_delta != 0) || (readsize_aligned != (size_t)size);

        assert(interactive || rw);

        /* Aloc temp buffer if write is not aligned */
        if (use_read)
            scratch = alloc(readsize_aligned);
        else
            scratch = data;

        did_change = 1;
        if (lseek(fd, seekpos_aligned, 0) != seekpos_aligned) pdie("Seek to %lld",seekpos_aligned);

        if (use_read)
        {
            /* Read aligned data */
            if (read(fd, scratch, readsize_aligned) < 0) pdie("Read %d bytes at %lld",size,pos);

            /* Patch data in memory */
            memcpy((char *)scratch + seek_delta, data, size);

            /* Seek back to the beginning of our read */ 
            if (lseek(fd, seekpos_aligned, 0) != seekpos_aligned) pdie("Seek to %lld",seekpos_aligned);
        }

        /* Write it back */
        if ((did = write(fd, scratch, readsize_aligned)) == (int)readsize_aligned)
        {
            if (use_read) free(scratch);
            return;
        }
        if (did < 0) pdie("Write %d bytes at %lld", size, pos);
        die("Wrote %d bytes instead of %d at %lld", did, size, pos);
    }
#else
    if (write_immed) {
	did_change = 1;
	if (lseek(fd, pos, 0) != pos)
	    pdie("Seek to %lld", (long long)pos);
	if ((did = write(fd, data, size)) == size)
	    return;
	if (did < 0)
	    pdie("Write %d bytes at %lld", size, (long long)pos);
	die("Wrote %d bytes instead of %d at %lld", did, size, (long long)pos);
    }
#endif
    new = alloc(sizeof(CHANGE));
    new->pos = pos;
    memcpy(new->data = alloc(new->size = size), data, size);
    new->next = NULL;
    if (last)
	last->next = new;
    else
	changes = new;
    last = new;
}

#ifdef __REACTOS__
static int fs_flush_cmp(const void *a, const void *b)
{
    off_t x = *(const off_t *)a, y = *(const off_t *)b;

    return (x > y) - (x < y);
}

/*
 * The most that fs_flush holds in memory for the sectors it changes at a time. Measured on a page file of 3.9 GB
 * whose chain was released (16 000 FAT sectors, 8 MiB): 32 MiB, 4 MiB and 1 MiB take the same time (8.3 to 8.5 s
 * of chkdsk), 256 KiB is 0.6 s slower: the changes are applied once per chunk.
 */
#ifndef FS_FLUSH_CHUNK
#define FS_FLUSH_CHUNK (1u << 20)
#endif

/* One read or write of len bytes at pos, in transfers of at most 1 MiB */
static void fs_flush_io(int do_write, off_t pos, unsigned char *p, size_t len)
{
    while (len) {
	size_t n = len < (1u << 20) ? len : (1u << 20);
	int got;

	if (lseek(fd, pos, 0) != pos) pdie("Seek to %lld", (long long)pos);
	got = do_write ? write(fd, p, (unsigned int)n) : read(fd, p, (unsigned int)n);
	if (got < 0) pdie("%s %d bytes at %lld", do_write ? "Write" : "Read", (int)n, (long long)pos);
	if ((size_t)got != n) die("%s %d bytes instead of %d at %lld", do_write ? "Wrote" : "Read", got, (int)n, (long long)pos);
	pos += (off_t)n;
	p += n;
	len -= n;
    }
}
#endif

static void fs_flush(void)
{
#ifdef __REACTOS__

    /*
     * The queued changes are applied to the volume sector by sector, not one change at a time: a change of one FAT
     * entry (4 bytes, twice, one per FAT copy) made a read and a write of a whole sector each, so releasing the
     * clusters of a page file that is longer than its size (hundreds of thousands of entries) took minutes of device
     * I/O. Every sector that a change touches is read once (runs of neighbouring sectors in one read), the changes
     * are applied to it in the order they were queued, and it is written once (runs in one write). The volume ends
     * up with the same bytes as with the changes applied one by one.
     */
    CHANGE *this;
    size_t spans = 0, n = 0, unique = 0, first, count, i, j;
    off_t *starts, span_start;
    size_t span_len;
    unsigned char *buf;
    size_t buf_sectors;
    const size_t chunk_sectors = FS_FLUSH_CHUNK / fs_sector;

    for (this = changes; this; this = this->next) {
	fs_span(this->pos, this->size, &span_start, &span_len);
	spans += span_len / fs_sector;
    }
    if (spans) {
	if (spans > (size_t)0x7fffffff / sizeof(*starts))
	    die("Too many changes to write");
	starts = alloc((int)(spans * sizeof(*starts)));
	for (this = changes; this; this = this->next) {
	    fs_span(this->pos, this->size, &span_start, &span_len);
	    for (i = 0; i < span_len; i += fs_sector)
		starts[n++] = span_start + (off_t)i;
	}
	qsort(starts, n, sizeof(*starts), fs_flush_cmp);
	for (i = 0; i < n; i++) {
	    if (!i || starts[i] != starts[unique - 1])
		starts[unique++] = starts[i];
	}

	/* Only as much as the touched sectors need: autochk runs at boot, also on machines with little memory */
	buf_sectors = unique < chunk_sectors ? unique : chunk_sectors;
	buf = alloc((int)(buf_sectors * fs_sector));
	for (first = 0; first < unique; first += count) {
	    count = unique - first < chunk_sectors ? unique - first : chunk_sectors;

	    /* Read the sectors of this chunk, a run of neighbouring sectors at a time */
	    for (i = 0; i < count; i = j) {
		for (j = i + 1; j < count && starts[first + j] == starts[first + j - 1] + (off_t)fs_sector; j++)
		    ;
		fs_flush_io(0, starts[first + i], buf + i * fs_sector, (j - i) * fs_sector);
	    }

	    /* Apply the changes that fall into the chunk, in the order they were queued */
	    for (this = changes; this; this = this->next) {
		fs_span(this->pos, this->size, &span_start, &span_len);
		for (i = 0; i < span_len; i += fs_sector) {
		    off_t s = span_start + (off_t)i, lo, hi;
		    size_t lo_idx = 0, hi_idx = count;
		    unsigned char *dst;

		    /* The sector's place in the chunk (binary search on the sorted starts) */
		    while (lo_idx < hi_idx) {
			size_t mid = (lo_idx + hi_idx) / 2;
			if (starts[first + mid] < s)
			    lo_idx = mid + 1;
			else
			    hi_idx = mid;
		    }
		    if (lo_idx >= count || starts[first + lo_idx] != s)
			continue;
		    dst = buf + lo_idx * fs_sector;

		    /* The part of the change that lies in this sector */
		    lo = s > this->pos ? s : this->pos;
		    hi = s + (off_t)fs_sector < this->pos + this->size ? s + (off_t)fs_sector : this->pos + this->size;
		    memcpy(dst + (lo - s), (unsigned char *)this->data + (lo - this->pos), (size_t)(hi - lo));
		}
	    }

	    /* Write the sectors back */
	    for (i = 0; i < count; i = j) {
		for (j = i + 1; j < count && starts[first + j] == starts[first + j - 1] + (off_t)fs_sector; j++)
		    ;
		fs_flush_io(1, starts[first + i], buf + i * fs_sector, (j - i) * fs_sector);
	    }
	}
	free(buf);
	free(starts);
	did_change = 1;
    }

    while (changes) {
	this = changes;
	changes = changes->next;
	free(this->data);
	free(this);
    }
    last = NULL;

#else
    CHANGE *this;
    int size;

    while (changes) {
	this = changes;
	changes = changes->next;
	if (lseek(fd, this->pos, 0) != this->pos)
	    fprintf(stderr,
		    "Seek to %lld failed: %s\n  Did not write %d bytes.\n",
		    (long long)this->pos, strerror(errno), this->size);
	else if ((size = write(fd, this->data, this->size)) < 0)
	    fprintf(stderr, "Writing %d bytes at %lld failed: %s\n", this->size,
		    (long long)this->pos, strerror(errno));
	else if (size != this->size)
	    fprintf(stderr, "Wrote %d bytes instead of %d bytes at %lld."
		    "\n", size, this->size, (long long)this->pos);
	free(this->data);
	free(this);
    }
#endif
}

int fs_close(int write)
{
    CHANGE *next;
    int changed;

    changed = ! !changes;
    if (write)
	fs_flush();
    else
	while (changes) {
	    next = changes->next;
	    free(changes->data);
	    free(changes);
	    changes = next;
	}
    if (close(fd) < 0)
	pdie("closing filesystem");
    return changed || did_change;
}

int fs_changed(void)
{
    return ! !changes || did_change;
}
