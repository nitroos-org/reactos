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
    PNOTIFY_SYNC NotifySync;
    ULONG Handles;
} REFS_VOLUME;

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
    struct refs_stream *Stream;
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
