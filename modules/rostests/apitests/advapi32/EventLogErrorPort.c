/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The event log service keeps recording driver error entries
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The kernel reports driver errors to the event log service over its error port. The test reads the System log
 * and prints one line per source and event id that is not written by a service (those come from the kernel's
 * error log packets), checks that the service still records an event and that the System log still reads.
 * Compare the printed ERRPORT lines between two builds: they must be the same.
 */

#include "precomp.h"

#define MAX_REC 0x10000

#define OWN_SOURCE L"ErrorPortTest"
#define OWN_EVENT_ID 0x1234

static DWORD g_Total, g_Kernel, g_Nitro, g_Own;

static BOOL
IsServiceSource(PCWSTR Source)
{
    static const PCWSTR Known[] =
    {
        L"EventLog", L"Service Control Manager", L"Winlogon", L"Userinit", L"Tcpip",
        L"Application Error", L"Application Hang", L"Dhcp", L"W32Time", L"Print", L"ReactOS",
    };
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Known); i++)
        if (!_wcsicmp(Source, Known[i]))
            return TRUE;
    return FALSE;
}

static void
CountLog(PCWSTR LogName, PCSTR Phase)
{
    HANDLE Log;
    PBYTE Buf;
    DWORD Read, Needed;

    g_Total = g_Kernel = g_Nitro = g_Own = 0;
    Log = OpenEventLogW(NULL, LogName);
    ok(Log != NULL, "OpenEventLogW(%ls) failed: %lu\n", LogName, GetLastError());
    if (!Log)
        return;

    Buf = HeapAlloc(GetProcessHeap(), 0, MAX_REC);
    if (!Buf)
    {
        CloseEventLog(Log);
        return;
    }

    while (ReadEventLogW(Log, EVENTLOG_SEQUENTIAL_READ | EVENTLOG_FORWARDS_READ, 0, Buf, MAX_REC, &Read, &Needed))
    {
        PBYTE p = Buf;

        while (Read >= sizeof(EVENTLOGRECORD))
        {
            PEVENTLOGRECORD Rec = (PEVENTLOGRECORD)p;
            PCWSTR Source = (PCWSTR)(p + sizeof(EVENTLOGRECORD));

            if (Rec->Length == 0 || Rec->Length > Read)
                break;
            g_Total++;
            if (!_wcsicmp(Source, OWN_SOURCE) && Rec->EventID == OWN_EVENT_ID)
                g_Own++;
            if (!IsServiceSource(Source))
            {
                g_Kernel++;
                if (!_wcsicmp(Source, L"NitroKernel"))
                    g_Nitro++;
                trace("ERRPORT %s source=%ls id=0x%08lx type=%u\n", Phase, Source, Rec->EventID, Rec->EventType);
            }
            Read -= Rec->Length;
            p += Rec->Length;
        }
    }
    CloseEventLog(Log);
    HeapFree(GetProcessHeap(), 0, Buf);
    trace("ERRPORT %s total=%lu kernel=%lu nitro=%lu own=%lu\n", Phase, g_Total, g_Kernel, g_Nitro, g_Own);
}

/* The service takes an event from a program: the log of an unregistered source is the Application log, which
   holds one more event of this source and id afterwards */
static void
ReportAnEvent(void)
{
    HANDLE Source;
    PCWSTR Msg[1] = { L"error port test" };
    DWORD Before;

    CountLog(L"Application", "before-report");
    Before = g_Own;

    Source = RegisterEventSourceW(NULL, OWN_SOURCE);
    ok(Source != NULL, "RegisterEventSourceW failed: %lu\n", GetLastError());
    if (Source)
    {
        ok(ReportEventW(Source, EVENTLOG_INFORMATION_TYPE, 0, OWN_EVENT_ID, NULL, 1, 0, Msg, NULL),
           "ReportEventW failed: %lu\n", GetLastError());
        DeregisterEventSource(Source);
    }

    CountLog(L"Application", "after-report");
    ok(g_Own == Before + 1, "Application log has %lu events of the test source, expected %lu\n", g_Own, Before + 1);

    /* The System log still reads, with the kernel's entries counted for the check below */
    CountLog(L"System", "system");
}

/*
 * The kernel writes a NitroKernel entry to the System log, through the error port, for each stubbed routine that
 * a boot driver calls (about a minute after boot). Those entries are recorded in the registry as well.
 */
static void
CheckKernelEntries(void)
{
    HKEY Key;
    DWORD Values = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\NitroOS\\StubHits", 0,
                      KEY_READ, &Key) != ERROR_SUCCESS)
    {
        skip("no stub hits are recorded\n");
        return;
    }
    RegQueryInfoKeyW(Key, NULL, NULL, NULL, NULL, NULL, NULL, &Values, NULL, NULL, NULL, NULL);
    RegCloseKey(Key);

    if (!Values)
        skip("no stub hits are recorded\n");
    else if (GetTickCount() < 90000)
        skip("less than 90 seconds since boot\n");
    else
        ok(g_Nitro != 0, "%lu stub hits are recorded but the System log has no NitroKernel entry\n", Values);
}

START_TEST(EventLogErrorPort)
{
    ReportAnEvent();
    CheckKernelEntries();
}
