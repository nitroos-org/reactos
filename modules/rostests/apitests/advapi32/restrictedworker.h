/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the process of the RestrictedWorkerToken test reports to its parent
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef RESTRICTEDWORKER_H
#define RESTRICTEDWORKER_H

typedef struct _WORKER_REPORT
{
    DWORD Integrity;        /* RID of the integrity level of the process token (0 = not readable) */
    DWORD Privileges;
    DWORD ReadHandle;       /* error of reading the inherited file handle (0 = read the expected text) */
    DWORD Unreadable;       /* error of opening a file only its owner may read */
    DWORD WriteMedium;      /* error of opening a medium-integrity file for writing */
    DWORD ReadMedium;       /* error of opening a medium-integrity file for reading */
    DWORD Spawn;            /* error of starting a child process (0 = it started) */
} WORKER_REPORT;

#define WORKER_TEXT "HELLO-WORKER"

#endif
