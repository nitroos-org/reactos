/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#pragma once
#include "port.h"
#include "core/refs_shim.h"

typedef struct
{
    struct refs_dev Device;
    u32 Sector;
    void *Target;
    int (*Transfer)(void *Target, u64 Offset, u32 Length, u32 Skip, void *Buffer, u32 Count);
} REFS_DISK;

extern const struct refs_dev_ops RefsDeviceOps;
