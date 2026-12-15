/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#pragma once
#include "backend.h"
#include "core/refs_stream.h"
#include "core/refs_reparse.h"
#include "core/refs_volinfo.h"

typedef struct
{
    REFS_DISK Disk;
    struct refs_volume *Core;
    struct refs_ns *Namespace;
    PDEVICE_OBJECT Device;
    PDEVICE_OBJECT Real;    /* the VPB's real device, referenced for the life of the volume (Mount, Destroy) */
    PVPB Vpb, Spare;
    PIO_WORKITEM Reaper;
    LIST_ENTRY Retired;     /* on the retired list: unpinned, the VPB still referenced by an open in flight (Reap) */
    LONG Pins, Queued;
    volatile BOOLEAN Gone;
    BOOLEAN Removing;
    PFILE_OBJECT LockOwner;
    ERESOURCE Gate;
    LIST_ENTRY Files, Notifications;
    LIST_ENTRY Streams;     /* files with an open data stream, the last used first (read.c, UseStream) */
    ULONG OpenStreams;      /* on that list, at most REFS_OPEN_STREAMS */
    PNOTIFY_SYNC NotifySync;
    ULONG Handles;
} REFS_VOLUME;

/*
 * An open data stream holds the core's state for reading it: on a volume with integrity streams that is a 64 KB digest
 * buffer and a checksum unit (about 70 KB in all), allocated by refs_stream_open and freed by refs_stream_close.  A file
 * object outlives its handle for as long as the cache keeps it, so the open streams are bounded per volume instead of
 * living with the file: the least recently read is closed when one more is opened, and opened again on its next read.
 */
#define REFS_OPEN_STREAMS 64

typedef struct
{
    FSRTL_COMMON_FCB_HEADER Header;
    ERESOURCE Resource, Paging;
    SECTION_OBJECT_POINTERS Sections;
    FILE_LOCK Locks;
    SHARE_ACCESS Sharing;
    LIST_ENTRY Link;
    ULONG References;
    REFS_VOLUME *Volume;
    BOOLEAN Raw;
    struct refs_entry Entry;
    struct refs_file_id Id;
    struct refs_stream *Stream;     /* NULL, or open and on the volume's Streams list (under the volume gate) */
    LIST_ENTRY StreamLink;
    PSECURITY_DESCRIPTOR Security;
    WCHAR Name[REFS_NS_NAME_MAX];
} REFS_FILE;

typedef struct
{
    UNICODE_STRING Path, Pattern;
    ULONG Index;
    BOOLEAN Started, Cleaned;
    BOOLEAN ManageVolume;   /* raw volume handle that may lock, unlock and dismount (RefsManageVolume) */
} REFS_HANDLE;

/*
 * Access a raw volume open may ask for beyond REFS_WRITE_MASK's refusal, as cdfs keeps them for its volume opens (cdfs
 * create.c, UserVolumeOpen): lock and dismount tools open the volume for read and write.  Nothing is ever written: every
 * write request is refused (Request).
 */
#define REFS_RAW_WRITE_OK (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES | GENERIC_WRITE)
#define REFS_WRITE_MASK (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES | \
                         FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL)

extern CACHE_MANAGER_CALLBACKS RefsCallbacks;
extern FAST_IO_DISPATCH RefsFastIo;
NTSTATUS RefsCreate(REFS_VOLUME *Volume, PIRP Irp, PIO_STACK_LOCATION Stack);
VOID RefsCleanup(REFS_VOLUME *Volume, PIRP Irp, PFILE_OBJECT Object);
VOID RefsClose(REFS_VOLUME *Volume, PFILE_OBJECT Object);
VOID RefsUnpin(REFS_VOLUME *Volume);
VOID RefsPurgeFiles(REFS_VOLUME *Volume);
VOID RefsPurgeFile(REFS_FILE *File);
NTSTATUS RefsRead(REFS_FILE *File, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS RefsDirectory(REFS_FILE *File, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS RefsQuery(REFS_FILE *File, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS RefsQueryVolume(REFS_VOLUME *Volume, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS RefsGetSecurity(REFS_VOLUME *Volume, const struct refs_record *Record, PSECURITY_DESCRIPTOR *Result);
NTSTATUS RefsAccess(PIRP Irp, PIO_STACK_LOCATION Stack, PSECURITY_DESCRIPTOR Security, BOOLEAN Traverse);
NTSTATUS RefsDeviceSecurity(REFS_VOLUME *Volume, PSECURITY_DESCRIPTOR *Result);
BOOLEAN RefsManageVolume(REFS_VOLUME *Volume, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS RefsQuerySecurity(REFS_FILE *File, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS RefsReparse(REFS_VOLUME *Volume, const struct refs_entry *Entry, PIRP Irp, ULONG Length, BOOLEAN Follow);
NTSTATUS RefsMapBuffer(PIRP Irp, ULONG Length, PVOID *Buffer);
ULONGLONG RefsFileNumber(const struct refs_file_id *Id);
