/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A process started on a restricted, low-integrity token inside a job, with only the handles it is given:
 *              the sandbox of the package deployment worker. It starts, reads an inherited file handle, writes an
 *              inherited pipe handle, and cannot read what only its owner may read, write what is not low-integrity,
 *              keep a privilege or start another process.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values are the design of the sandbox, not measured Windows rows. The process is a program that
 * links no user32, as the worker does.
 */

#include "precomp.h"
#include <sddl.h>
#include "restrictedworker.h"

#ifndef EXTENDED_STARTUPINFO_PRESENT
#define EXTENDED_STARTUPINFO_PRESENT 0x00080000
#endif

typedef BOOL (WINAPI *INITIALIZE_LIST)(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD, PSIZE_T);
typedef BOOL (WINAPI *UPDATE_LIST)(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD_PTR, PVOID, SIZE_T, PVOID, PSIZE_T);
typedef VOID (WINAPI *DELETE_LIST)(LPPROC_THREAD_ATTRIBUTE_LIST);

static BOOL MakeWorkerToken(HANDLE *Result)
{
    HANDLE Self;
    BYTE GroupBuffer[8192], UserBuffer[256];
    PTOKEN_GROUPS Groups = (PTOKEN_GROUPS)GroupBuffer;
    PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
    SID_IDENTIFIER_AUTHORITY World = { SECURITY_WORLD_SID_AUTHORITY }, Nt = { SECURITY_NT_AUTHORITY };
    SID_IDENTIFIER_AUTHORITY Label = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    PSID Everyone = NULL, Users = NULL, Restricted = NULL, Low = NULL;
    SID_AND_ATTRIBUTES Disable[64], Restrict[3];
    TOKEN_MANDATORY_LABEL Mandatory;
    DWORD Length, Count = 0, i, Error;
    BOOL Ok = FALSE, Set;

    *Result = NULL;
    /* A restricted token made from the process's own token may be given to a process by its caller without
     * SeAssignPrimaryTokenPrivilege; the deployment service (SYSTEM) has that privilege and may use a copy of the
     * requesting user's token */
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &Self))
        return FALSE;
    if (!GetTokenInformation(Self, TokenGroups, GroupBuffer, sizeof(GroupBuffer), &Length) ||
        !GetTokenInformation(Self, TokenUser, UserBuffer, sizeof(UserBuffer), &Length))
        goto Done;
    if (!AllocateAndInitializeSid(&World, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone) ||
        !AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &Users) ||
        !AllocateAndInitializeSid(&Nt, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &Restricted) ||
        !AllocateAndInitializeSid(&Label, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &Low))
        goto Done;

    /* Every group and the user are deny-only, except Everyone and Users */
    Disable[Count].Sid = User->User.Sid;
    Disable[Count++].Attributes = 0;
    for (i = 0; i < Groups->GroupCount && Count < _countof(Disable); i++)
    {
        if (Groups->Groups[i].Attributes & SE_GROUP_INTEGRITY) continue;
        if (EqualSid(Groups->Groups[i].Sid, Everyone) || EqualSid(Groups->Groups[i].Sid, Users)) continue;
        Disable[Count].Sid = Groups->Groups[i].Sid;
        Disable[Count++].Attributes = 0;
    }
    Restrict[0].Sid = Everyone; Restrict[0].Attributes = 0;
    Restrict[1].Sid = Users; Restrict[1].Attributes = 0;
    Restrict[2].Sid = Restricted; Restrict[2].Attributes = 0;
    if (!CreateRestrictedToken(Self, DISABLE_MAX_PRIVILEGE, Count, Disable, 0, NULL, 3, Restrict, Result))
    {
        Error = GetLastError();
        ok(0, "CreateRestrictedToken failed: %lu\n", Error);
        *Result = NULL;
        goto Done;
    }
    Mandatory.Label.Sid = Low;
    Mandatory.Label.Attributes = SE_GROUP_INTEGRITY;
    Set = SetTokenInformation(*Result, TokenIntegrityLevel, &Mandatory, sizeof(Mandatory));
    Error = GetLastError();
    ok(Set, "lowering the integrity failed: %lu\n", Error);
    /* The worker cannot read its own token (its restricting SIDs have no access to it), so the token is checked here */
    {
        BYTE Buffer[1024];

        if (GetTokenInformation(*Result, TokenIntegrityLevel, Buffer, sizeof(Buffer), &Length))
        {
            PSID Sid = ((PTOKEN_MANDATORY_LABEL)Buffer)->Label.Sid;
            ok(*GetSidSubAuthority(Sid, *GetSidSubAuthorityCount(Sid) - 1) == SECURITY_MANDATORY_LOW_RID, "the token is not low integrity\n");
        }
        if (GetTokenInformation(*Result, TokenPrivileges, Buffer, sizeof(Buffer), &Length))
            ok(((PTOKEN_PRIVILEGES)Buffer)->PrivilegeCount <= 1, "the token has %lu privileges\n", ((PTOKEN_PRIVILEGES)Buffer)->PrivilegeCount);
    }
    Ok = TRUE;
Done:
    if (Everyone) FreeSid(Everyone);
    if (Users) FreeSid(Users);
    if (Restricted) FreeSid(Restricted);
    if (Low) FreeSid(Low);
    CloseHandle(Self);
    return Ok;
}

static HANDLE MakeFile(PCWSTR Path, PCWSTR Sddl)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    HANDLE File;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sa.lpSecurityDescriptor, NULL))
        return INVALID_HANDLE_VALUE;
    DeleteFileW(Path);
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &Sa, CREATE_ALWAYS, 0, NULL);
    LocalFree(Sa.lpSecurityDescriptor);
    return File;
}

START_TEST(RestrictedWorkerToken)
{
    WCHAR Exe[MAX_PATH], Dir[MAX_PATH], Unreadable[MAX_PATH], Medium[MAX_PATH], Child[MAX_PATH], Command[4 * MAX_PATH];
    HANDLE Token, Input, Pipe, PipeWrite, Job, UnreadableFile, MediumFile;
    SECURITY_ATTRIBUTES Inherit = { sizeof(Inherit), NULL, TRUE };
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits;
    STARTUPINFOEXW Si = { { sizeof(Si) } };
    PROCESS_INFORMATION Pi;
    SIZE_T AttrSize = 0;
    HANDLE Inherited[2];
    WORKER_REPORT Report;
    DWORD Written, Read, Exit, Error;
    BOOL Created, Ok;
    HMODULE Kernel32 = GetModuleHandleW(L"kernel32.dll");
    INITIALIZE_LIST pInitialize = (INITIALIZE_LIST)GetProcAddress(Kernel32, "InitializeProcThreadAttributeList");
    UPDATE_LIST pUpdate = (UPDATE_LIST)GetProcAddress(Kernel32, "UpdateProcThreadAttribute");
    DELETE_LIST pDelete = (DELETE_LIST)GetProcAddress(Kernel32, "DeleteProcThreadAttributeList");

    if (!pInitialize || !pUpdate || !pDelete)
    {
        skip("no process attribute lists\n");
        return;
    }
    if (!MakeWorkerToken(&Token))
        return;

    GetModuleFileNameW(NULL, Exe, _countof(Exe));
    wcscpy(Dir, Exe);
    *wcsrchr(Dir, L'\\') = 0;
    _snwprintf(Child, _countof(Child), L"%ls\\restrictedworker_child.exe", Dir);
    _snwprintf(Unreadable, _countof(Unreadable), L"%ls\\rwt-unreadable.txt", Dir);
    _snwprintf(Medium, _countof(Medium), L"%ls\\rwt-medium.txt", Dir);
    /* Only SYSTEM and the administrators; and a file everyone may read and write at medium integrity */
    UnreadableFile = MakeFile(Unreadable, L"D:P(A;;FA;;;SY)(A;;FA;;;BA)");
    MediumFile = MakeFile(Medium, L"D:(A;;FA;;;WD)");
    Error = GetLastError();
    ok(UnreadableFile != INVALID_HANDLE_VALUE && MediumFile != INVALID_HANDLE_VALUE, "creating the files failed: %lu\n", Error);

    /* The file the worker is given to read: the handle is the whole of its access */
    Input = CreateFileW(Unreadable, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &Inherit, OPEN_EXISTING, 0, NULL);
    Error = GetLastError();
    ok(Input != INVALID_HANDLE_VALUE, "reopening failed: %lu\n", Error);
    WriteFile(Input, WORKER_TEXT, sizeof(WORKER_TEXT) - 1, &Written, NULL);
    SetFilePointer(Input, 0, NULL, FILE_BEGIN);
    Ok = CreatePipe(&Pipe, &PipeWrite, &Inherit, 0);
    Error = GetLastError();
    ok(Ok, "CreatePipe failed: %lu\n", Error);
    SetHandleInformation(Pipe, HANDLE_FLAG_INHERIT, 0);

    /* A job: no second process */
    Job = CreateJobObjectW(NULL, NULL);
    ZeroMemory(&Limits, sizeof(Limits));
    Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    Limits.BasicLimitInformation.ActiveProcessLimit = 1;
    Ok = SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits));
    Error = GetLastError();
    ok(Ok, "SetInformationJobObject failed: %lu\n", Error);

    /* Only the two handles are inherited */
    Inherited[0] = Input;
    Inherited[1] = PipeWrite;
    pInitialize(NULL, 1, 0, &AttrSize);
    Si.lpAttributeList = HeapAlloc(GetProcessHeap(), 0, AttrSize);
    Ok = pInitialize(Si.lpAttributeList, 1, 0, &AttrSize);
    Error = GetLastError();
    ok(Ok, "InitializeProcThreadAttributeList failed: %lu\n", Error);
    Ok = pUpdate(Si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, Inherited, sizeof(Inherited), NULL, NULL);
    Error = GetLastError();
    ok(Ok, "UpdateProcThreadAttribute failed: %lu\n", Error);

    _snwprintf(Command, _countof(Command), L"\"%ls\" %Ix %Ix \"%ls\" \"%ls\"",
               Child, (ULONG_PTR)Input, (ULONG_PTR)PipeWrite, Unreadable, Medium);
    /* detached, as the service starts its worker: with CREATE_NO_WINDOW Windows does not start a console program on
     * this token (0xC0000142) */
    Created = CreateProcessAsUserW(Token, NULL, Command, NULL, NULL, TRUE,
                                   CREATE_SUSPENDED | DETACHED_PROCESS | EXTENDED_STARTUPINFO_PRESENT,
                                   NULL, Dir, &Si.StartupInfo, &Pi);
    Error = GetLastError();
    ok(Created, "CreateProcessAsUser on the worker token failed: %lu\n", Error);
    if (Created)
    {
        Ok = AssignProcessToJobObject(Job, Pi.hProcess);
        Error = GetLastError();
        ok(Ok, "AssignProcessToJobObject failed: %lu\n", Error);
        ResumeThread(Pi.hThread);
        CloseHandle(Pi.hThread);
        CloseHandle(PipeWrite);
        PipeWrite = NULL;
        ZeroMemory(&Report, sizeof(Report));
        Read = 0;
        Ok = ReadFile(Pipe, &Report, sizeof(Report), &Read, NULL);
        Error = GetLastError();
        ok(Ok && Read == sizeof(Report), "no report from the worker: %lu (%lu bytes)\n", Error, Read);
        ok(WaitForSingleObject(Pi.hProcess, 30000) == WAIT_OBJECT_0, "the worker did not exit\n");
        Exit = 0xdead;
        GetExitCodeProcess(Pi.hProcess, &Exit);
        ok(Exit == 0, "the worker exit code is %lx\n", Exit);
        CloseHandle(Pi.hProcess);

        /* Report.Integrity and Report.Privileges stay 0: the process cannot open its own token */
        ok(Report.Integrity == 0 && Report.Privileges == 0, "the worker read its token: %lx, %lu\n", Report.Integrity, Report.Privileges);
        ok(Report.ReadHandle == 0, "reading the inherited file handle: %lu\n", Report.ReadHandle);
        ok(Report.Unreadable == ERROR_ACCESS_DENIED, "opening the owner-only file: %lu\n", Report.Unreadable);
        ok(Report.WriteMedium == ERROR_ACCESS_DENIED, "opening a medium-integrity file for writing: %lu\n", Report.WriteMedium);
        ok(Report.ReadMedium == 0, "opening a medium-integrity file for reading: %lu\n", Report.ReadMedium);
        ok(Report.Spawn != 0, "the worker started a child process\n");
    }

    if (PipeWrite) CloseHandle(PipeWrite);
    pDelete(Si.lpAttributeList);
    HeapFree(GetProcessHeap(), 0, Si.lpAttributeList);
    CloseHandle(Pipe);
    CloseHandle(Input);
    CloseHandle(Job);
    CloseHandle(Token);
    if (UnreadableFile != INVALID_HANDLE_VALUE) CloseHandle(UnreadableFile);
    if (MediumFile != INVALID_HANDLE_VALUE) CloseHandle(MediumFile);
    DeleteFileW(Unreadable);
    DeleteFileW(Medium);
}
