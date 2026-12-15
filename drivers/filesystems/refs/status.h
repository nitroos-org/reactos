/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#pragma once

/*
 * The core's return value as the status of a request: 0 is the only success.  Kept apart from backend.c so that
 * tests/status.c can check the mapping on the build host for every errno value.
 */
static __inline NTSTATUS RefsErrnoStatus(int Error)
{
    switch (Error)
    {
        case 0: return STATUS_SUCCESS;
        case -ENOMEM: return STATUS_INSUFFICIENT_RESOURCES;
        case -ENOENT: return STATUS_OBJECT_NAME_NOT_FOUND;
        case -ENOTDIR: return STATUS_NOT_A_DIRECTORY;
        case -EISDIR: return STATUS_FILE_IS_A_DIRECTORY;
        case -ENAMETOOLONG: return STATUS_NAME_TOO_LONG;
        case -EOPNOTSUPP: return STATUS_NOT_SUPPORTED;
        case -EACCES: return STATUS_ACCESS_DENIED;
        case -EIO: return STATUS_IO_DEVICE_ERROR;   /* the disk failed the read */
        /* everything else the core returns is a structure on the volume that does not parse or check: -EUCLEAN, a
           checksum that does not match (-EBADMSG), a loop (-ELOOP), a bound (-ERANGE, -EINVAL, -EFBIG), ... */
        default: return STATUS_FILE_CORRUPT_ERROR;
    }
}
