/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ReportEventW/A with a NULL entry in the string array and with no array for no strings
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows: a NULL entry inside lpStrings is accepted (TRUE). No array with a count of 0 is
 * the usual call without strings.
 */

#include "precomp.h"

START_TEST(ReportEventNullStrings)
{
    LPCWSTR StringsW[2] = { L"ReportEventNullStrings", NULL };
    LPCSTR StringsA[2] = { "ReportEventNullStrings", NULL };
    HANDLE hLog;
    BOOL Ret;

    hLog = RegisterEventSourceW(NULL, L"ReportEventNullStrings");
    ok(hLog != NULL, "RegisterEventSourceW: %lu\n", GetLastError());
    if (!hLog)
        return;

    SetLastError(0xdeadbeef);
    Ret = ReportEventW(hLog, EVENTLOG_INFORMATION_TYPE, 0, 1, NULL, 2, 0, StringsW, NULL);
    ok(Ret, "ReportEventW with a NULL entry: error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    Ret = ReportEventA(hLog, EVENTLOG_INFORMATION_TYPE, 0, 1, NULL, 2, 0, StringsA, NULL);
    ok(Ret, "ReportEventA with a NULL entry: error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    Ret = ReportEventW(hLog, EVENTLOG_INFORMATION_TYPE, 0, 1, NULL, 0, 0, NULL, NULL);
    ok(Ret, "ReportEventW without strings: error %lu\n", GetLastError());

    SetLastError(0xdeadbeef);
    Ret = ReportEventA(hLog, EVENTLOG_INFORMATION_TYPE, 0, 1, NULL, 0, 0, NULL, NULL);
    ok(Ret, "ReportEventA without strings: error %lu\n", GetLastError());

    DeregisterEventSource(hLog);
}
