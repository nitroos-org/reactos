/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ReportEventW/A with strings announced and no string array
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows: lpStrings NULL with a count of 1 gives FALSE with ERROR_INVALID_PARAMETER.
 * Before the change the client read the missing array, so these rows stay private until the release.
 */

#include "precomp.h"

START_TEST(ReportEventNullArray)
{
    static const WORD Counts[] = { 1, 2 };
    HANDLE hLog;
    BOOL Ret;
    DWORD Error, i;

    hLog = RegisterEventSourceW(NULL, L"ReportEventNullArray");
    ok(hLog != NULL, "RegisterEventSourceW: %lu\n", GetLastError());
    if (!hLog)
        return;

    for (i = 0; i < _countof(Counts); i++)
    {
        SetLastError(0xdeadbeef);
        Ret = ReportEventW(hLog, EVENTLOG_INFORMATION_TYPE, 0, 1, NULL, Counts[i], 0, NULL, NULL);
        Error = GetLastError();
        ok(!Ret && Error == ERROR_INVALID_PARAMETER,
           "ReportEventW, %u strings, no array: %d, error %lu\n", Counts[i], Ret, Error);

        SetLastError(0xdeadbeef);
        Ret = ReportEventA(hLog, EVENTLOG_INFORMATION_TYPE, 0, 1, NULL, Counts[i], 0, NULL, NULL);
        Error = GetLastError();
        ok(!Ret && Error == ERROR_INVALID_PARAMETER,
           "ReportEventA, %u strings, no array: %d, error %lu\n", Counts[i], Ret, Error);
    }

    /* The source still reports */
    Ret = ReportEventW(hLog, EVENTLOG_INFORMATION_TYPE, 0, 1, NULL, 0, 0, NULL, NULL);
    ok(Ret, "ReportEventW at the end: error %lu\n", GetLastError());

    DeregisterEventSource(hLog);
}
