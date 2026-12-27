/*
 * PROJECT:     ReactOS Secondary Logon Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     The lifetime of a secondary logon: what was given to it is taken back when its last process is gone
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The program of a secondary logon gets a loaded profile, and entries for its logon SID in the named-object
 * directories of its session if the SID is not the caller's. Many programs are launchers: they start the real
 * program and exit. So none of this goes when the first process exits, but when the logon has no process left:
 * after the first process has exited, the processes of the logon are looked up (one can only be started while
 * another one of it still runs) and waited for, again and again, until there is none.
 *
 * Two things tell which processes count. The profile stays for the processes of the logon session (the
 * authentication id of the token; a token elevated from it has the one of the linked token). The logon SID does
 * not tell them: the program may have the one of its caller, which every process of the caller's session has. The
 * entries were given to a logon SID, so they stay for every process with that SID: a program of this logon may
 * itself have started one of a third account with it.
 *
 * The wait runs in this service's process and keeps the DLL loaded: stopping and starting the service in between
 * changes nothing. If the process itself ends (the entries of a logon then stay), the next start of the service
 * takes the entries of logons without a process out of the named-object directories (SeclSweepNamespaceAccess).
 */

#include "precomp.h"
#include <ndk/setypes.h>
#include <tlhelp32.h>

WINE_DEFAULT_DEBUG_CHANNEL(seclogon);

/* The processes to wait for: those with LogonSid as their logon SID, or if it is NULL those of the logon sessions */
typedef struct _SECL_LOGON_FILTER
{
    PSID LogonSid;
    LUID LogonIds[2];
    DWORD LogonIdCount;
} SECL_LOGON_FILTER, *PSECL_LOGON_FILTER;

/* LogonSid: the one that was given entries, NULL if none was */
typedef struct _SECL_LOGON_WAIT
{
    SECL_NAMESPACE_ACCESS *Namespace;
    HANDLE hProcess;
    HANDLE hToken;
    HANDLE hProfile;
    SECL_LOGON_FILTER Logon;
    PSID LogonSid;
    HMODULE hSelf;
} SECL_LOGON_WAIT, *PSECL_LOGON_WAIT;

/* A heap copy of the logon SID of the token, or NULL. EnabledOnly: not one that the token only has to be denied by */
PSID
SeclGetLogonSid(
    _In_ HANDLE hToken,
    _In_ BOOL EnabledOnly)
{
    PTOKEN_GROUPS Groups = NULL;
    PSID Sid = NULL;
    DWORD Size = 0, i;

    GetTokenInformation(hToken, TokenGroups, NULL, 0, &Size);
    if (Size == 0)
        return NULL;

    Groups = HeapAlloc(GetProcessHeap(), 0, Size);
    if (Groups == NULL)
        return NULL;

    if (GetTokenInformation(hToken, TokenGroups, Groups, Size, &Size))
    {
        for (i = 0; i < Groups->GroupCount; i++)
        {
            if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) != SE_GROUP_LOGON_ID)
                continue;
            if (EnabledOnly &&
                (!(Groups->Groups[i].Attributes & SE_GROUP_ENABLED) ||
                 (Groups->Groups[i].Attributes & SE_GROUP_USE_FOR_DENY_ONLY)))
            {
                break;
            }
            Size = GetLengthSid(Groups->Groups[i].Sid);
            Sid = HeapAlloc(GetProcessHeap(), 0, Size);
            if (Sid != NULL && !CopySid(Size, Sid, Groups->Groups[i].Sid))
            {
                HeapFree(GetProcessHeap(), 0, Sid);
                Sid = NULL;
            }
            break;
        }
    }

    HeapFree(GetProcessHeap(), 0, Groups);
    return Sid;
}

static BOOL
GetLogonId(
    _In_ HANDLE hToken,
    _Out_ PLUID LogonId)
{
    TOKEN_STATISTICS Statistics;
    DWORD Size;

    if (!GetTokenInformation(hToken, TokenStatistics, &Statistics, sizeof(Statistics), &Size))
        return FALSE;
    *LogonId = Statistics.AuthenticationId;
    return TRUE;
}

/* The logon session of hToken, and that of its linked token (what a program of the logon gets when it is elevated) */
static BOOL
GetLogonIds(
    _In_ HANDLE hToken,
    _Out_ PSECL_LOGON_FILTER Filter)
{
    TOKEN_LINKED_TOKEN Linked;
    DWORD Size;

    ZeroMemory(Filter, sizeof(*Filter));
    if (!GetLogonId(hToken, &Filter->LogonIds[0]))
        return FALSE;
    Filter->LogonIdCount = 1;
    if (GetTokenInformation(hToken, TokenLinkedToken, &Linked, sizeof(Linked), &Size) && Linked.LinkedToken != NULL)
    {
        if (GetLogonId(Linked.LinkedToken, &Filter->LogonIds[1]))
            Filter->LogonIdCount = 2;
        CloseHandle(Linked.LinkedToken);
    }
    return TRUE;
}

static BOOL
IsProcessOfLogon(
    _In_ HANDLE hProcess,
    _In_ const SECL_LOGON_FILTER *Filter)
{
    HANDLE hToken;
    LUID LogonId;
    PSID LogonSid;
    DWORD i;
    BOOL Found = FALSE;

    if (!OpenProcessToken(hProcess, TOKEN_QUERY, &hToken))
        return FALSE;
    if (Filter->LogonSid != NULL)
    {
        LogonSid = SeclGetLogonSid(hToken, FALSE);
        if (LogonSid != NULL)
        {
            Found = EqualSid(LogonSid, Filter->LogonSid);
            HeapFree(GetProcessHeap(), 0, LogonSid);
        }
    }
    else if (GetLogonId(hToken, &LogonId))
    {
        for (i = 0; i < Filter->LogonIdCount && !Found; i++)
            Found = RtlEqualLuid(&LogonId, &Filter->LogonIds[i]);
    }
    CloseHandle(hToken);
    return Found;
}

/*
 * Opens (SYNCHRONIZE) up to Max running processes of the logon. Returns how many, or MAXDWORD if the processes
 * could not be listed. More than Max processes: the others are found again once one of these has exited.
 */
static DWORD
OpenLogonProcesses(
    _In_ const SECL_LOGON_FILTER *Filter,
    _Out_writes_(Max) HANDLE *Handles,
    _In_ DWORD Max)
{
    PROCESSENTRY32W Entry;
    HANDLE hSnapshot, hProcess;
    DWORD Count = 0, Self = GetCurrentProcessId();
    BOOL More;

    hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnapshot == INVALID_HANDLE_VALUE)
        return MAXDWORD;
    Entry.dwSize = sizeof(Entry);
    for (More = Process32FirstW(hSnapshot, &Entry); More && Count < Max; More = Process32NextW(hSnapshot, &Entry))
    {
        if (Entry.th32ProcessID == 0 || Entry.th32ProcessID == Self)
            continue;
        hProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION, FALSE, Entry.th32ProcessID);
        if (hProcess == NULL)
            continue;
        /* An exited process stays listed while handles to it are open */
        if (WaitForSingleObject(hProcess, 0) == WAIT_TIMEOUT && IsProcessOfLogon(hProcess, Filter))
            Handles[Count++] = hProcess;
        else
            CloseHandle(hProcess);
    }
    CloseHandle(hSnapshot);
    return Count;
}

/* Returns when no process of the logon is left */
static VOID
WaitForLogonProcesses(
    _In_ const SECL_LOGON_FILTER *Filter)
{
    HANDLE Handles[MAXIMUM_WAIT_OBJECTS];
    DWORD Count, i;

    for (;;)
    {
        Count = OpenLogonProcesses(Filter, Handles, RTL_NUMBER_OF(Handles));
        if (Count == 0)
            break;
        if (Count == MAXDWORD)
        {
            WARN("Cannot list the processes, Error %lu: looking again\n", GetLastError());
            Sleep(1000);
            continue;
        }
        WaitForMultipleObjects(Count, Handles, FALSE, INFINITE);
        for (i = 0; i < Count; i++)
            CloseHandle(Handles[i]);
    }
}

/* Returns when no process has LogonSid as its logon SID any more */
VOID
SeclWaitForLogonSid(
    _In_ PSID LogonSid)
{
    SECL_LOGON_FILTER Filter = { LogonSid };

    WaitForLogonProcesses(&Filter);
}

static DWORD
WINAPI
WaitForLogonEnd(
    _In_ PVOID Context)
{
    PSECL_LOGON_WAIT Wait = Context;
    HMODULE hSelf = Wait->hSelf;

    /* The first process, then every process of its logon */
    WaitForSingleObject(Wait->hProcess, INFINITE);
    CloseHandle(Wait->hProcess);
    WaitForLogonProcesses(&Wait->Logon);

    if (Wait->hProfile != NULL)
    {
        if (!UnloadUserProfile(Wait->hToken, Wait->hProfile))
            WARN("UnloadUserProfile() failed with Error %lu\n", GetLastError());
    }

    /* The entries: when no other logon has the SID either */
    if (Wait->LogonSid != NULL)
        SeclWaitForLogonSid(Wait->LogonSid);
    SeclRevokeNamespaceAccess(Wait->Namespace);
    if (Wait->hToken != NULL)
        CloseHandle(Wait->hToken);
    if (Wait->LogonSid != NULL)
        HeapFree(GetProcessHeap(), 0, Wait->LogonSid);
    HeapFree(GetProcessHeap(), 0, Wait);

    if (hSelf != NULL)
        FreeLibraryAndExitThread(hSelf, 0);
    return 0;
}

/*
 * Hands what was given to the logon of hToken (each may be NULL) to a thread that takes it back when the logon has
 * no process left. On success the thread owns Namespace and hProfile; on failure the caller keeps them.
 */
BOOL
SeclStartLogonWait(
    _In_opt_ SECL_NAMESPACE_ACCESS *Namespace,
    _In_ HANDLE hToken,
    _In_opt_ HANDLE hProfile,
    _In_ HANDLE hProcess)
{
    PSECL_LOGON_WAIT Wait;
    HANDLE hThread;

    Wait = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Wait));
    if (Wait == NULL)
        return FALSE;

    if (!GetLogonIds(hToken, &Wait->Logon))
        goto fail;
    if (Namespace != NULL)
        Wait->LogonSid = SeclGetLogonSid(hToken, FALSE);
    if (!DuplicateHandle(GetCurrentProcess(), hProcess, GetCurrentProcess(), &Wait->hProcess,
                         SYNCHRONIZE, FALSE, 0) ||
        !DuplicateHandle(GetCurrentProcess(), hToken, GetCurrentProcess(), &Wait->hToken,
                         0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        goto fail;
    }

    /* The thread keeps this DLL loaded until it is done */
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (PCWSTR)SeclStartLogonWait, &Wait->hSelf))
        Wait->hSelf = NULL;

    Wait->Namespace = Namespace;
    Wait->hProfile = hProfile;
    hThread = CreateThread(NULL, 0, WaitForLogonEnd, Wait, 0, NULL);
    if (hThread == NULL)
    {
        if (Wait->hSelf != NULL)
            FreeLibrary(Wait->hSelf);
        goto fail;
    }
    CloseHandle(hThread);
    return TRUE;

fail:
    if (Wait->hToken != NULL)
        CloseHandle(Wait->hToken);
    if (Wait->hProcess != NULL)
        CloseHandle(Wait->hProcess);
    if (Wait->LogonSid != NULL)
        HeapFree(GetProcessHeap(), 0, Wait->LogonSid);
    HeapFree(GetProcessHeap(), 0, Wait);
    return FALSE;
}
