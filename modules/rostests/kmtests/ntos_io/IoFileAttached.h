/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoFileAttached test declarations
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#ifndef _KMTEST_IOFILEATTACHED_H_
#define _KMTEST_IOFILEATTACHED_H_

/* Open the file object of the caller's handle by pointer while attached to the system process */
#define IOCTL_IOFILEATTACHED_OPEN 1

/* ObOpenObjectByPointer with UserMode, else KernelMode */
#define IOFA_USER_MODE        0x1
/* inside a critical region (KeEnterCriticalRegion), as under a fast mutex or a resource */
#define IOFA_CRITICAL_REGION  0x2
/* without attaching (the caller's process) */
#define IOFA_NO_ATTACH        0x4
/* read the first bytes of the file through the new handle */
#define IOFA_READ             0x8
/* without OBJ_KERNEL_HANDLE: the handle goes to the handle table of the system process */
#define IOFA_PROCESS_HANDLE   0x10

typedef struct _IOFA_REQUEST
{
    ULONG64 FileHandle;
    ULONG Flags;
    ACCESS_MASK DesiredAccess;
} IOFA_REQUEST, *PIOFA_REQUEST;

typedef struct _IOFA_RESULT
{
    LONG OpenStatus;
    /* ZwQueryInformationFile(FileStandardInformation) on the new handle, in the system process */
    LONG QueryStatus;
    LONG CloseStatus;
    /* IOFA_READ: the status of the read and the first byte read */
    LONG ReadStatus;
    ULONG FirstByte;
    ULONG64 EndOfFile;
} IOFA_RESULT, *PIOFA_RESULT;

#endif /* _KMTEST_IOFILEATTACHED_H_ */
