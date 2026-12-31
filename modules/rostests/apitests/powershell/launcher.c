/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for powershell.exe, which hands its command line to PowerShell 7
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * An installed PowerShell 7 is used as it is and never touched. Only where there is none, the test puts a program of its own
 * at its place, and takes it away again.
 */

#include <apitest.h>
#include <stdio.h>
#include <strsafe.h>
#include <winreg.h>

#define MAX_TEXT 32767
#define STILL_RUNNING 0x7E57A11    /* no exit code of a case */
#define TIME_LIMIT 40000

static WCHAR s_Launcher[MAX_PATH], s_Pwsh[MAX_PATH], s_Directory[MAX_PATH], s_Parent[MAX_PATH], s_Files[3][MAX_PATH];
static WCHAR s_Error[MAX_TEXT + 1];
static CHAR s_Output[1000];

static HANDLE OpenInherited(PCWSTR Path, BOOL Write)
{
    SECURITY_ATTRIBUTES Security = { sizeof(Security), NULL, TRUE };

    return CreateFileW(Path, Write ? GENERIC_WRITE : GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &Security,
                       Write ? CREATE_ALWAYS : OPEN_EXISTING, 0, NULL);
}

static DWORD ReadAll(PCWSTR Path, PVOID Buffer, DWORD Size)
{
    HANDLE File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD Done = 0;

    if (File != INVALID_HANDLE_VALUE)
    {
        ReadFile(File, Buffer, Size, &Done, NULL);
        CloseHandle(File);
    }
    return Done;
}

/* Starts the launcher with this command line and its three handles on files. Nothing that it started is left behind */
static BOOL Run(PCWSTR CommandLine, DWORD Flags, PCSTR Input, PDWORD ExitCode, PDWORD ErrorSize)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limit;
    PROCESS_INFORMATION Process;
    STARTUPINFOW Startup = { sizeof(Startup) };
    PWSTR Copy = _wcsdup(CommandLine);
    HANDLE File, Job;
    DWORD Size;
    BOOL Started;

    File = OpenInherited(s_Files[0], TRUE);
    WriteFile(File, Input, lstrlenA(Input), &Size, NULL);
    CloseHandle(File);

    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = OpenInherited(s_Files[0], FALSE);
    Startup.hStdOutput = OpenInherited(s_Files[1], TRUE);
    Startup.hStdError = OpenInherited(s_Files[2], TRUE);
    Job = CreateJobObjectW(NULL, NULL);
    ZeroMemory(&Limit, sizeof(Limit));
    Limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Limit, sizeof(Limit));
    Started = CreateProcessW(s_Launcher, Copy, NULL, NULL, TRUE, Flags | CREATE_SUSPENDED, NULL, NULL, &Startup, &Process);
    CloseHandle(Startup.hStdInput);
    CloseHandle(Startup.hStdOutput);
    CloseHandle(Startup.hStdError);
    free(Copy);
    *ExitCode = STILL_RUNNING;
    if (!Started)
    {
        CloseHandle(Job);
        return FALSE;
    }
    ok(AssignProcessToJobObject(Job, Process.hProcess), "The launcher is not in the job, error %lu\n", GetLastError());
    ResumeThread(Process.hThread);
    if (WaitForSingleObject(Process.hProcess, TIME_LIMIT) == WAIT_OBJECT_0)
        GetExitCodeProcess(Process.hProcess, ExitCode);
    TerminateJobObject(Job, 1);
    WaitForSingleObject(Process.hProcess, 5000);
    CloseHandle(Job);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);

    ZeroMemory(s_Output, sizeof(s_Output));
    ZeroMemory(s_Error, sizeof(s_Error));
    ReadAll(s_Files[1], s_Output, sizeof(s_Output) - 1);
    *ErrorSize = ReadAll(s_Files[2], s_Error, MAX_TEXT * sizeof(WCHAR));
    return TRUE;
}

static void Test_NotInstalled(void)
{
    DWORD ExitCode, Size;

    if (!Run(L"powershell.exe -NoProfile -Command exit", 0, "", &ExitCode, &Size))
    {
        ok(FALSE, "The launcher is not started, error %lu\n", GetLastError());
        return;
    }
    ok(ExitCode != 0 && ExitCode != STILL_RUNNING, "exit code %lu\n", ExitCode);
    ok(s_Output[0] == 0, "output %s\n", s_Output);
    ok(strstr((PCSTR)s_Error, "PowerShell 7") != NULL, "error text %s\n", (PCSTR)s_Error);
}

static void Test_HandedOver(void)
{
    static const struct
    {
        PCWSTR Name;
        PCWSTR Arguments;
        PCWSTR ExitCode;
    } Cases[] =
    {
        { L"powershell", L"", L"0" },
        { L"powershell.exe", L" -NoProfile -NonInteractive -WindowStyle Hidden -Command \"& { 'a b' | Out-File \\\"x y\\\" }\"", L"1" },
        { L"\"C:\\with blanks\\powershell.exe\"", L"  -c  \"x\"\"y\" \\\\\" ^ %PATH% & | > \t ", L"0xC0000005" },
        { L"C:\\\"with blanks\"\\powershell.exe", L"\t-File \x017Elu\x0165.ps1 \x4E2D", L"0xFFFFFFFF" },
        { L"powershell", L" -Version 5.1 -EncodedCommand ZQB4AGkAdAA=", L"3010" },
    };
    WCHAR Expected[1000], Line[1000];
    PWSTR Long;
    DWORD ExitCode, Size;
    UINT i;

    for (i = 0; i < _countof(Cases); i++)
    {
        SetEnvironmentVariableW(L"STANDIN_EXIT", Cases[i].ExitCode);
        StringCchPrintfW(Line, _countof(Line), L"%s%s", Cases[i].Name, Cases[i].Arguments);
        StringCchPrintfW(Expected, _countof(Expected), L"\"%s\"%s", s_Pwsh, Cases[i].Arguments);
        if (!Run(Line, 0, "input", &ExitCode, &Size))
        {
            ok(FALSE, "%u: the launcher is not started, error %lu\n", i, GetLastError());
            continue;
        }
        ok(ExitCode == wcstoul(Cases[i].ExitCode, NULL, 0), "%u: exit code 0x%lx\n", i, ExitCode);
        ok(!lstrcmpW(s_Error, Expected), "%u: command line %S\n", i, s_Error);
        ok(!strcmp(s_Output, "input"), "%u: output %s\n", i, s_Output);
    }

    /* A long one goes through as well, and one that gets too long with the longer name is refused */
    Long = malloc((MAX_TEXT + 1) * sizeof(WCHAR));
    if (Long)
    {
        SetEnvironmentVariableW(L"STANDIN_EXIT", L"0");
        lstrcpyW(Long, L"powershell ");
        for (i = lstrlenW(Long); i < 32000; i++)
            Long[i] = L'a' + i % 26;
        Long[i] = 0;
        ok(Run(Long, 0, "", &ExitCode, &Size) && ExitCode == 0, "exit code %lu\n", ExitCode);
        ok(Size == (lstrlenW(s_Pwsh) + 2 + 32000 - 10) * sizeof(WCHAR), "%lu bytes\n", Size);

        for (; i < MAX_TEXT - 1; i++)
            Long[i] = L'a';
        Long[i] = 0;
        ok(Run(Long, 0, "input", &ExitCode, &Size) && ExitCode != 0 && ExitCode != STILL_RUNNING, "exit code %lu\n", ExitCode);
        ok(!strcmp(s_Output, ""), "output %s\n", s_Output);
        free(Long);
    }

    /* PowerShell has a console when the launcher has one, and only then */
    SetEnvironmentVariableW(L"STANDIN_EXIT", L"console");
    ok(Run(L"powershell", CREATE_NO_WINDOW, "", &ExitCode, &Size) && ExitCode == 101, "with a console: exit code %lu\n", ExitCode);
    ok(Run(L"powershell", DETACHED_PROCESS, "", &ExitCode, &Size) && ExitCode == 100, "without a console: exit code %lu\n", ExitCode);
    SetEnvironmentVariableW(L"STANDIN_EXIT", NULL);
}

/* With the PowerShell 7 that is installed. The commands change nothing */
static void Test_Installed(void)
{
    DWORD ExitCode, Size;

    ok(Run(L"powershell.exe -NoProfile -NonInteractive -Command \"Write-Output 'a  b'; exit 7\"", 0, "", &ExitCode, &Size) &&
       ExitCode == 7, "exit code %lu\n", ExitCode);
    ok(!strcmp(s_Output, "a  b\r\n"), "output %s\n", s_Output);
    ok(Run(L"powershell -NoProfile -NonInteractive -Command -", 0, "Write-Output (40 + 2)\r\n", &ExitCode, &Size) &&
       ExitCode == 0, "exit code %lu\n", ExitCode);
    ok(!strcmp(s_Output, "42\r\n"), "output %s\n", s_Output);
}

/* A run that was ended early can have left the program that stands in */
static BOOL IsSameFile(PCWSTR First, PCWSTR Second)
{
    BYTE Data[2][4096];
    HANDLE Files[2];
    DWORD Done[2] = { 0, 0 };
    BOOL Same;
    UINT i;

    Files[0] = CreateFileW(First, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    Files[1] = CreateFileW(Second, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    Same = Files[0] != INVALID_HANDLE_VALUE && Files[1] != INVALID_HANDLE_VALUE;
    do
    {
        for (i = 0; Same && i < 2; i++)
            Same = ReadFile(Files[i], Data[i], sizeof(Data[i]), &Done[i], NULL);
        Same = Same && Done[0] == Done[1] && !memcmp(Data[0], Data[1], Done[0]);
    } while (Same && Done[0]);
    for (i = 0; i < 2; i++)
    {
        if (Files[i] != INVALID_HANDLE_VALUE)
            CloseHandle(Files[i]);
    }
    return Same;
}

START_TEST(launcher)
{
    static const PCWSTR Names[] = { L"in", L"out", L"err" };
    WCHAR Text[MAX_PATH], StandIn[MAX_PATH], *Slash;
    DWORD Size = sizeof(Text);
    BOOL MadeParent, MadeDirectory;
    HKEY Key;
    UINT i;

    GetSystemDirectoryW(Text, _countof(Text));
    StringCchPrintfW(s_Launcher, _countof(s_Launcher), L"%s\\WindowsPowerShell\\v1.0\\powershell.exe", Text);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion", 0,
                      KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key) != ERROR_SUCCESS ||
        RegGetValueW(Key, NULL, L"ProgramFilesDir", RRF_RT_REG_SZ, NULL, Text, &Size) != ERROR_SUCCESS)
    {
        skip("The directory of the programs is not known\n");
        return;
    }
    RegCloseKey(Key);
    StringCchPrintfW(s_Parent, _countof(s_Parent), L"%s\\PowerShell", Text);
    StringCchPrintfW(s_Directory, _countof(s_Directory), L"%s\\7", s_Parent);
    StringCchPrintfW(s_Pwsh, _countof(s_Pwsh), L"%s\\pwsh.exe", s_Directory);
    GetTempPathW(_countof(Text), Text);
    for (i = 0; i < _countof(Names); i++)
        StringCchPrintfW(s_Files[i], _countof(s_Files[i]), L"%s\\launcher-%lu.%s", Text, GetCurrentProcessId(), Names[i]);

    /* The program that stands in is beside the test or in its directory for data */
    GetModuleFileNameW(NULL, StandIn, _countof(StandIn));
    Slash = wcsrchr(StandIn, L'\\');
    StringCchCopyW(Slash, _countof(StandIn) - (Slash - StandIn), L"\\testdata\\powershell_standin.exe");
    if (GetFileAttributesW(StandIn) == INVALID_FILE_ATTRIBUTES)
        StringCchCopyW(Slash, _countof(StandIn) - (Slash - StandIn), L"\\powershell_standin.exe");
    if (IsSameFile(StandIn, s_Pwsh))
        ok(DeleteFileW(s_Pwsh), "%S is not deleted, error %lu\n", s_Pwsh, GetLastError());

    if (GetFileAttributesW(s_Pwsh) != INVALID_FILE_ATTRIBUTES)
    {
        Test_Installed();
        goto Cleanup;
    }

    Test_NotInstalled();
    MadeParent = CreateDirectoryW(s_Parent, NULL);
    MadeDirectory = CreateDirectoryW(s_Directory, NULL);
    if (CopyFileW(StandIn, s_Pwsh, TRUE))
    {
        Test_HandedOver();
        ok(DeleteFileW(s_Pwsh), "%S is not deleted, error %lu\n", s_Pwsh, GetLastError());
    }
    else
    {
        skip("%S is not copied, error %lu\n", StandIn, GetLastError());
    }
    if (MadeDirectory)
        RemoveDirectoryW(s_Directory);
    if (MadeParent)
        RemoveDirectoryW(s_Parent);

Cleanup:
    for (i = 0; i < _countof(Names); i++)
        DeleteFileW(s_Files[i]);
}
