/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Every value the core can return becomes the status of the request: 0 is the only success, every negative errno is
 * an error status (severity bits 11), and the two errors of a damaged directory page, -EUCLEAN and -EBADMSG, are
 * STATUS_FILE_CORRUPT_ERROR.  Build and run on the host:
 *     gcc -Wall -o $TMPDIR/status drivers/filesystems/refs/tests/status.c && $TMPDIR/status
 */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>

typedef int32_t NTSTATUS;
/* the published values (ntstatus.h) */
#define STATUS_SUCCESS                 ((NTSTATUS)0x00000000)
#define STATUS_ACCESS_DENIED           ((NTSTATUS)0xC0000022)
#define STATUS_OBJECT_NAME_NOT_FOUND   ((NTSTATUS)0xC0000034)
#define STATUS_INSUFFICIENT_RESOURCES  ((NTSTATUS)0xC000009A)
#define STATUS_FILE_IS_A_DIRECTORY     ((NTSTATUS)0xC00000BA)
#define STATUS_NOT_SUPPORTED           ((NTSTATUS)0xC00000BB)
#define STATUS_FILE_CORRUPT_ERROR      ((NTSTATUS)0xC0000102)
#define STATUS_NOT_A_DIRECTORY         ((NTSTATUS)0xC0000103)
#define STATUS_NAME_TOO_LONG           ((NTSTATUS)0xC0000106)
#define STATUS_IO_DEVICE_ERROR         ((NTSTATUS)0xC0000185)
#ifndef EUCLEAN
#define EUCLEAN 200
#endif

#include "../status.h"

int main(void)
{
    int Error;
    assert(RefsErrnoStatus(0) == STATUS_SUCCESS);
    for (Error = 1; Error < 4096; Error++)
        assert(((uint32_t)RefsErrnoStatus(-Error) >> 30) == 3);
    assert(RefsErrnoStatus(-EUCLEAN) == STATUS_FILE_CORRUPT_ERROR);
    assert(RefsErrnoStatus(-EBADMSG) == STATUS_FILE_CORRUPT_ERROR);
    assert(RefsErrnoStatus(-ELOOP) == STATUS_FILE_CORRUPT_ERROR);
    assert(RefsErrnoStatus(-EIO) == STATUS_IO_DEVICE_ERROR);
    assert(RefsErrnoStatus(-ENOENT) == STATUS_OBJECT_NAME_NOT_FOUND);
    assert(RefsErrnoStatus(-ENOMEM) == STATUS_INSUFFICIENT_RESOURCES);
    printf("status: 0 and %d negative errno values mapped, no error maps to success\n", 4095);
    return 0;
}
