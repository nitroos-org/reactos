/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls that return data through the caller's buffers, with valid buffers: the LUID of
 *              NtAllocateLocallyUniqueId, the descriptor of NtQuerySecurityObject (too small and right size),
 *              NtQueryAttributesFile, NtQueryObject(ObjectBasicInformation), NtDeleteValueKey and the region
 *              size of NtFreeVirtualMemory.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <winbase.h>
#include <winreg.h>

static void TestLuid(void)
{
    LUID a = {0, 0}, b = {0, 0};
    NTSTATUS Status;

    Status = NtAllocateLocallyUniqueId(&a);
    ok_hex(Status, STATUS_SUCCESS);
    Status = NtAllocateLocallyUniqueId(&b);
    ok_hex(Status, STATUS_SUCCESS);
    ok(a.LowPart != 0 || a.HighPart != 0, "LUID is zero\n");
    ok(*(LONGLONG *)&b > *(LONGLONG *)&a, "LUIDs do not increase: %lx:%lx, %lx:%lx\n",
       a.HighPart, a.LowPart, b.HighPart, b.LowPart);
}

static void TestSecurity(PCSTR What, HANDLE Handle)
{
    NTSTATUS Status;
    ULONG Needed = 0, Again = 0;
    PVOID Sd;

    Status = NtQuerySecurityObject(Handle, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION, NULL, 0, &Needed);
    ok(Status == STATUS_BUFFER_TOO_SMALL, "%s: query with no buffer 0x%08lx\n", What, Status);
    ok(Needed != 0, "%s: no length\n", What);
    if (!Needed)
        return;

    Sd = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Needed);
    Status = NtQuerySecurityObject(Handle, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION, Sd, Needed - 1, &Again);
    ok(Status == STATUS_BUFFER_TOO_SMALL, "%s: query with a short buffer 0x%08lx\n", What, Status);
    ok(Again == Needed, "%s: length %lu then %lu\n", What, Needed, Again);

    Again = 0;
    Status = NtQuerySecurityObject(Handle, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION, Sd, Needed, &Again);
    ok_hex(Status, STATUS_SUCCESS);
    ok(Again == Needed, "%s: length %lu then %lu\n", What, Needed, Again);
    if (NT_SUCCESS(Status))
        ok(RtlValidSecurityDescriptor(Sd), "%s: not a valid descriptor\n", What);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Sd);
}

/* A query on a handle of a type whose file system answers in its own way: it either gives a valid descriptor or a plain refusal */
static void TestSecurityFs(PCSTR What, HANDLE Handle)
{
    NTSTATUS Status;
    ULONG Needed = 0, Again = 0;
    PVOID Sd;

    Status = NtQuerySecurityObject(Handle, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION, NULL, 0, &Needed);
    trace("%s: query with no buffer 0x%08lx, length %lu\n", What, Status, Needed);
    if (Status != STATUS_BUFFER_TOO_SMALL || !Needed)
        return;

    Sd = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Needed);
    Status = NtQuerySecurityObject(Handle, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION, Sd, Needed, &Again);
    trace("%s: query 0x%08lx, length %lu\n", What, Status, Again);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
        ok(RtlValidSecurityDescriptor(Sd), "%s: not a valid descriptor\n", What);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Sd);
}

static void TestSecurityFsObjects(void)
{
    HANDLE hPipe, hSlot, hDev;

    hPipe = CreateNamedPipeW(L"\\\\.\\pipe\\NtCallerBuffersPipe", PIPE_ACCESS_DUPLEX | READ_CONTROL,
                             PIPE_TYPE_BYTE | PIPE_WAIT, 1, 256, 256, 0, NULL);
    ok(hPipe != INVALID_HANDLE_VALUE, "pipe\n");
    if (hPipe != INVALID_HANDLE_VALUE)
    {
        TestSecurityFs("pipe", hPipe);
        CloseHandle(hPipe);
    }

    hSlot = CreateMailslotW(L"\\\\.\\mailslot\\NtCallerBuffersSlot", 0, 0, NULL);
    ok(hSlot != INVALID_HANDLE_VALUE, "mailslot\n");
    if (hSlot != INVALID_HANDLE_VALUE)
    {
        TestSecurityFs("mailslot", hSlot);
        CloseHandle(hSlot);
    }

    hDev = CreateFileW(L"\\\\.\\NUL", READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hDev != INVALID_HANDLE_VALUE)
    {
        TestSecurityFs("device", hDev);
        CloseHandle(hDev);
    }
    else
        skip("no device handle\n");
}

static void TestSecurityObjects(void)
{
    WCHAR Path[MAX_PATH];
    HANDLE hFile, hEvent;
    HKEY hKey;
    HANDLE hProc;

    GetTempPathW(MAX_PATH, Path);
    lstrcatW(Path, L"NtCallerBuffers.tmp");
    hFile = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE | READ_CONTROL, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "temp file\n");
    if (hFile != INVALID_HANDLE_VALUE)
    {
        TestSecurity("file", hFile);
        CloseHandle(hFile);
    }

    hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    ok(hEvent != NULL, "event\n");
    if (hEvent)
    {
        TestSecurity("event", hEvent);
        CloseHandle(hEvent);
    }

    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\NtCallerBuffersApitest", 0, NULL, 0,
                        KEY_ALL_ACCESS | READ_CONTROL, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        TestSecurity("key", hKey);
        RegCloseKey(hKey);
        RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\NtCallerBuffersApitest");
    }
    else
        skip("no key\n");

    hProc = OpenProcess(PROCESS_QUERY_INFORMATION | READ_CONTROL, FALSE, GetCurrentProcessId());
    ok(hProc != NULL, "process\n");
    if (hProc)
    {
        TestSecurity("process", hProc);
        CloseHandle(hProc);
    }
}

static void TestAttributes(void)
{
    WCHAR Dos[MAX_PATH], Nt[MAX_PATH + 8];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Oa;
    FILE_BASIC_INFORMATION Basic;
    NTSTATUS Status;

    GetSystemDirectoryW(Dos, MAX_PATH);
    lstrcatW(Dos, L"\\ntdll.dll");
    lstrcpyW(Nt, L"\\??\\");
    lstrcatW(Nt, Dos);
    RtlInitUnicodeString(&Name, Nt);
    InitializeObjectAttributes(&Oa, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    RtlFillMemory(&Basic, sizeof(Basic), 0x55);
    Status = NtQueryAttributesFile(&Oa, &Basic);
    ok_hex(Status, STATUS_SUCCESS);
    ok(Basic.FileAttributes != 0x55555555 && Basic.FileAttributes != 0, "attributes %lx\n", Basic.FileAttributes);
    ok(Basic.LastWriteTime.QuadPart != 0, "no write time\n");

    lstrcatW(Nt, L".missing");
    RtlInitUnicodeString(&Name, Nt);
    Status = NtQueryAttributesFile(&Oa, &Basic);
    ok_hex(Status, STATUS_OBJECT_NAME_NOT_FOUND);
}

static void TestObjectBasic(void)
{
    HANDLE hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    OBJECT_BASIC_INFORMATION Info;
    ULONG Length = 0;
    NTSTATUS Status;

    ok(hEvent != NULL, "event\n");
    if (!hEvent)
        return;
    RtlFillMemory(&Info, sizeof(Info), 0x55);
    Status = NtQueryObject(hEvent, ObjectBasicInformation, &Info, sizeof(Info), &Length);
    ok_hex(Status, STATUS_SUCCESS);
    ok(Length == sizeof(Info), "length %lu\n", Length);
    ok(Info.HandleCount >= 1 && Info.PointerCount >= 1, "counts %lu %lu\n", Info.HandleCount, Info.PointerCount);
    ok(Info.GrantedAccess != 0, "access\n");
    CloseHandle(hEvent);
}

static void TestDeleteValue(void)
{
    HKEY hKey;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"PfValue");
    DWORD Data = 1;
    NTSTATUS Status;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\NtCallerBuffersApitest", 0, NULL, 0, KEY_ALL_ACCESS,
                        NULL, &hKey, NULL) != ERROR_SUCCESS)
    {
        skip("no key\n");
        return;
    }
    ok(RegSetValueExW(hKey, L"PfValue", 0, REG_DWORD, (PBYTE)&Data, sizeof(Data)) == ERROR_SUCCESS, "set\n");
    Status = NtDeleteValueKey(hKey, &Name);
    ok_hex(Status, STATUS_SUCCESS);
    Status = NtDeleteValueKey(hKey, &Name);
    ok_hex(Status, STATUS_OBJECT_NAME_NOT_FOUND);
    RegCloseKey(hKey);
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\NtCallerBuffersApitest");
}

static void TestFree(void)
{
    PVOID Base = NULL;
    SIZE_T Size = 0x2000;
    NTSTATUS Status;

    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Base, 0, &Size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    ok(Size == 0x2000, "allocated %Iu\n", Size);

    Size = 0x1000;
    Status = NtFreeVirtualMemory(NtCurrentProcess(), &Base, &Size, MEM_DECOMMIT);
    ok_hex(Status, STATUS_SUCCESS);
    ok(Size == 0x1000, "decommitted %Iu\n", Size);

    Size = 0;
    Status = NtFreeVirtualMemory(NtCurrentProcess(), &Base, &Size, MEM_RELEASE);
    ok_hex(Status, STATUS_SUCCESS);
    ok(Size == 0x2000, "released %Iu\n", Size);
}

static void TestPnp(void)
{
    PLUGPLAY_CONTROL_CLASS_ASSOCIATION_DATA Assoc;
    WCHAR Instance[] = L"ROOT\\NOSUCHDEVICE\\0000";
    WCHAR Link[128];
    GUID Guid = {0x12345678, 0x1234, 0x5678, {1, 2, 3, 4, 5, 6, 7, 8}};
    NTSTATUS Status;

    BOOLEAN WasEnabled;

    RtlAdjustPrivilege(SE_TCB_PRIVILEGE, TRUE, FALSE, &WasEnabled);
    RtlZeroMemory(&Assoc, sizeof(Assoc));
    Assoc.Register = TRUE;
    Status = NtPlugPlayControl(PlugPlayControlDeviceClassAssociation, &Assoc, sizeof(Assoc));
    if (Status == STATUS_PRIVILEGE_NOT_HELD)
    {
        skip("no privilege\n");
        return;
    }
    ok_hex(Status, STATUS_INVALID_PARAMETER);

    /* The unregister form is not implemented */
    Assoc.Register = FALSE;
    Status = NtPlugPlayControl(PlugPlayControlDeviceClassAssociation, &Assoc, sizeof(Assoc));
    ok_hex(Status, STATUS_NOT_IMPLEMENTED);
    Assoc.Register = TRUE;

    RtlInitUnicodeString(&Assoc.DeviceInstance, Instance);
    Assoc.InterfaceGuid = NULL;
    Status = NtPlugPlayControl(PlugPlayControlDeviceClassAssociation, &Assoc, sizeof(Assoc));
    ok_hex(Status, STATUS_INVALID_PARAMETER);

    Assoc.InterfaceGuid = &Guid;
    Assoc.SymbolicLinkName = Link;
    Assoc.SymbolicLinkNameLength = sizeof(Link);
    Status = NtPlugPlayControl(PlugPlayControlDeviceClassAssociation, &Assoc, sizeof(Assoc));
    ok_hex(Status, STATUS_NO_SUCH_DEVICE);
}

START_TEST(NtCallerBuffers)
{
    TestPnp();
    TestLuid();
    TestSecurityObjects();
    TestSecurityFsObjects();
    TestAttributes();
    TestObjectBasic();
    TestDeleteValue();
    TestFree();
}
