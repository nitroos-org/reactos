/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <ntifs.h>
#include "core/refs_shim.h"
#undef ExAllocatePoolWithTag
#undef ExFreePool
#define ExAllocatePoolWithTag(Pool, Bytes, Tag) refs_alloc(Bytes)
#define ExFreePool(Pointer) refs_free(Pointer)
#include "../btrfs/zstd/fse_decompress.c"
