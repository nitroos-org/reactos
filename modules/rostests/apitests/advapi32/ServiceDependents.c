/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         EnumDependentServices: the services it lists, the size it asks for and the buffer it fills
 */

#include "precomp.h"

/*
 * Public documentation, EnumDependentServices: ERROR_MORE_DATA when the buffer is too small, pcbBytesNeeded is then the
 * number of bytes needed; "The returned services entries are ordered in the reverse order of start order, with group order
 * taken into account".
 * https://learn.microsoft.com/windows/win32/api/winsvc/nf-winsvc-enumdependentservicesw
 *
 * What it does not say is checked on ReactOS only (undocumented): no entry is returned with ERROR_MORE_DATA, the size
 * is that of the entries with their Unicode strings for both functions and does not change with the buffer, it is 0
 * after a success, a service without a display name is listed with its name, and an empty list needs no buffer.
 */
static BOOL undocumented;

#define GUARD_SIZE 64
#define GUARD_BYTE 0xA5

enum { SVC_NEEDED, SVC_FIRST, SVC_MIDDLE, SVC_LAST, SVC_COUNT };

static const struct
{
    PCWSTR base;
    PCWSTR display;     /* NULL: none given */
    int needs;          /* -1: nothing */
} services[SVC_COUNT] =
{
    { L"D", NULL, -1 },
    { L"A", L"A service that depends on the first one", SVC_NEEDED },
    { L"B", NULL, SVC_NEEDED },
    { L"C", L"C", SVC_MIDDLE },     /* depends on D through B */
};

static WCHAR names[SVC_COUNT][64];
static WCHAR displays[SVC_COUNT][100];

static BOOL
enum_dependents(BOOL unicode, SC_HANDLE service, DWORD state, PVOID buffer, DWORD size, DWORD *needed, DWORD *count)
{
    *needed = *count = 0xdeadbeef;
    SetLastError(0xdeadbeef);
    if (unicode)
        return EnumDependentServicesW(service, state, buffer, size, needed, count);
    return EnumDependentServicesA(service, state, buffer, size, needed, count);
}

/* The string has to lie in the buffer behind the entries, with its end */
static BOOL
is_string_inside(BOOL unicode, PVOID string, const BYTE *buffer, DWORD first, DWORD size)
{
    ULONG_PTR offset = (ULONG_PTR)string - (ULONG_PTR)buffer;
    DWORD unit = unicode ? sizeof(WCHAR) : sizeof(CHAR);

    if (offset < first || offset >= size)
        return FALSE;
    for (; offset + unit <= size; offset += unit)
    {
        if (unicode ? *(const WCHAR *)(buffer + offset) == 0 : buffer[offset] == 0)
            return TRUE;
    }
    return FALSE;
}

static void
check_list(BOOL unicode, SC_HANDLE service, DWORD state)
{
    PCSTR kind = unicode ? "W" : "A";
    DWORD needed, count, size, expected, i, order[SVC_COUNT] = { 0 };
    BYTE *buffer;
    BOOL ret;
    int j;

    ret = enum_dependents(unicode, service, state, NULL, 0, &needed, &count);
    ok(!ret && GetLastError() == ERROR_MORE_DATA, "%s %lu: no buffer: %d, error %lu\n", kind, state, ret, GetLastError());
    if (undocumented)
        ok(count == 0, "%s %lu: no buffer: count %lu\n", kind, state, count);

    expected = 0;
    for (j = SVC_FIRST; j < SVC_COUNT; j++)
    {
        expected += sizeof(ENUM_SERVICE_STATUSW);
        expected += (DWORD)(wcslen(names[j]) + 1 + wcslen(displays[j]) + 1) * sizeof(WCHAR);
    }
    if (undocumented)
    {
#ifdef _WIN64
        ok(needed == expected, "%s %lu: needed %lu, expected %lu\n", kind, state, needed, expected);
#else
        /* The program can be a 32-bit one on a 64-bit system, where the entries are larger */
        ok(needed >= expected, "%s %lu: needed %lu, expected %lu or more\n", kind, state, needed, expected);
#endif
    }
    size = needed;
    ok(size >= (SVC_COUNT - 1) * sizeof(ENUM_SERVICE_STATUSW) && size <= 0x10000, "%s %lu: needed %lu\n",
       kind, state, size);
    if (size < (SVC_COUNT - 1) * sizeof(ENUM_SERVICE_STATUSW) || size > 0x10000)
        return;

    buffer = HeapAlloc(GetProcessHeap(), 0, size + GUARD_SIZE);
    if (!buffer)
        return;

    /* One entry fits, the list does not */
    memset(buffer, GUARD_BYTE, size + GUARD_SIZE);
    ret = enum_dependents(unicode, service, state, buffer, size / 2, &needed, &count);
    ok(!ret && GetLastError() == ERROR_MORE_DATA, "%s %lu: half: %d, error %lu\n", kind, state, ret, GetLastError());
    if (undocumented)
    {
        ok(count == 0, "%s %lu: half: count %lu\n", kind, state, count);
        ok(needed == size, "%s %lu: half: needed %lu, expected %lu\n", kind, state, needed, size);
    }
    for (i = size / 2; i < size + GUARD_SIZE && buffer[i] == GUARD_BYTE; i++);
    ok(i == size + GUARD_SIZE, "%s %lu: half: byte %lu of %lu written\n", kind, state, i, size / 2);

    /* Exactly the size it asked for */
    memset(buffer, GUARD_BYTE, size + GUARD_SIZE);
    ret = enum_dependents(unicode, service, state, buffer, size, &needed, &count);
    ok(ret, "%s %lu: error %lu\n", kind, state, GetLastError());
    if (undocumented)
        ok(needed == 0, "%s %lu: needed %lu\n", kind, state, needed);
    ok(count == SVC_COUNT - 1, "%s %lu: count %lu\n", kind, state, count);
    for (i = size; i < size + GUARD_SIZE && buffer[i] == GUARD_BYTE; i++);
    ok(i == size + GUARD_SIZE, "%s %lu: byte %lu of %lu written\n", kind, state, i, size);

    for (i = 0; ret && i < count && i < SVC_COUNT - 1; i++)
    {
        /* The two structures have the same layout */
        ENUM_SERVICE_STATUSW *entry = (ENUM_SERVICE_STATUSW *)buffer + i;
        DWORD first = count * sizeof(*entry);
        WCHAR name[100], display[100];

        if (!is_string_inside(unicode, entry->lpServiceName, buffer, first, size) ||
            !is_string_inside(unicode, entry->lpDisplayName, buffer, first, size))
        {
            ok(FALSE, "%s %lu: %lu: name %p, display name %p, buffer %p\n", kind, state, i,
               entry->lpServiceName, entry->lpDisplayName, buffer);
            continue;
        }
        StringCchPrintfW(name, _countof(name), unicode ? L"%ls" : L"%hs", entry->lpServiceName);
        StringCchPrintfW(display, _countof(display), unicode ? L"%ls" : L"%hs", entry->lpDisplayName);
        for (j = SVC_FIRST; j < SVC_COUNT && wcscmp(name, names[j]); j++);
        ok(j < SVC_COUNT, "%s %lu: %lu: name %ls\n", kind, state, i, name);
        if (j == SVC_COUNT)
            continue;
        ok(order[j] == 0, "%s %lu: %ls is there twice\n", kind, state, name);
        order[j] = i + 1;
        if (services[j].display || undocumented)
            ok(!wcscmp(display, displays[j]), "%s %lu: display name %ls, expected %ls\n", kind, state, display, displays[j]);
        ok(entry->ServiceStatus.dwCurrentState == SERVICE_STOPPED, "%s %lu: %ls: state %lu\n",
           kind, state, name, entry->ServiceStatus.dwCurrentState);
        ok(entry->ServiceStatus.dwServiceType == SERVICE_WIN32_OWN_PROCESS, "%s %lu: %ls: type 0x%lx\n",
           kind, state, name, entry->ServiceStatus.dwServiceType);
    }
    /* The one that has to be stopped first comes first */
    ok(order[SVC_LAST] && order[SVC_LAST] < order[SVC_MIDDLE], "%s %lu: places %lu, %lu\n",
       kind, state, order[SVC_LAST], order[SVC_MIDDLE]);

    HeapFree(GetProcessHeap(), 0, buffer);
}

static void
check_empty(BOOL unicode, SC_HANDLE service, DWORD state, PCSTR what)
{
    ENUM_SERVICE_STATUSW entries[2];
    DWORD needed, count;
    BOOL ret;

    if (undocumented)
    {
        ret = enum_dependents(unicode, service, state, NULL, 0, &needed, &count);
        ok(ret && needed == 0 && count == 0, "%s: no buffer: %d, error %lu, needed %lu, count %lu\n",
           what, ret, GetLastError(), needed, count);
    }
    ret = enum_dependents(unicode, service, state, entries, sizeof(entries), &needed, &count);
    ok(ret && (needed == 0 || !undocumented) && count == 0, "%s: %d, error %lu, needed %lu, count %lu\n",
       what, ret, GetLastError(), needed, count);
}

START_TEST(ServiceDependents)
{
    SC_HANDLE scm, service[SVC_COUNT] = { NULL };
    WCHAR needs[65];
    DWORD tick = GetTickCount();
    BOOL unicode;
    int i;

    undocumented = is_reactos();
    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!scm)
    {
        skip("OpenSCManager failed: %lu\n", GetLastError());
        return;
    }

    /* None of them is ever started */
    for (i = 0; i < SVC_COUNT; i++)
    {
        StringCchPrintfW(names[i], _countof(names[i]), L"RosDpt%ls%lu", services[i].base, tick);
        if (services[i].display)
            StringCchPrintfW(displays[i], _countof(displays[i]), L"%ls %lu", services[i].display, tick);
        else
            StringCchCopyW(displays[i], _countof(displays[i]), names[i]);
        ZeroMemory(needs, sizeof(needs));
        if (services[i].needs >= 0)
            StringCchCopyW(needs, _countof(needs) - 1, names[services[i].needs]);
        service[i] = CreateServiceW(scm, names[i], services[i].display ? displays[i] : NULL, SERVICE_ALL_ACCESS,
                                    SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE,
                                    L"C:\\RosDptNotThere.exe", NULL, NULL, needs, NULL, NULL);
        ok(service[i] != NULL, "CreateService(%ls) failed: %lu\n", names[i], GetLastError());
        if (!service[i])
            goto cleanup;
    }

    for (unicode = FALSE; unicode <= TRUE; unicode++)
    {
        check_list(unicode, service[SVC_NEEDED], SERVICE_STATE_ALL);
        check_list(unicode, service[SVC_NEEDED], SERVICE_INACTIVE);
        check_empty(unicode, service[SVC_NEEDED], SERVICE_ACTIVE, "active");
        check_empty(unicode, service[SVC_LAST], SERVICE_STATE_ALL, "last");
    }

cleanup:
    for (i = SVC_COUNT - 1; i >= 0; i--)
    {
        if (!service[i])
            continue;
        ok(DeleteService(service[i]), "DeleteService(%ls) failed: %lu\n", names[i], GetLastError());
        CloseServiceHandle(service[i]);
    }
    CloseServiceHandle(scm);
}
