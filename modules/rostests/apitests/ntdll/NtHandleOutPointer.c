/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Calls that return a new handle, given a handle variable the caller cannot write
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Each call is made with a read-only page, NULL and an address above the highest user address as the place for the new handle: it
 * returns STATUS_ACCESS_VIOLATION, the system stays up, and the handle count of the process afterwards is not lower
 * and at most one higher than before (a call that fails after the handle exists may leave it in the table, the caller
 * having no value to close it with). A valid call still returns its handle, which the row closes.
 */

#include "precomp.h"

typedef NTSTATUS (*CALL)(PHANDLE Out);

/* wait and wake */
#define KEYED_EVENT_ACCESS 3

static WCHAR g_EventName[64];
static WCHAR g_PortName[64];
static UNICODE_STRING g_EventNameString;
static OBJECT_ATTRIBUTES g_EventAttributes;

static NTSTATUS CreateKeyedEvent(PHANDLE Out)
{
    return NtCreateKeyedEvent(Out, KEYED_EVENT_ACCESS, &g_EventAttributes, 0);
}

static NTSTATUS OpenKeyedEvent(PHANDLE Out)
{
    return NtOpenKeyedEvent(Out, KEYED_EVENT_ACCESS, &g_EventAttributes);
}

static NTSTATUS CreatePort(PHANDLE Out)
{
    OBJECT_ATTRIBUTES Attributes;

    InitializeObjectAttributes(&Attributes, NULL, 0, NULL, NULL);
    return NtCreatePort(Out, &Attributes, 0, 0x100, 0);
}

static NTSTATUS SecureConnectPort(PHANDLE Out)
{
    UNICODE_STRING Name;
    SECURITY_QUALITY_OF_SERVICE Qos;

    RtlInitUnicodeString(&Name, g_PortName);
    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityImpersonation;
    Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
    Qos.EffectiveOnly = FALSE;
    return NtSecureConnectPort(Out, &Name, &Qos, NULL, NULL, NULL, NULL, NULL, NULL);
}

static NTSTATUS AcceptConnectPort(PHANDLE Out)
{
    PORT_MESSAGE Message;

    RtlZeroMemory(&Message, sizeof(Message));
    return NtAcceptConnectPort(Out, NULL, &Message, FALSE, NULL, NULL);
}

static NTSTATUS CreatePowerRequest(PHANDLE Out)
{
    return NtPowerInformation(PowerRequestCreate, NULL, 0, Out, sizeof(HANDLE));
}

static NTSTATUS GetNextProcess(PHANDLE Out)
{
    return NtGetNextProcess(NULL, PROCESS_QUERY_LIMITED_INFORMATION, 0, 0, Out);
}

static NTSTATUS GetNextThread(PHANDLE Out)
{
    return NtGetNextThread(NtCurrentProcess(), NULL, THREAD_QUERY_LIMITED_INFORMATION, 0, 0, Out);
}

static NTSTATUS QueryDebugObjectHandle(PHANDLE Out)
{
    return NtQueryInformationProcess(NtCurrentProcess(), ProcessDebugObjectHandle, Out, sizeof(HANDLE), NULL);
}

static CONTEXT g_Context;
static INITIAL_TEB g_InitialTeb;
static PVOID g_Stack;

static DWORD WINAPI ThreadStart(PVOID Param)
{
    return 0;
}

static NTSTATUS CreateThread_(PHANDLE Out)
{
    CLIENT_ID ClientId;

    return NtCreateThread(Out, THREAD_ALL_ACCESS, NULL, NtCurrentProcess(), &ClientId, &g_Context, &g_InitialTeb, TRUE);
}

static const struct
{
    const char *Name;
    CALL Call;
    NTSTATUS ValidStatus;   /* what the call returns with a writable variable */
    BOOLEAN ValidHasHandle; /* the handle it returns has to be closed */
} g_Cases[] =
{
    { "NtCreateKeyedEvent", CreateKeyedEvent, STATUS_SUCCESS, TRUE },
    { "NtOpenKeyedEvent", OpenKeyedEvent, STATUS_SUCCESS, TRUE },
    { "NtCreatePort", CreatePort, STATUS_SUCCESS, TRUE },
    { "NtSecureConnectPort", SecureConnectPort, STATUS_OBJECT_NAME_NOT_FOUND, FALSE },
    { "NtAcceptConnectPort", AcceptConnectPort, STATUS_INVALID_CID, FALSE },
    { "NtPowerInformation(PowerRequestCreate)", CreatePowerRequest, STATUS_SUCCESS, TRUE },
    { "NtGetNextProcess", GetNextProcess, STATUS_SUCCESS, TRUE },
    { "NtGetNextThread", GetNextThread, STATUS_SUCCESS, TRUE },
    { "NtCreateThread", CreateThread_, STATUS_SUCCESS, TRUE },
    { "NtQueryInformationProcess(ProcessDebugObjectHandle)", QueryDebugObjectHandle, STATUS_PORT_NOT_SET, FALSE },
};

static ULONG GetHandleCount(void)
{
    ULONG Count = 0;
    NTSTATUS Status;

    Status = NtQueryInformationProcess(NtCurrentProcess(), ProcessHandleCount, &Count, sizeof(Count), NULL);
    ok_hex(Status, STATUS_SUCCESS);
    return Count;
}

START_TEST(NtHandleOutPointer)
{
    SYSTEM_INFO SystemInfo;
    PVOID ReadOnlyPage;
    PHANDLE Bad[3];
    const char *BadName[3] = { "a read-only page", "NULL", "an address above the highest user address" };
    ULONG i, j, Before, After;
    NTSTATUS Status;
    HANDLE Keeper = NULL, Handle;

    g_Stack = VirtualAlloc(NULL, 0x10000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(g_Stack != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!g_Stack)
        return;
    RtlZeroMemory(&g_InitialTeb, sizeof(g_InitialTeb));
    g_InitialTeb.StackBase = (PUCHAR)g_Stack + 0x10000;
    g_InitialTeb.StackLimit = g_Stack;
    g_InitialTeb.AllocatedStackBase = g_Stack;
    RtlZeroMemory(&g_Context, sizeof(g_Context));
    RtlInitializeContext(NtCurrentProcess(), &g_Context, NULL, ThreadStart, g_InitialTeb.StackBase);

    GetSystemInfo(&SystemInfo);
    ReadOnlyPage = VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READONLY);
    ok(ReadOnlyPage != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!ReadOnlyPage)
        return;
    Bad[0] = ReadOnlyPage;
    Bad[1] = NULL;
    Bad[2] = (PHANDLE)((PUCHAR)SystemInfo.lpMaximumApplicationAddress + 0x1001);

    StringCchPrintfW(g_EventName, ARRAYSIZE(g_EventName), L"\\BaseNamedObjects\\HandleOutKe%lu", GetCurrentProcessId());
    StringCchPrintfW(g_PortName, ARRAYSIZE(g_PortName), L"\\HandleOutNoPort%lu", GetCurrentProcessId());
    RtlInitUnicodeString(&g_EventNameString, g_EventName);
    InitializeObjectAttributes(&g_EventAttributes, &g_EventNameString, OBJ_CASE_INSENSITIVE, NULL, NULL);

    /* The keyed event the open calls find */
    Status = NtCreateKeyedEvent(&Keeper, KEYED_EVENT_ACCESS, &g_EventAttributes, 0);
    ok_hex(Status, STATUS_SUCCESS);

    for (i = 0; i < ARRAYSIZE(g_Cases); i++)
    {
        /* the row the create call has to skip: it would collide with the keeper */
        if (g_Cases[i].Call == CreateKeyedEvent)
        {
            if (Keeper)
                NtClose(Keeper);
            Keeper = NULL;
        }

        for (j = 0; j < ARRAYSIZE(Bad); j++)
        {
            Before = GetHandleCount();
            Status = g_Cases[i].Call(Bad[j]);
            After = GetHandleCount();
            ok(Status == STATUS_ACCESS_VIOLATION, "%s with %s: 0x%08lx, expected STATUS_ACCESS_VIOLATION\n",
               g_Cases[i].Name, BadName[j], Status);
            ok(After >= Before && After <= Before + 1, "%s with %s: handle count %lu -> %lu\n",
               g_Cases[i].Name, BadName[j], Before, After);
        }

        Handle = (HANDLE)(ULONG_PTR)0x55555555;
        Status = g_Cases[i].Call(&Handle);
        ok(Status == g_Cases[i].ValidStatus, "%s with a writable variable: 0x%08lx, expected 0x%08lx\n",
           g_Cases[i].Name, Status, g_Cases[i].ValidStatus);
        if (g_Cases[i].ValidHasHandle && NT_SUCCESS(Status))
        {
            ok(Handle != (HANDLE)(ULONG_PTR)0x55555555 && Handle != NULL, "%s: handle %p\n", g_Cases[i].Name, Handle);
            if (g_Cases[i].Call == CreateThread_)
                NtTerminateThread(Handle, 0);
            NtClose(Handle);
        }

        /* the keyed event was closed above: make it again for the open call */
        if (g_Cases[i].Call == CreateKeyedEvent)
        {
            Status = NtCreateKeyedEvent(&Keeper, KEYED_EVENT_ACCESS, &g_EventAttributes, 0);
            ok_hex(Status, STATUS_SUCCESS);
        }
    }

    if (Keeper)
        NtClose(Keeper);
    VirtualFree(ReadOnlyPage, 0, MEM_RELEASE);
    VirtualFree(g_Stack, 0, MEM_RELEASE);
}
