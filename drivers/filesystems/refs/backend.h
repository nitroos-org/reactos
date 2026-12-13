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

NTSTATUS RefsInitDisk(REFS_DISK *Disk, PDEVICE_OBJECT Target);
NTSTATUS RefsStatus(int Error);
