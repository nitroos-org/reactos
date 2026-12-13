/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include "device.h"

static int ReadRange(struct refs_dev *Device, u64 Offset, void *Buffer, size_t Length)
{
    REFS_DISK *Disk = Device->priv;
    u32 Mask = Disk->Sector - 1;
    while (Length)
    {
        u32 Skip = Offset & Mask;
        u32 Count = Length > 65536 - Skip ? 65536 - Skip : (u32)Length;
        u32 Bytes = (Skip + Count + Mask) & ~Mask;
        int Error;
        if (Bytes > Device->size - (Offset - Skip))
            return -EIO;
        Error = Disk->Transfer(Disk->Target, Offset - Skip, Bytes, Skip, Buffer, Count);
        if (Error)
            return Error;
        Offset += Count;
        Buffer = (u8 *)Buffer + Count;
        Length -= Count;
    }
    return 0;
}

const struct refs_dev_ops RefsDeviceOps = {ReadRange, NULL};
