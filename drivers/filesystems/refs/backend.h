/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#pragma once
#include <ntifs.h>
#include <ntdddisk.h>
#include <pseh/pseh2.h>
#include "device.h"

#define REFS_TAG 'sFeR'
#define REFS_IO_TAG 'iFeR'

/* The bound on a single allocation: refs_alloc and RefsAllocNonPaged refuse anything larger */
#define REFS_ALLOC_MAX (32 * 1024 * 1024)

void *RefsAllocNonPaged(size_t Size);
NTSTATUS RefsInitDisk(REFS_DISK *Disk, PDEVICE_OBJECT Target);
NTSTATUS RefsStatus(int Error);
