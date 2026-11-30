/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GetProcAddress of a loaded, initialised module does not wait for the loader lock
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@e2b.dev>
 *
 * A program that calls GetProcAddress with one of its own locks held, while another thread holds the loader lock
 * and waits for that lock in code of the program that the loader calls (a DLL load notification, a hook of the
 * section mapping, a DLL entry point), deadlocks when GetProcAddress waits for the loader lock. The first test is
 * that shape with a load notification and an SRW lock; the notification gives up after HOOK_LIMIT_MS, so a
 * GetProcAddress that waits fails the test instead of hanging it.
 *
 * Not measured on Windows: whether GetProcAddress waits for the loader lock there (for a plain export, a forwarder,
 * a module whose entry point has not returned yet, a module whose DLL_PROCESS_DETACH runs). The rows that depend on
 * it are marked; the others check results that do not depend on the lock.
 */

#include "precomp.h"
#include <ndk/ldrfuncs.h>

#define HOLD_MS         2000
#define FAST_MS         500     /* "at once": far below the time the lock is held */
#define HOOK_LIMIT_MS   10000   /* the notification gives up waiting for the program lock after this */

typedef struct _GPA_LOADED_DATA
{
    ULONG Flags;
    PCUNICODE_STRING FullDllName;
    PCUNICODE_STRING BaseDllName;
    PVOID DllBase;
    ULONG SizeOfImage;
} GPA_LOADED_DATA;

typedef VOID (NTAPI *GPA_NOTIFICATION)(ULONG Reason, const GPA_LOADED_DATA *Data, PVOID Context);
typedef NTSTATUS (NTAPI *FN_LdrRegisterDllNotification)(ULONG, GPA_NOTIFICATION, PVOID, PVOID *);
typedef NTSTATUS (NTAPI *FN_LdrUnregisterDllNotification)(PVOID);
typedef VOID (NTAPI *FN_SrwLock)(PVOID);
typedef BOOLEAN (NTAPI *FN_SrwTry)(PVOID);

static FN_LdrRegisterDllNotification pLdrRegisterDllNotification;
static FN_LdrUnregisterDllNotification pLdrUnregisterDllNotification;
static FN_SrwLock pRtlAcquireSRWLockExclusive, pRtlReleaseSRWLockExclusive, pRtlReleaseSRWLockShared;
static FN_SrwTry pRtlTryAcquireSRWLockShared;

static HMODULE g_Kernel32, g_Ntdll;

/* The program's own lock, and what the notification saw */
static PVOID g_ProgramLock;
static volatile LONG g_HookWantsLock, g_HookTimedOut;
static HANDLE g_InHook;
static PVOID volatile g_NotifiedBase;
static PVOID g_NotificationCookie;

static
VOID
NTAPI
Notification(ULONG Reason, const GPA_LOADED_DATA *Data, PVOID Context)
{
    static const UNICODE_STRING Name = RTL_CONSTANT_STRING(L"gpablock_dll.dll");
    DWORD Start;
    BOOLEAN Got = FALSE;

    UNREFERENCED_PARAMETER(Context);
    if (Reason != 1 /* LDR_DLL_NOTIFICATION_REASON_LOADED */ || !Data->BaseDllName ||
        !RtlEqualUnicodeString(Data->BaseDllName, &Name, TRUE))
    {
        return;
    }
    g_NotifiedBase = Data->DllBase;
    if (!g_HookWantsLock)
        return;

    /* As a program's hook of the loader does: wait for a lock of the program */
    SetEvent(g_InHook);
    Start = GetTickCount();
    while (!(Got = pRtlTryAcquireSRWLockShared(&g_ProgramLock)))
    {
        if (GetTickCount() - Start > HOOK_LIMIT_MS)
            break;
        Sleep(1);
    }
    if (Got)
        pRtlReleaseSRWLockShared(&g_ProgramLock);
    else
        InterlockedExchange(&g_HookTimedOut, 1);
}

static HMODULE g_Block;

static
DWORD
WINAPI
LoadThread(LPVOID Parameter)
{
    g_Block = LoadLibraryW((PCWSTR)Parameter);
    return 0;
}

static
DWORD
WINAPI
FreeThread(LPVOID Parameter)
{
    FreeLibrary((HMODULE)Parameter);
    return 0;
}

static WORD ExportOrdinal(HMODULE Module, PCSTR Name)
{
    PIMAGE_EXPORT_DIRECTORY Directory;
    PULONG Names;
    PUSHORT Ordinals;
    ULONG Size, i;

    Directory = RtlImageDirectoryEntryToData(Module, TRUE, IMAGE_DIRECTORY_ENTRY_EXPORT, &Size);
    if (!Directory)
        return 0;
    Names = (PULONG)((PBYTE)Module + Directory->AddressOfNames);
    Ordinals = (PUSHORT)((PBYTE)Module + Directory->AddressOfNameOrdinals);
    for (i = 0; i < Directory->NumberOfNames; i++)
    {
        if (!strcmp((PCSTR)Module + Names[i], Name))
            return (WORD)(Directory->Base + Ordinals[i]);
    }
    return 0;
}

static BOOL InModule(PVOID Address, HMODULE Module)
{
    PIMAGE_NT_HEADERS Headers = RtlImageNtHeader(Module);

    return Headers && ((ULONG_PTR)Address >= (ULONG_PTR)Module) &&
           ((ULONG_PTR)Address < (ULONG_PTR)Module + Headers->OptionalHeader.SizeOfImage);
}

/* The Firefox shape: this thread holds the program lock and asks for an export while the loading thread waits for
   that lock in a load notification (the loader lock held) */
static
VOID
TestProgramLockRing(VOID)
{
    PVOID Expected, Got;
    HANDLE Loader;
    DWORD Start, Elapsed;

    if (!g_NotificationCookie || !pRtlTryAcquireSRWLockShared || !pRtlAcquireSRWLockExclusive)
    {
        skip("No DLL load notifications or SRW locks\n");
        return;
    }

    Expected = (PVOID)GetProcAddress(g_Kernel32, "GetTickCount");
    g_InHook = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_Block = NULL;
    g_HookTimedOut = 0;
    InterlockedExchange(&g_HookWantsLock, 1);

    pRtlAcquireSRWLockExclusive(&g_ProgramLock);
    Loader = CreateThread(NULL, 0, LoadThread, (LPVOID)L"gpablock_dll.dll", 0, NULL);
    if (!Loader || WaitForSingleObject(g_InHook, 10000) != WAIT_OBJECT_0)
    {
        pRtlReleaseSRWLockExclusive(&g_ProgramLock);
        skip("The load notification of gpablock_dll.dll did not come\n");
    }
    else
    {
        Start = GetTickCount();
        Got = (PVOID)GetProcAddress(g_Kernel32, "GetTickCount");
        Elapsed = GetTickCount() - Start;
        pRtlReleaseSRWLockExclusive(&g_ProgramLock);

        ok(Got == Expected, "GetProcAddress(kernel32, GetTickCount) = %p, expected %p\n", Got, Expected);
        ok(Elapsed < FAST_MS, "GetProcAddress waited %lu ms for the loader lock while the loader waited for the program's lock\n",
           Elapsed);
    }
    if (Loader)
    {
        ok(WaitForSingleObject(Loader, 30000) == WAIT_OBJECT_0, "The loading thread did not finish\n");
        CloseHandle(Loader);
    }
    ok(!g_HookTimedOut, "The notification gave up after %d ms: the program lock and the loader lock deadlocked\n",
       HOOK_LIMIT_MS);
    ok(g_Block != NULL, "LoadLibraryW(gpablock_dll.dll) failed\n");
    InterlockedExchange(&g_HookWantsLock, 0);
    if (g_Block)
        FreeLibrary(g_Block);
    CloseHandle(g_InHook);
}

/* Another thread holds the loader lock in the entry point of Dll (DLL_PROCESS_ATTACH, or DLL_PROCESS_DETACH of
   Unload), which waits until HOLD_MS after it entered */
typedef struct _BLOCKER
{
    HANDLE Entered, Go, Ready, Releaser, Worker;
    volatile DWORD GoTick;
} BLOCKER;

static
DWORD
WINAPI
ReleaseLater(LPVOID Parameter)
{
    BLOCKER *Blocker = Parameter;

    SetEvent(Blocker->Ready);
    if (WaitForSingleObject(Blocker->Entered, 10000) == WAIT_OBJECT_0)
        Sleep(HOLD_MS);
    Blocker->GoTick = GetTickCount();
    SetEvent(Blocker->Go);
    return 0;
}

static HANDLE CreateNamedEvent(PCWSTR Prefix)
{
    WCHAR Name[64];

    StringCchPrintfW(Name, _countof(Name), L"%s%lu", Prefix, GetCurrentProcessId());
    return CreateEventW(NULL, TRUE, FALSE, Name);
}

/* Starts the blocking entry point: a load of Dll (Unload NULL) or the unload of Unload */
static
BOOL
StartBlocker(BLOCKER *Blocker, PCWSTR EnteredPrefix, PCWSTR GoPrefix, PCWSTR Dll, HMODULE Unload)
{
    ZeroMemory(Blocker, sizeof(*Blocker));
    Blocker->Entered = CreateNamedEvent(EnteredPrefix);
    Blocker->Go = CreateNamedEvent(GoPrefix);
    Blocker->Ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_Block = NULL;
    if (!Blocker->Entered || !Blocker->Go || !Blocker->Ready)
        return FALSE;
    /* Both threads exist before the lock is taken: a new thread waits for the loader lock itself */
    Blocker->Releaser = CreateThread(NULL, 0, ReleaseLater, Blocker, 0, NULL);
    if (!Blocker->Releaser || WaitForSingleObject(Blocker->Ready, 10000) != WAIT_OBJECT_0)
        return FALSE;
    if (Unload)
        Blocker->Worker = CreateThread(NULL, 0, FreeThread, Unload, 0, NULL);
    else
        Blocker->Worker = CreateThread(NULL, 0, LoadThread, (LPVOID)Dll, 0, NULL);
    return Blocker->Worker && WaitForSingleObject(Blocker->Entered, 10000) == WAIT_OBJECT_0;
}

static
VOID
StopBlocker(BLOCKER *Blocker)
{
    if (Blocker->Go)
        SetEvent(Blocker->Go);
    if (Blocker->Worker)
    {
        WaitForSingleObject(Blocker->Worker, 30000);
        CloseHandle(Blocker->Worker);
    }
    if (Blocker->Releaser)
    {
        WaitForSingleObject(Blocker->Releaser, 30000);
        CloseHandle(Blocker->Releaser);
    }
    if (Blocker->Entered)
        CloseHandle(Blocker->Entered);
    if (Blocker->Go)
        CloseHandle(Blocker->Go);
    if (Blocker->Ready)
        CloseHandle(Blocker->Ready);
}

typedef enum _ROW
{
    PlainByName,
    PlainByOrdinal,
    NtdllByName,
    NtdllLdr,
    Missing,
    ForwarderToNtdll,
    ForwarderOfDllToKernel32,
} ROW;

static HMODULE g_Gpa;   /* gpablock_dll.dll, loaded and initialised, for the forwarder row */

static BOOL CallRow(ROW Row, PVOID Expected)
{
    PVOID Got = NULL;

    switch (Row)
    {
        case PlainByName:
            Got = (PVOID)GetProcAddress(g_Kernel32, "GetTickCount");
            break;
        case PlainByOrdinal:
            Got = (PVOID)GetProcAddress(g_Kernel32, (LPCSTR)(ULONG_PTR)ExportOrdinal(g_Kernel32, "GetTickCount"));
            break;
        case NtdllByName:
            Got = (PVOID)GetProcAddress(g_Ntdll, "NtClose");
            break;
        case NtdllLdr:
        {
            ANSI_STRING Name = RTL_CONSTANT_STRING("NtClose");

            if (!NT_SUCCESS(LdrGetProcedureAddress(g_Ntdll, &Name, 0, &Got)))
                Got = NULL;
            break;
        }
        case Missing:
            SetLastError(0xdeadbeef);
            Got = (PVOID)GetProcAddress(g_Kernel32, "gpa_no_such_export");
            return (Got == NULL) && (GetLastError() == ERROR_PROC_NOT_FOUND);
        case ForwarderToNtdll:
            Got = (PVOID)GetProcAddress(g_Kernel32, "HeapAlloc");
            break;
        case ForwarderOfDllToKernel32:
            Got = (PVOID)GetProcAddress(g_Gpa, "GpaFwdTick");
            break;
    }
    return (Got != NULL) && (Got == Expected);
}

/* Each row while another thread's DLL entry point blocks with the loader lock held */
static
VOID
TestEntryPointBlocks(VOID)
{
    static const struct
    {
        ROW Row;
        PCSTR Name;
        BOOL Todo;
    } Rows[] =
    {
        { PlainByName,              "GetProcAddress(kernel32, GetTickCount)",                            FALSE },
        { PlainByOrdinal,           "GetProcAddress(kernel32, ordinal of GetTickCount)",                 FALSE },
        { NtdllByName,              "GetProcAddress(ntdll, NtClose)",                                    FALSE },
        { NtdllLdr,                 "LdrGetProcedureAddress(ntdll, NtClose)",                            FALSE },
        { Missing,                  "GetProcAddress(kernel32, an export that does not exist)",           FALSE },
        { ForwarderToNtdll,         "GetProcAddress(kernel32, HeapAlloc) (a forwarder to ntdll)",        FALSE },
        /* A forwarder to a module other than ntdll waits for the loader lock here: it may need to load its target */
        { ForwarderOfDllToKernel32, "GetProcAddress(gpablock_dll, GpaFwdTick) (a forwarder to kernel32)", TRUE },
    };
    PVOID Expected[_countof(Rows)];
    BLOCKER Blocker;
    BOOL Result;
    DWORD Start, Elapsed;
    ULONG i;

    g_Gpa = LoadLibraryW(L"gpablock_dll.dll");
    ok(g_Gpa != NULL, "LoadLibraryW(gpablock_dll.dll) failed: %lu\n", GetLastError());
    if (!g_Gpa)
        return;

    /* The answers without contention */
    for (i = 0; i < _countof(Rows); i++)
    {
        switch (Rows[i].Row)
        {
            case PlainByName:
            case PlainByOrdinal:
            case ForwarderOfDllToKernel32:
                Expected[i] = (PVOID)GetProcAddress(g_Kernel32, "GetTickCount");
                break;
            case NtdllByName:
            case NtdllLdr:
                Expected[i] = (PVOID)GetProcAddress(g_Ntdll, "NtClose");
                break;
            case ForwarderToNtdll:
                Expected[i] = (PVOID)GetProcAddress(g_Ntdll, "RtlAllocateHeap");
                break;
            default:
                Expected[i] = NULL;
                break;
        }
        ok(CallRow(Rows[i].Row, Expected[i]), "%s: wrong answer without contention\n", Rows[i].Name);
    }

    for (i = 0; i < _countof(Rows); i++)
    {
        /* gmhblock_dll.dll's entry point blocks the loader lock (created by GetModuleHandleLoaderLock's helper) */
        if (!StartBlocker(&Blocker, L"GmhEntered.", L"GmhRelease.", L"gmhblock_dll.dll", NULL))
        {
            skip("gmhblock_dll.dll did not enter its entry point\n");
            StopBlocker(&Blocker);
            break;
        }
        Start = GetTickCount();
        Result = CallRow(Rows[i].Row, Expected[i]);
        Elapsed = GetTickCount() - Start;
        StopBlocker(&Blocker);
        if (g_Block)
            FreeLibrary(g_Block);
        else
            ok(0, "LoadLibraryW(gmhblock_dll.dll) failed\n");

        ok(Result, "%s: wrong answer while a DLL entry point blocked\n", Rows[i].Name);
        /* Windows: not measured */
        todo_if(Rows[i].Todo && is_reactos())
            ok(Elapsed < FAST_MS, "%s waited %lu ms while a DLL entry point blocked\n", Rows[i].Name, Elapsed);
    }

    FreeLibrary(g_Gpa);
    g_Gpa = NULL;
}

/* A module whose DLL_PROCESS_ATTACH has not returned: GetProcAddress gives no address of it before it did */
static
VOID
TestNotInitialised(VOID)
{
    LONG (WINAPI *IsInitialised)(VOID);
    BLOCKER Blocker;
    PVOID Base, Got;
    DWORD Returned;

    if (!g_NotificationCookie)
    {
        skip("No DLL load notifications\n");
        return;
    }
    g_NotifiedBase = NULL;
    if (!StartBlocker(&Blocker, L"GpaEnterA.", L"GpaGoA.", L"gpablock_dll.dll", NULL) || !g_NotifiedBase)
    {
        skip("gpablock_dll.dll did not enter its entry point\n");
        StopBlocker(&Blocker);
        if (g_Block)
            FreeLibrary(g_Block);
        return;
    }
    Base = g_NotifiedBase;
    Got = (PVOID)GetProcAddress((HMODULE)Base, "GpaPlain");
    Returned = GetTickCount();
    IsInitialised = (PVOID)GetProcAddress((HMODULE)Base, "GpaIsInitialised");
    StopBlocker(&Blocker);

    ok(Got != NULL && InModule(Got, (HMODULE)Base), "GetProcAddress(GpaPlain) = %p, base %p\n", Got, Base);
    /* Windows: not measured. Here GetProcAddress waits for the load to finish */
    ok(Blocker.GoTick && (LONG)(Returned - Blocker.GoTick) >= 0,
       "GetProcAddress returned an export of a module whose entry point had not returned\n");
    ok(IsInitialised && IsInitialised() == 1, "gpablock_dll.dll is not initialised after GetProcAddress returned\n");
    if (g_Block)
        FreeLibrary(g_Block);
    else
        ok(0, "LoadLibraryW(gpablock_dll.dll) failed\n");
}

/* A module whose DLL_PROCESS_DETACH runs: GetProcAddress gives no address of it */
static
VOID
TestUnloading(VOID)
{
    BLOCKER Blocker;
    HMODULE Module;
    PVOID Got;

    Module = LoadLibraryW(L"gpablock_dll.dll");
    ok(Module != NULL, "LoadLibraryW(gpablock_dll.dll) failed: %lu\n", GetLastError());
    if (!Module)
        return;
    if (!StartBlocker(&Blocker, L"GpaEnterD.", L"GpaGoD.", NULL, Module))
    {
        skip("gpablock_dll.dll did not enter its DLL_PROCESS_DETACH\n");
        StopBlocker(&Blocker);
        return;
    }
    SetLastError(0xdeadbeef);
    Got = (PVOID)GetProcAddress(Module, "GpaPlain");
    StopBlocker(&Blocker);

    /* Windows: not measured. Here GetProcAddress waits for the unload to finish */
    ok(Got == NULL, "GetProcAddress gave %p, an export of a module that was being unloaded\n", Got);
    ok(GetModuleHandleW(L"gpablock_dll.dll") == NULL, "gpablock_dll.dll is still loaded\n");
}

/* Forwarders: to a loaded module, and to a module that the forwarder loads and that stays as long as the DLL does */
static
VOID
TestForwarders(VOID)
{
    HMODULE Module, Target;
    PVOID Got;
    LONG (WINAPI *Function)(VOID);

    Got = (PVOID)GetProcAddress(g_Kernel32, "HeapAlloc");
    ok(Got != NULL && Got == (PVOID)GetProcAddress(g_Ntdll, "RtlAllocateHeap"),
       "GetProcAddress(kernel32, HeapAlloc) = %p, not ntdll's RtlAllocateHeap\n", Got);

    ok(GetModuleHandleW(L"gpafwd_dll.dll") == NULL, "gpafwd_dll.dll is loaded already\n");
    Module = LoadLibraryW(L"gpablock_dll.dll");
    ok(Module != NULL, "LoadLibraryW(gpablock_dll.dll) failed: %lu\n", GetLastError());
    if (!Module)
        return;

    Got = (PVOID)GetProcAddress(Module, "GpaFwdTick");
    ok(Got != NULL && Got == (PVOID)GetProcAddress(g_Kernel32, "GetTickCount"),
       "GetProcAddress(gpablock_dll, GpaFwdTick) = %p, not kernel32's GetTickCount\n", Got);

    Function = (PVOID)GetProcAddress(Module, "GpaFwdLoad");
    Target = GetModuleHandleW(L"gpafwd_dll.dll");
    ok(Function != NULL && Target != NULL && InModule((PVOID)Function, Target),
       "GetProcAddress(gpablock_dll, GpaFwdLoad) = %p, gpafwd_dll.dll at %p\n", Function, Target);
    if (Function)
        ok(Function() == 0x4750, "GpaFwdTarget returned the wrong value\n");
    /* A second lookup takes no second reference */
    ok((PVOID)GetProcAddress(Module, "GpaFwdLoad") == (PVOID)Function, "The second lookup differs\n");

    ok(GetProcAddress(Module, "GpaNoSuchExport") == NULL, "GetProcAddress of a missing export succeeded\n");
    FreeLibrary(Module);
    ok(GetModuleHandleW(L"gpablock_dll.dll") == NULL, "gpablock_dll.dll is still loaded\n");
    ok(GetModuleHandleW(L"gpafwd_dll.dll") == NULL, "gpafwd_dll.dll, the target of a forwarder, is still loaded\n");
}

START_TEST(GetProcAddressLoaderLock)
{
    g_Kernel32 = GetModuleHandleW(L"kernel32.dll");
    g_Ntdll = GetModuleHandleW(L"ntdll.dll");
    pLdrRegisterDllNotification = (PVOID)GetProcAddress(g_Ntdll, "LdrRegisterDllNotification");
    pLdrUnregisterDllNotification = (PVOID)GetProcAddress(g_Ntdll, "LdrUnregisterDllNotification");
    pRtlAcquireSRWLockExclusive = (PVOID)GetProcAddress(g_Ntdll, "RtlAcquireSRWLockExclusive");
    pRtlReleaseSRWLockExclusive = (PVOID)GetProcAddress(g_Ntdll, "RtlReleaseSRWLockExclusive");
    pRtlReleaseSRWLockShared = (PVOID)GetProcAddress(g_Ntdll, "RtlReleaseSRWLockShared");
    pRtlTryAcquireSRWLockShared = (PVOID)GetProcAddress(g_Ntdll, "RtlTryAcquireSRWLockShared");

    if (pLdrRegisterDllNotification && pLdrUnregisterDllNotification)
    {
        NTSTATUS Status = pLdrRegisterDllNotification(0, Notification, NULL, &g_NotificationCookie);

        ok(NT_SUCCESS(Status), "LdrRegisterDllNotification failed: 0x%lx\n", Status);
        if (!NT_SUCCESS(Status))
            g_NotificationCookie = NULL;
    }

    TestForwarders();
    TestProgramLockRing();
    TestEntryPointBlocks();
    TestNotInitialised();
    TestUnloading();

    if (g_NotificationCookie)
        pLdrUnregisterDllNotification(g_NotificationCookie);
}
