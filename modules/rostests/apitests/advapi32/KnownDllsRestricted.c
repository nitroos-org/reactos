/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The known DLLs: the set of \KnownDlls (\KnownDlls32 in a 32-bit process on a 64-bit system) is the
 *              Windows 10 set where the DLL exists here, and a process whose token's only restricting SID is
 *              RESTRICTED (S-1-5-12) loads them from their sections, while it may not read the files of the system
 *              directory
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (19045), 64-bit: \KnownDlls holds the names below (43 entries with KnownDllPath),
 * \KnownDlls32 the same without wow64, wow64cpu and wow64win (40). A 64-bit process on a token restricted to
 * RESTRICTED loads a known DLL (LoadLibrary returns 0 errors, or 1114 when the DllMain of a DLL that needs a window
 * station fails outside an interactive session) and gets 5 or 126 for any other DLL of the system directory;
 * comctl32, comdlg32 and gdiplus give 5 there (they are loaded from the side-by-side store). A 32-bit process on
 * such a token does not start on Windows (0xC0000135 or 0xC0000022), so those rows run in a 64-bit or a 32-bit
 * system's own process only.
 */

#include "precomp.h"

#define CHILD_TIMEOUT 30000

static const struct
{
    const char *Name;
    BOOL Wow64Only;     /* in \KnownDlls of a 64-bit system only (the 64-bit side of WoW64) */
    BOOL SideBySide;    /* loaded from the side-by-side store on Windows, not from the section; here (setupapi, shell32,
                         * shlwapi) a DLL whose manifest or imports take comctl32 from that store, which the token
                         * may not read: on Windows these three load (setupapi's DllMain gives 1114 there) */
} WindowsKnown[] =
{
    { "advapi32" }, { "bcrypt" }, { "bcryptprimitives" }, { "cfgmgr32" }, { "clbcatq" }, { "combase" },
    { "comctl32", FALSE, TRUE }, { "comdlg32", FALSE, TRUE }, { "coml2" }, { "crypt32" }, { "difxapi" }, { "gdi32" },
    { "gdi32full" }, { "gdiplus", FALSE, TRUE }, { "imagehlp" }, { "imm32" }, { "kernel32" }, { "kernelbase" },
    { "msctf" }, { "msvcp_win" }, { "msvcrt" }, { "normaliz" }, { "nsi" }, { "ntdll" }, { "ole32" }, { "oleaut32" },
    { "psapi" }, { "rpcrt4" }, { "sechost" }, { "setupapi", FALSE, TRUE }, { "shcore" }, { "shell32", FALSE, TRUE },
    { "shlwapi", FALSE, TRUE },
    { "ucrtbase" }, { "user32" }, { "win32u" }, { "wintrust" }, { "wldap32" }, { "wow64", TRUE }, { "wow64cpu", TRUE },
    { "wow64win", TRUE }, { "ws2_32" },
};

/* Not known on Windows (measured): the files of the system directory, which the token may not read */
static const char *const NotKnown[] = { "dbghelp", "userenv" };

typedef NTSTATUS (NTAPI *OPEN_DIRECTORY)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
typedef NTSTATUS (NTAPI *QUERY_DIRECTORY)(HANDLE, PVOID, ULONG, BOOLEAN, BOOLEAN, PULONG, PULONG);

typedef struct
{
    UNICODE_STRING Name;
    UNICODE_STRING TypeName;
} DIRECTORY_ENTRY;

static WCHAR Listed[128][64];
static ULONG ListedCount;

static BOOL ListDirectory(PCWSTR Path)
{
    HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");
    OPEN_DIRECTORY pOpen = (OPEN_DIRECTORY)GetProcAddress(Ntdll, "NtOpenDirectoryObject");
    QUERY_DIRECTORY pQuery = (QUERY_DIRECTORY)GetProcAddress(Ntdll, "NtQueryDirectoryObject");
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Directory;
    ULONG Context = 0, Returned;
    static BYTE Buffer[4096];
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = pOpen(&Directory, DIRECTORY_QUERY | DIRECTORY_TRAVERSE, &Attributes);
    ok(Status == STATUS_SUCCESS, "opening %ls: 0x%lx\n", Path, Status);
    if (Status != STATUS_SUCCESS)
        return FALSE;
    ListedCount = 0;
    while (ListedCount < _countof(Listed) &&
           pQuery(Directory, Buffer, sizeof(Buffer), TRUE, ListedCount == 0, &Context, &Returned) == STATUS_SUCCESS)
    {
        DIRECTORY_ENTRY *Entry = (DIRECTORY_ENTRY *)Buffer;

        StringCchPrintfW(Listed[ListedCount++], _countof(Listed[0]), L"%.*ls",
                         Entry->Name.Length / (int)sizeof(WCHAR), Entry->Name.Buffer);
    }
    CloseHandle(Directory);
    return TRUE;
}

static BOOL IsListed(const char *Name)
{
    WCHAR Wanted[64];
    ULONG i;

    StringCchPrintfW(Wanted, _countof(Wanted), L"%hs.dll", Name);
    for (i = 0; i < ListedCount; i++)
        if (!_wcsicmp(Listed[i], Wanted))
            return TRUE;
    return FALSE;
}

static BOOL FileExists(const char *Name)
{
    WCHAR Path[MAX_PATH];
    UINT Length = GetSystemDirectoryW(Path, MAX_PATH);

    StringCchPrintfW(Path + Length, MAX_PATH - Length, L"\\%hs.dll", Name);
    return GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES;
}

static DWORD LoadOnToken(HANDLE Token, PCWSTR Child, const char *Name)
{
    WCHAR Command[MAX_PATH + 64];
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    DWORD Exit = 0xdead, Error;

    StringCchPrintfW(Command, _countof(Command), L"\"%ls\" %hs", Child, Name);
    if (!CreateProcessAsUserW(Token, Child, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        Error = GetLastError();
        ok(0, "%s: CreateProcessAsUser failed: %lu\n", Name, Error);
        return 0xdead;
    }
    if (WaitForSingleObject(Pi.hProcess, CHILD_TIMEOUT) != WAIT_OBJECT_0)
    {
        ok(0, "%s: the process did not exit\n", Name);
        TerminateProcess(Pi.hProcess, 0xdead);
        WaitForSingleObject(Pi.hProcess, 5000);
    }
    GetExitCodeProcess(Pi.hProcess, &Exit);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    return Exit;
}

/* the file of the DLL was looked for: it is not a known DLL for this process */
static BOOL IsFileError(DWORD Exit)
{
    return Exit == ERROR_ACCESS_DENIED || Exit == ERROR_MOD_NOT_FOUND || Exit == ERROR_FILE_NOT_FOUND ||
           Exit == ERROR_PATH_NOT_FOUND;
}

static void TestRestrictedLoads(void)
{
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    SID_AND_ATTRIBUTES Restrict;
    PSID Restricted = NULL;
    HANDLE Self, Token;
    WCHAR Child[MAX_PATH];
    DWORD Exit, Error, i;
    BOOL Ok;

    GetModuleFileNameW(NULL, Child, _countof(Child));
    *wcsrchr(Child, L'\\') = 0;
    StringCchCatW(Child, _countof(Child), L"\\knowndlls_child.exe");
    if (GetFileAttributesW(Child) == INVALID_FILE_ATTRIBUTES)
    {
        skip("knowndlls_child.exe is missing\n");
        return;
    }

    Ok = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &Self);
    Error = GetLastError();
    ok(Ok, "OpenProcessToken failed: %lu\n", Error);
    if (!Ok)
        return;
    AllocateAndInitializeSid(&Nt, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &Restricted);
    Restrict.Sid = Restricted;
    Restrict.Attributes = 0;
    /* nothing else filtered: the token differs from the caller's only in its restricting SID */
    Ok = CreateRestrictedToken(Self, 0, 0, NULL, 0, NULL, 1, &Restrict, &Token);
    Error = GetLastError();
    ok(Ok, "CreateRestrictedToken failed: %lu\n", Error);
    CloseHandle(Self);
    if (!Ok)
    {
        FreeSid(Restricted);
        return;
    }

    /* the process starts on the token at all */
    Exit = LoadOnToken(Token, Child, "kernel32");
    ok(Exit == 0, "kernel32: %lu\n", Exit);

    for (i = 0; i < _countof(WindowsKnown); i++)
    {
        if (!FileExists(WindowsKnown[i].Name) || !strcmp(WindowsKnown[i].Name, "kernel32"))
            continue;
        Exit = LoadOnToken(Token, Child, WindowsKnown[i].Name);
        if (WindowsKnown[i].SideBySide)
        {
            trace("%s (takes a DLL from the side-by-side store): %lu\n", WindowsKnown[i].Name, Exit);
            continue;
        }
        /* found as a section; what its DllMain does on this token is another matter (0 on Windows in an
         * interactive session) */
        ok(!IsFileError(Exit), "%s: %lu, the file was looked for\n", WindowsKnown[i].Name, Exit);
        if (Exit != 0 && !IsFileError(Exit))
            trace("%s: DllMain or an import failed on the restricted token: %lu\n", WindowsKnown[i].Name, Exit);
    }

    for (i = 0; i < _countof(NotKnown); i++)
    {
        if (!FileExists(NotKnown[i]))
            continue;
        Exit = LoadOnToken(Token, Child, NotKnown[i]);
        ok(IsFileError(Exit), "%s: %lu, expected the file to be unreadable\n", NotKnown[i], Exit);
    }

    CloseHandle(Token);
    FreeSid(Restricted);
}

START_TEST(KnownDllsRestricted)
{
    BOOL Wow64 = FALSE;
    DWORD i;

    IsWow64Process(GetCurrentProcess(), &Wow64);
    if (ListDirectory(Wow64 ? L"\\KnownDlls32" : L"\\KnownDlls"))
    {
        for (i = 0; i < _countof(WindowsKnown); i++)
        {
            /* the 64-bit wow64 DLLs are not in a 32-bit system directory, so FileExists skips them there */
            if (WindowsKnown[i].Wow64Only && Wow64)
                continue;
            if (FileExists(WindowsKnown[i].Name))
                ok(IsListed(WindowsKnown[i].Name), "%s is not a known DLL\n", WindowsKnown[i].Name);
        }
    }

    if (Wow64)
        skip("a 32-bit process on a restricted token does not start on Windows\n");
    else
        TestRestrictedLoads();
}
