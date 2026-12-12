/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     No file or directory below Program Files lets the groups of every user write, delete or re-secure it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Program Files and Program Files (x86) carry the DACL of Windows (SYSTEM, Administrators, Users and the application
 * packages read only); what is installed in them inherits it. Setup used to create them with the entries of the volume
 * root (Authenticated Users: Modify) and install PowerShell 7 and Common Files below them before they got their DACL:
 * those objects kept Authenticated Users: Modify (any user could replace pwsh.exe, in the machine Path). Checked: every
 * object (up to 8 levels down, no reparse point followed) has no allow entry for Authenticated Users, Users, Everyone,
 * INTERACTIVE or the console logon that writes, deletes or re-secures it or, inherited, what is created in it.
 *
 * Some objects are not readable by an administrator's ordinary access: the package staging directory below
 * WindowsApps belongs to SYSTEM alone, and that protection is the point. The test enables the backup privilege and
 * reads such an object's descriptor (and lists such a directory) through a handle opened with backup semantics. It
 * stays a failure when even that cannot read it.
 */

#include <apitest.h>
#include <windows.h>
#include <strsafe.h>

#define WRITE_RIGHTS (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER | \
                      GENERIC_WRITE | GENERIC_ALL)

static BOOL s_Backup;
static BYTE s_Sids[5][SECURITY_MAX_SID_SIZE];
static ULONG s_Objects, s_Bad;

static BOOL IsEveryUserSid(PSID Sid)
{
    UINT i;

    for (i = 0; i < ARRAYSIZE(s_Sids); i++)
        if (EqualSid(Sid, (PSID)s_Sids[i]))
            return TRUE;
    return FALSE;
}

static void EnableBackupPrivilege(void)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Privileges;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
        return;
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, L"SeBackupPrivilege", &Privileges.Privileges[0].Luid) &&
        AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) && GetLastError() == ERROR_SUCCESS)
    {
        s_Backup = TRUE;
    }
    CloseHandle(Token);
}

/* FILE_OPEN_FOR_BACKUP_INTENT is asked for with NtOpenFile: kernel32's CreateFileW passes it only together with
 * GENERIC_READ, so READ_CONTROL or FILE_LIST_DIRECTORY with FILE_FLAG_BACKUP_SEMANTICS carries no backup intent here
 * (Windows passes it for the flag alone). */
typedef struct { USHORT Length, MaximumLength; PWSTR Buffer; } USTR;
typedef struct { ULONG Length; HANDLE RootDirectory; USTR *ObjectName; ULONG Attributes; PVOID Sd, Sqos; } OBJATTR;
typedef struct { LONG Status; ULONG_PTR Information; } IOSB;
typedef LONG (NTAPI *NtOpenFile_Type)(PHANDLE, ACCESS_MASK, OBJATTR *, IOSB *, ULONG, ULONG);
typedef BOOLEAN (NTAPI *RtlDosPathNameToNtPathName_U_Type)(PCWSTR, USTR *, PWSTR *, PVOID);
typedef VOID (NTAPI *RtlFreeUnicodeString_Type)(USTR *);

static HANDLE OpenWithBackupIntent(PCWSTR Path, DWORD Access)
{
    HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");
    NtOpenFile_Type pNtOpenFile = (NtOpenFile_Type)GetProcAddress(Ntdll, "NtOpenFile");
    RtlDosPathNameToNtPathName_U_Type pToNt =
        (RtlDosPathNameToNtPathName_U_Type)GetProcAddress(Ntdll, "RtlDosPathNameToNtPathName_U");
    RtlFreeUnicodeString_Type pFree = (RtlFreeUnicodeString_Type)GetProcAddress(Ntdll, "RtlFreeUnicodeString");
    USTR Name;
    OBJATTR Attr = { sizeof(Attr) };
    IOSB Iosb = { 0 };
    HANDLE Handle = NULL;
    LONG Status;

    if (!s_Backup || !pNtOpenFile || !pToNt || !pFree)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return INVALID_HANDLE_VALUE;
    }
    if (!pToNt(Path, &Name, NULL, NULL))
    {
        SetLastError(ERROR_PATH_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    Attr.ObjectName = &Name;
    Attr.Attributes = 0x40; /* OBJ_CASE_INSENSITIVE */
    /* share all; FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT | FILE_OPEN_REPARSE_POINT */
    Status = pNtOpenFile(&Handle, Access | SYNCHRONIZE, &Attr, &Iosb, 7, 0x20 | 0x4000 | 0x200000);
    pFree(&Name);
    if (Status < 0)
    {
        SetLastError(Status == (LONG)0xC0000022L ? ERROR_ACCESS_DENIED : ERROR_GEN_FAILURE);
        return INVALID_HANDLE_VALUE;
    }
    return Handle;
}

static BOOL ReadDacl(PCWSTR Path, PSECURITY_DESCRIPTOR Sd, DWORD Size)
{
    DWORD Needed = 0;
    HANDLE Handle;
    BOOL Ret;

    if (GetFileSecurityW(Path, DACL_SECURITY_INFORMATION, Sd, Size, &Needed))
        return TRUE;
    if (GetLastError() != ERROR_ACCESS_DENIED)
        return FALSE;
    Handle = OpenWithBackupIntent(Path, READ_CONTROL);
    if (Handle == INVALID_HANDLE_VALUE)
    {
        trace("%ls: backup privilege %d, open failed %lu\n", Path, s_Backup, GetLastError());
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    Ret = GetKernelObjectSecurity(Handle, DACL_SECURITY_INFORMATION, Sd, Size, &Needed);
    CloseHandle(Handle);
    return Ret;
}

static void CheckObject(PCWSTR Path)
{
    BYTE Buffer[8192];
    PSECURITY_DESCRIPTOR Sd = (PSECURITY_DESCRIPTOR)Buffer;
    DWORD i;
    BOOL Present, Defaulted;
    PACL Dacl = NULL;

    s_Objects++;
    if (!ReadDacl(Path, Sd, sizeof(Buffer)) ||
        !GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted))
    {
        ok(0, "%ls: DACL not read (%lu)\n", Path, GetLastError());
        return;
    }
    if (!Present || !Dacl)
    {
        if (s_Bad++ < 10)
            ok(0, "%ls: no DACL (everybody may do everything)\n", Path);
        return;
    }
    for (i = 0; i < Dacl->AceCount; i++)
    {
        PACCESS_ALLOWED_ACE Ace;

        if (!GetAce(Dacl, i, (PVOID *)&Ace) || Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE)
            continue;
        if ((Ace->Mask & WRITE_RIGHTS) && IsEveryUserSid((PSID)&Ace->SidStart))
        {
            if (s_Bad++ < 10)
                ok(0, "%ls: entry %lu (flags 0x%x, mask 0x%lx) for a group of every user\n", Path, i,
                   Ace->Header.AceFlags, Ace->Mask);
            break;
        }
    }
}

/* FILE_DIRECTORY_INFORMATION, as documented */
typedef struct
{
    ULONG NextEntryOffset, FileIndex;
    LARGE_INTEGER CreationTime, LastAccessTime, LastWriteTime, ChangeTime, EndOfFile, AllocationSize;
    ULONG FileAttributes, FileNameLength;
    WCHAR FileName[1];
} DIRINFO, *PDIRINFO;
typedef LONG (NTAPI *NtQueryDirectoryFile_Type)(HANDLE, HANDLE, PVOID, PVOID, IOSB *, PVOID, ULONG, ULONG, BOOLEAN,
                                                PVOID, BOOLEAN);
static NtQueryDirectoryFile_Type pNtQueryDirectoryFile;

static void Walk(PCWSTR Directory, UINT Depth);

static void Entry(PCWSTR Directory, PCWSTR Name, DWORD Attributes, UINT Depth)
{
    WCHAR Path[MAX_PATH];

    if (!wcscmp(Name, L".") || !wcscmp(Name, L".."))
        return;
    if (FAILED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", Directory, Name)))
        return;
    CheckObject(Path);
    if ((Attributes & FILE_ATTRIBUTE_DIRECTORY) && !(Attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        Walk(Path, Depth + 1);
}

/* a directory the ordinary access cannot list: through a handle opened with backup semantics */
static void WalkWithBackupIntent(PCWSTR Directory, UINT Depth)
{
    HANDLE Handle;
    BOOL Restart = TRUE;
    PBYTE Buffer;

    if (!pNtQueryDirectoryFile)
        pNtQueryDirectoryFile = (NtQueryDirectoryFile_Type)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryDirectoryFile");
    Handle = pNtQueryDirectoryFile ? OpenWithBackupIntent(Directory, FILE_LIST_DIRECTORY | SYNCHRONIZE) : INVALID_HANDLE_VALUE;
    if (Handle == INVALID_HANDLE_VALUE)
    {
        ok(0, "%ls: not listed (%lu)\n", Directory, GetLastError());
        return;
    }
    Buffer = HeapAlloc(GetProcessHeap(), 0, 16384);
    if (!Buffer)
    {
        CloseHandle(Handle);
        return;
    }
    for (;;)
    {
        IOSB Iosb = { 0 };
        PDIRINFO Info = (PDIRINFO)Buffer;
        LONG Status = pNtQueryDirectoryFile(Handle, NULL, NULL, NULL, &Iosb, Buffer, 16384, 1 /* FileDirectoryInformation */,
                                            FALSE, NULL, Restart);

        Restart = FALSE;
        if (Status == (LONG)0x80000006L) /* STATUS_NO_MORE_FILES */
            break;
        if (Status < 0)
        {
            ok(0, "%ls: listing stopped (0x%lx)\n", Directory, Status);
            break;
        }
        for (;;)
        {
            WCHAR Name[MAX_PATH];

            if (Info->FileNameLength / sizeof(WCHAR) < ARRAYSIZE(Name))
            {
                memcpy(Name, Info->FileName, Info->FileNameLength);
                Name[Info->FileNameLength / sizeof(WCHAR)] = UNICODE_NULL;
                Entry(Directory, Name, Info->FileAttributes, Depth);
            }
            if (!Info->NextEntryOffset)
                break;
            Info = (PDIRINFO)((PBYTE)Info + Info->NextEntryOffset);
        }
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
    CloseHandle(Handle);
}

static void Walk(PCWSTR Directory, UINT Depth)
{
    WCHAR Pattern[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HANDLE Find;

    if (Depth > 8 || FAILED(StringCchPrintfW(Pattern, ARRAYSIZE(Pattern), L"%s\\*", Directory)))
        return;
    Find = FindFirstFileW(Pattern, &Data);
    if (Find == INVALID_HANDLE_VALUE)
    {
        if (GetLastError() == ERROR_ACCESS_DENIED)
            WalkWithBackupIntent(Directory, Depth);
        return;
    }
    do
    {
        Entry(Directory, Data.cFileName, Data.dwFileAttributes, Depth);
    } while (FindNextFileW(Find, &Data));
    FindClose(Find);
}

START_TEST(ProgramFilesSecurity)
{
    static const WELL_KNOWN_SID_TYPE Types[] = { WinAuthenticatedUserSid, WinBuiltinUsersSid, WinWorldSid,
                                                 WinInteractiveSid, WinConsoleLogonSid };
    static const PCWSTR Values[] = { L"ProgramFilesDir", L"ProgramFilesDir (x86)" };
    WCHAR Path[MAX_PATH];
    DWORD Size, Type;
    UINT i;

    EnableBackupPrivilege();
    for (i = 0; i < ARRAYSIZE(Types); i++)
    {
        Size = SECURITY_MAX_SID_SIZE;
        if (!CreateWellKnownSid(Types[i], NULL, s_Sids[i], &Size))
            Size = SECURITY_MAX_SID_SIZE, CreateWellKnownSid(WinAuthenticatedUserSid, NULL, s_Sids[i], &Size);
    }

    for (i = 0; i < ARRAYSIZE(Values); i++)
    {
        HKEY Key;
        LONG Error;

        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion", 0,
                          KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key) != ERROR_SUCCESS)
        {
            continue;
        }
        Size = sizeof(Path) - sizeof(WCHAR);
        Error = RegQueryValueExW(Key, Values[i], NULL, &Type, (PBYTE)Path, &Size);
        RegCloseKey(Key);
        if (Error != ERROR_SUCCESS || Type != REG_SZ)
            continue;
        Path[Size / sizeof(WCHAR)] = UNICODE_NULL;
        if (GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES)
            continue;
        CheckObject(Path);
        Walk(Path, 0);
    }

    ok(s_Objects > 0, "nothing checked\n");
    ok(s_Bad == 0, "%lu of %lu objects below Program Files let every user write, delete or re-secure them\n", s_Bad, s_Objects);
    trace("%lu objects checked\n", s_Objects);
}
