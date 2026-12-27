/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Tests for the job object UI restrictions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

/*
 * Chromium 109, sandbox/win/src/job.cc. The JobLevel cases there fall through
 * into each other, so each level takes the flags of the ones below it too:
 * kLockdown adds the four here to kLimitedUser's, which comes to all eight.
 */
#define JOB_LIMITEDUSER_UI (JOB_OBJECT_UILIMIT_DISPLAYSETTINGS | \
                            JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS| \
                            JOB_OBJECT_UILIMIT_DESKTOP         | \
                            JOB_OBJECT_UILIMIT_EXITWINDOWS)

#define JOB_LOCKDOWN_UI (JOB_LIMITEDUSER_UI                 | \
                         JOB_OBJECT_UILIMIT_WRITECLIPBOARD  | \
                         JOB_OBJECT_UILIMIT_READCLIPBOARD   | \
                         JOB_OBJECT_UILIMIT_HANDLES         | \
                         JOB_OBJECT_UILIMIT_GLOBALATOMS)

static const ULONG SingleRestrictions[] =
{
    JOB_OBJECT_UILIMIT_HANDLES,
    JOB_OBJECT_UILIMIT_READCLIPBOARD,
    JOB_OBJECT_UILIMIT_WRITECLIPBOARD,
    JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS,
    JOB_OBJECT_UILIMIT_DISPLAYSETTINGS,
    JOB_OBJECT_UILIMIT_GLOBALATOMS,
    JOB_OBJECT_UILIMIT_DESKTOP,
    JOB_OBJECT_UILIMIT_EXITWINDOWS,
};

static
BOOL
SetRestrictions(
    _In_ HANDLE hJob,
    _In_ ULONG Restrictions)
{
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;

    Info.UIRestrictionsClass = Restrictions;
    return SetInformationJobObject(hJob,
                                   JobObjectBasicUIRestrictions,
                                   &Info,
                                   sizeof(Info));
}

static
void
test_RoundTrip(void)
{
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;
    HANDLE hJob;
    DWORD Returned;
    BOOL Success;
    ULONG i;

    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;

    /* A fresh job restricts nothing */
    memset(&Info, 0xAA, sizeof(Info));
    Returned = 0;
    SetLastError(0xDEADBEEF);
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info),
                                        &Returned);
    ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
    ok_long(Info.UIRestrictionsClass, 0);
    ok_long(Returned, sizeof(Info));

    /* Every flag on its own, so one mistake cannot hide behind the others */
    for (i = 0; i < _countof(SingleRestrictions); i++)
    {
        SetLastError(0xDEADBEEF);
        Success = SetRestrictions(hJob, SingleRestrictions[i]);
        ok(Success != FALSE, "Setting 0x%lx failed with %lu\n",
           SingleRestrictions[i], GetLastError());
        if (Success == FALSE)
        {
            /* Everything below only means something once it is set */
            skip("0x%lx could not be set\n", SingleRestrictions[i]);
            continue;
        }

        memset(&Info, 0xAA, sizeof(Info));
        Returned = 0;
        Success = QueryInformationJobObject(hJob,
                                            JobObjectBasicUIRestrictions,
                                            &Info,
                                            sizeof(Info),
                                            &Returned);
        ok(Success != FALSE, "Querying 0x%lx failed with %lu\n",
           SingleRestrictions[i], GetLastError());
        if (Success == FALSE)
        {
            skip("0x%lx could not be queried\n", SingleRestrictions[i]);
        }
        else
        {
            ok_long(Info.UIRestrictionsClass, SingleRestrictions[i]);
            ok_long(Returned, sizeof(Info));
        }

        /* Back to nothing, which drops the per-job state win32k keeps */
        SetLastError(0xDEADBEEF);
        Success = SetRestrictions(hJob, 0);
        ok(Success != FALSE, "Clearing 0x%lx failed with %lu\n",
           SingleRestrictions[i], GetLastError());
        if (Success == FALSE)
        {
            /* The job stays restricted, so the round after this one would be
               starting from the wrong place */
            skip("0x%lx could not be cleared\n", SingleRestrictions[i]);
            continue;
        }

        memset(&Info, 0xAA, sizeof(Info));
        Success = QueryInformationJobObject(hJob,
                                            JobObjectBasicUIRestrictions,
                                            &Info,
                                            sizeof(Info),
                                            NULL);
        ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
        if (Success != FALSE)
            ok_long(Info.UIRestrictionsClass, 0);
    }

    /* All of them at once */
    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, JOB_OBJECT_UILIMIT_ALL);
    ok(Success != FALSE, "Setting JOB_OBJECT_UILIMIT_ALL failed with %lu\n", GetLastError());

    memset(&Info, 0xAA, sizeof(Info));
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info),
                                        NULL);
    ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
    ok_long(Info.UIRestrictionsClass, JOB_OBJECT_UILIMIT_ALL);

    /* Setting the same value twice is not an error */
    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, JOB_OBJECT_UILIMIT_ALL);
    ok(Success != FALSE, "Setting the same restrictions again failed with %lu\n",
       GetLastError());

    /* Close it while still restricted, to exercise the delete path */
    CloseHandle(hJob);
}

static
void
test_InvalidParameters(void)
{
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;
    HANDLE hJob;
    DWORD Returned;
    BOOL Success;

    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;

    /* Undefined bits must be rejected, and must not be stored */
    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, 0xDEAD0000);
    ok(Success == FALSE, "Setting undefined restrictions succeeded\n");
    ok_err(ERROR_INVALID_PARAMETER);

    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, JOB_OBJECT_UILIMIT_ALL | 0x100);
    ok(Success == FALSE, "Setting one undefined bit succeeded\n");
    ok_err(ERROR_INVALID_PARAMETER);

    memset(&Info, 0xAA, sizeof(Info));
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info),
                                        NULL);
    ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
    ok_long(Info.UIRestrictionsClass, 0);

    /* The class is fixed length in both directions */
    Info.UIRestrictionsClass = JOB_OBJECT_UILIMIT_HANDLES;
    SetLastError(0xDEADBEEF);
    Success = SetInformationJobObject(hJob,
                                      JobObjectBasicUIRestrictions,
                                      &Info,
                                      sizeof(Info) - 1);
    ok(Success == FALSE, "SetInformationJobObject with a short buffer succeeded\n");
    ok_err(ERROR_BAD_LENGTH);

    SetLastError(0xDEADBEEF);
    Success = SetInformationJobObject(hJob,
                                      JobObjectBasicUIRestrictions,
                                      &Info,
                                      sizeof(Info) + 1);
    ok(Success == FALSE, "SetInformationJobObject with a long buffer succeeded\n");
    ok_err(ERROR_BAD_LENGTH);

    Returned = 0;
    SetLastError(0xDEADBEEF);
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info) - 1,
                                        &Returned);
    ok(Success == FALSE, "QueryInformationJobObject with a short buffer succeeded\n");
    ok_err(ERROR_BAD_LENGTH);

    /* An inaccessible buffer must be reported, not raised */
    SetLastError(0xDEADBEEF);
    Success = SetInformationJobObject(hJob,
                                      JobObjectBasicUIRestrictions,
                                      NULL,
                                      sizeof(Info));
    ok(Success == FALSE, "SetInformationJobObject with a NULL buffer succeeded\n");
    ok_err(ERROR_NOACCESS);

    CloseHandle(hJob);
}

/* A handle without JOB_OBJECT_SET_ATTRIBUTES may not change the restrictions */
static
void
test_Access(void)
{
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;
    HANDLE hJob, hQueryOnly;
    BOOL Success;

    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;

    hQueryOnly = NULL;
    Success = DuplicateHandle(GetCurrentProcess(),
                              hJob,
                              GetCurrentProcess(),
                              &hQueryOnly,
                              JOB_OBJECT_QUERY,
                              FALSE,
                              0);
    ok(Success != FALSE, "DuplicateHandle failed with %lu\n", GetLastError());
    if (Success)
    {
        SetLastError(0xDEADBEEF);
        Success = SetRestrictions(hQueryOnly, JOB_OBJECT_UILIMIT_HANDLES);
        ok(Success == FALSE, "Setting restrictions through a query handle succeeded\n");
        ok_err(ERROR_ACCESS_DENIED);

        memset(&Info, 0xAA, sizeof(Info));
        Success = QueryInformationJobObject(hQueryOnly,
                                            JobObjectBasicUIRestrictions,
                                            &Info,
                                            sizeof(Info),
                                            NULL);
        ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
        ok_long(Info.UIRestrictionsClass, 0);

        CloseHandle(hQueryOnly);
    }

    CloseHandle(hJob);
}

/*
 * The two policies the Chromium sandbox builds, in the order it builds them.
 * The GPU one excepts every UI restriction away again, which has to end up
 * clearing them rather than failing.
 */
static
void
test_SandboxPolicies(void)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION ExtendedLimit;
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;
    HANDLE hJob;
    BOOL Success;

    /* sandbox::Job::Init(JOB_LOCKDOWN) */
    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;

    memset(&ExtendedLimit, 0, sizeof(ExtendedLimit));
    ExtendedLimit.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION |
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    ExtendedLimit.BasicLimitInformation.ActiveProcessLimit = 1;

    SetLastError(0xDEADBEEF);
    Success = SetInformationJobObject(hJob,
                                      JobObjectExtendedLimitInformation,
                                      &ExtendedLimit,
                                      sizeof(ExtendedLimit));
    ok(Success != FALSE, "Setting the lockdown limits failed with %lu\n", GetLastError());

    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, JOB_LOCKDOWN_UI);
    ok(Success != FALSE, "Setting the lockdown restrictions failed with %lu\n",
       GetLastError());

    memset(&Info, 0xAA, sizeof(Info));
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info),
                                        NULL);
    ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
    ok_long(Info.UIRestrictionsClass, JOB_LOCKDOWN_UI);

    CloseHandle(hJob);

    /* Job::Init(JobLevel::kLimitedUser), which does not take kLockdown's four */
    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;

    memset(&ExtendedLimit, 0, sizeof(ExtendedLimit));
    ExtendedLimit.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    ExtendedLimit.BasicLimitInformation.ActiveProcessLimit = 1;

    SetLastError(0xDEADBEEF);
    Success = SetInformationJobObject(hJob,
                                      JobObjectExtendedLimitInformation,
                                      &ExtendedLimit,
                                      sizeof(ExtendedLimit));
    ok(Success != FALSE, "Setting the limited user limits failed with %lu\n", GetLastError());

    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, JOB_LIMITEDUSER_UI);
    ok(Success != FALSE, "Setting the limited user restrictions failed with %lu\n",
       GetLastError());

    memset(&Info, 0xAA, sizeof(Info));
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info),
                                        NULL);
    ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
    ok_long(Info.UIRestrictionsClass, JOB_LIMITEDUSER_UI);

    CloseHandle(hJob);

    /*
     * job.cc applies the caller's exceptions as
     * jbur.UIRestrictionsClass &= ~ui_exceptions before its single
     * SetInformationJobObject, so a delegate that excepts everything away asks
     * for a mask of zero. That has to be accepted, not refused.
     */
    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;

    SetLastError(0xDEADBEEF);
    Success = SetRestrictions(hJob, JOB_LOCKDOWN_UI & ~JOB_OBJECT_UILIMIT_ALL);
    ok(Success != FALSE, "Excepting every restriction away failed with %lu\n",
       GetLastError());

    memset(&Info, 0xAA, sizeof(Info));
    Success = QueryInformationJobObject(hJob,
                                        JobObjectBasicUIRestrictions,
                                        &Info,
                                        sizeof(Info),
                                        NULL);
    ok(Success != FALSE, "QueryInformationJobObject failed with %lu\n", GetLastError());
    ok_long(Info.UIRestrictionsClass, 0);

    CloseHandle(hJob);
}

/* A completion port associated with a job reports a process that is assigned to it,
 * its exit and the end of the last process, with the key given at association. */
static
VOID
test_CompletionPort(VOID)
{
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT Port;
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Child = { 0 };
    WCHAR Command[MAX_PATH + 32];
    HANDLE hJob, hPort;
    DWORD Message, i;
    ULONG_PTR Key;
    LPOVERLAPPED Overlapped;
    BOOL SeenNew = FALSE, SeenExit = FALSE, SeenZero = FALSE;

    hJob = CreateJobObjectW(NULL, NULL);
    hPort = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    ok(hJob != NULL && hPort != NULL, "CreateJobObject/CreateIoCompletionPort failed: %lu\n", GetLastError());
    if (!hJob || !hPort)
        goto Cleanup;

    Port.CompletionKey = (PVOID)(ULONG_PTR)0x1234;
    Port.CompletionPort = hPort;
    ok(SetInformationJobObject(hJob, JobObjectAssociateCompletionPortInformation, &Port, sizeof(Port)),
       "Associating the port failed: %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!SetInformationJobObject(hJob, JobObjectAssociateCompletionPortInformation, &Port, sizeof(Port) - 1),
       "A short association succeeded\n");
    ok(GetLastError() == ERROR_BAD_LENGTH, "Error %lu\n", GetLastError());

    GetSystemDirectoryW(Command, MAX_PATH);
    StringCchCatW(Command, RTL_NUMBER_OF(Command), L"\\cmd.exe /c exit 3");
    if (!CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, NULL, &Startup, &Child))
    {
        skip("CreateProcess failed: %lu\n", GetLastError());
        goto Cleanup;
    }
    ok(AssignProcessToJobObject(hJob, Child.hProcess), "AssignProcessToJobObject failed: %lu\n", GetLastError());
    ResumeThread(Child.hThread);
    WaitForSingleObject(Child.hProcess, 30000);

    for (i = 0; i < 16 && !SeenZero; i++)
    {
        if (!GetQueuedCompletionStatus(hPort, &Message, &Key, &Overlapped, 5000))
            break;
        ok(Key == 0x1234, "Message %lu with key 0x%Ix\n", Message, Key);
        /* Windows 10 also reports the console host the child starts in the job */
        if (Message == JOB_OBJECT_MSG_NEW_PROCESS && (ULONG_PTR)Overlapped == Child.dwProcessId)
            SeenNew = TRUE;
        else if ((Message == JOB_OBJECT_MSG_EXIT_PROCESS || Message == JOB_OBJECT_MSG_ABNORMAL_EXIT_PROCESS) &&
                 (ULONG_PTR)Overlapped == Child.dwProcessId)
            SeenExit = TRUE;
        else if (Message == JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO)
        {
            SeenZero = TRUE;
        }
    }
    ok(SeenNew, "No JOB_OBJECT_MSG_NEW_PROCESS for the child\n");
    ok(SeenExit, "No exit message for the child\n");
    ok(SeenZero, "No JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO\n");
    CloseHandle(Child.hThread);
    CloseHandle(Child.hProcess);

Cleanup:
    if (hJob)
        CloseHandle(hJob);
    if (hPort)
        CloseHandle(hPort);
}

/* A caller woken by "no active process" on the completion port can delete the
 * image file of the process that ended: the file is no longer mapped by then */
static
VOID
test_ImageDeleteAfterActiveZero(VOID)
{
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT Port;
    WCHAR Self[MAX_PATH], Copy[MAX_PATH], Dir[MAX_PATH], CmdLine[MAX_PATH * 2];
    DWORD Length, Message, Round, Refused = 0, LastError = 0;
    HANDLE hJob, hPort;

    Length = GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    ok(Length != 0 && Length < ARRAYSIZE(Self), "GetModuleFileNameW failed: %lu\n", GetLastError());
    if (Length == 0 || Length >= ARRAYSIZE(Self) || !GetTempPathW(ARRAYSIZE(Dir), Dir))
        return;

    for (Round = 0; Round < 20; Round++)
    {
        STARTUPINFOW Startup = { sizeof(Startup) };
        PROCESS_INFORMATION Child = { 0 };
        ULONG_PTR Key;
        LPOVERLAPPED Overlapped;
        BOOL SeenZero = FALSE;
        DWORD i;

        StringCchPrintfW(Copy, ARRAYSIZE(Copy), L"%sjobimg%lu_%lu.exe", Dir, GetCurrentProcessId(), Round);
        if (!CopyFileW(Self, Copy, FALSE))
        {
            skip("CopyFile failed: %lu\n", GetLastError());
            return;
        }

        hJob = CreateJobObjectW(NULL, NULL);
        hPort = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
        ok(hJob != NULL && hPort != NULL, "CreateJobObject/CreateIoCompletionPort failed: %lu\n", GetLastError());
        Port.CompletionKey = (PVOID)(ULONG_PTR)0x77;
        Port.CompletionPort = hPort;
        if (!hJob || !hPort ||
            !SetInformationJobObject(hJob, JobObjectAssociateCompletionPortInformation, &Port, sizeof(Port)))
        {
            if (hJob) CloseHandle(hJob);
            if (hPort) CloseHandle(hPort);
            DeleteFileW(Copy);
            return;
        }

        StringCchPrintfW(CmdLine, ARRAYSIZE(CmdLine), L"\"%s\" JobObject exitchild", Copy);
        if (!CreateProcessW(NULL, CmdLine, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, NULL,
                            &Startup, &Child))
        {
            skip("CreateProcess failed: %lu\n", GetLastError());
            CloseHandle(hJob);
            CloseHandle(hPort);
            DeleteFileW(Copy);
            return;
        }
        ok(AssignProcessToJobObject(hJob, Child.hProcess), "AssignProcessToJobObject failed: %lu\n", GetLastError());
        ResumeThread(Child.hThread);

        for (i = 0; i < 16 && !SeenZero; i++)
        {
            if (!GetQueuedCompletionStatus(hPort, &Message, &Key, &Overlapped, 10000))
                break;
            if (Message == JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO)
                SeenZero = TRUE;
        }
        ok(SeenZero, "No JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO\n");

        /* The process handle stays open, as a process-start helper keeps it */
        if (!DeleteFileW(Copy))
        {
            Refused++;
            LastError = GetLastError();
            WaitForSingleObject(Child.hProcess, 30000);
            DeleteFileW(Copy);
        }
        CloseHandle(Child.hThread);
        CloseHandle(Child.hProcess);
        CloseHandle(hJob);
        CloseHandle(hPort);
    }
    ok(Refused == 0, "Deleting the image right after active-process-zero failed %lu of 20 times, last error %lu\n",
       Refused, LastError);
}

/* The limits a job was given come back from a query, in the caller's layout */
static
VOID
test_LimitQuery(VOID)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Set, Got;
    JOBOBJECT_BASIC_LIMIT_INFORMATION Basic;
    HANDLE hJob = CreateJobObjectW(NULL, NULL);
    DWORD Length = 0;

    ok(hJob != NULL, "CreateJobObject failed: %lu\n", GetLastError());
    if (!hJob)
        return;
    ZeroMemory(&Set, sizeof(Set));
    Set.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
                                           JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    Set.BasicLimitInformation.ActiveProcessLimit = 1;
    Set.ProcessMemoryLimit = 0x10000000;
    ok(SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Set, sizeof(Set)),
       "SetInformationJobObject failed: %lu\n", GetLastError());
    memset(&Got, 0xcc, sizeof(Got));
    ok(QueryInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Got, sizeof(Got), &Length),
       "QueryInformationJobObject failed: %lu\n", GetLastError());
    ok(Length == sizeof(Got), "Length %lu\n", Length);
    ok(Got.BasicLimitInformation.LimitFlags == Set.BasicLimitInformation.LimitFlags, "Flags 0x%lx\n",
       Got.BasicLimitInformation.LimitFlags);
    ok(Got.BasicLimitInformation.ActiveProcessLimit == 1, "Active process limit %lu\n",
       Got.BasicLimitInformation.ActiveProcessLimit);
    ok(Got.ProcessMemoryLimit == 0x10000000, "Process memory limit 0x%Ix\n", Got.ProcessMemoryLimit);
    memset(&Basic, 0xcc, sizeof(Basic));
    Length = 0;
    ok(QueryInformationJobObject(hJob, JobObjectBasicLimitInformation, &Basic, sizeof(Basic), &Length),
       "QueryInformationJobObject(basic) failed: %lu\n", GetLastError());
    ok(Length == sizeof(Basic), "Length %lu\n", Length);
    ok(Basic.LimitFlags == Set.BasicLimitInformation.LimitFlags, "Basic flags 0x%lx\n", Basic.LimitFlags);
    SetLastError(0xdeadbeef);
    ok(!QueryInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Got, sizeof(Got) - 1, &Length),
       "A short query succeeded\n");
    ok(GetLastError() == ERROR_BAD_LENGTH, "Error %lu\n", GetLastError());
    CloseHandle(hJob);
}

/*
 * The memory limits are kept as page counts. A limit of 4 GB or more must read
 * back unchanged; the pages were shifted back in 32 bits, which dropped the
 * high part on 64-bit.
 */
static
void
test_LimitQueryLarge(VOID)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Set, Got;
    HANDLE hJob;
    DWORD Length = 0;
    SIZE_T Process, JobLimit;

#ifdef _WIN64
    Process = (SIZE_T)8 << 30;
    JobLimit = (SIZE_T)12 << 30;
#else
    Process = 0x7FFFF000;
    JobLimit = 0x40000000;
#endif
    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed: %lu\n", GetLastError());
    if (!hJob)
        return;
    ZeroMemory(&Set, sizeof(Set));
    Set.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_JOB_MEMORY;
    Set.ProcessMemoryLimit = Process;
    Set.JobMemoryLimit = JobLimit;
    ok(SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Set, sizeof(Set)),
       "SetInformationJobObject failed: %lu\n", GetLastError());
    memset(&Got, 0xcc, sizeof(Got));
    ok(QueryInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Got, sizeof(Got), &Length),
       "QueryInformationJobObject failed: %lu\n", GetLastError());
    ok(Got.ProcessMemoryLimit == Process, "Process memory limit 0x%Ix, expected 0x%Ix\n",
       Got.ProcessMemoryLimit, Process);
    ok(Got.JobMemoryLimit == JobLimit, "Job memory limit 0x%Ix, expected 0x%Ix\n", Got.JobMemoryLimit, JobLimit);
    CloseHandle(hJob);
}

/*
 * Regression test for bugcheck 0x20 (KERNEL_APC_PENDING_DURING_EXIT).
 *
 * A process that self-assigns to a job with JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
 * and then closes the last job handle makes the kernel terminate the current
 * process from the job-close kill path. If that termination runs the current
 * threads exit from inside the job lock critical region, PspExitThread exits
 * with APCs disabled and the machine bugchecks (0x20). Nodes child_process
 * and Chromium use exactly this pattern on teardown.
 *
 * This runs in a child process: on an unfixed kernel the child (and the whole
 * VM) bugchecks, so the parents wait never returns. On a fixed kernel the
 * child is cleanly killed by kill-on-close and the parent observes its exit.
 */
static
int
KillOnCloseChild(void)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Eli;
    HANDLE hJob;

    hJob = CreateJobObjectW(NULL, NULL);
    if (hJob == NULL)
        return 11;

    ZeroMemory(&Eli, sizeof(Eli));
    Eli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Eli, sizeof(Eli)))
        return 12;

    if (!AssignProcessToJobObject(hJob, GetCurrentProcess()))
        return 13;

    /* Last handle: kill-on-close fires and should terminate us right here. */
    CloseHandle(hJob);

    /* Reaching this point means kill-on-close did not kill us. That is itself
       a behavior bug, but it is not the crash this test guards against. */
    return 123;
}

static
void
test_KillOnClose(void)
{
    WCHAR Self[MAX_PATH];
    WCHAR CmdLine[MAX_PATH + 32];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD Length, Wait, Code = 0xDEADBEEF;

    Length = GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    ok(Length != 0 && Length < ARRAYSIZE(Self), "GetModuleFileNameW failed: %lu\n", GetLastError());
    if (Length == 0 || Length >= ARRAYSIZE(Self))
        return;

    StringCchPrintfW(CmdLine, ARRAYSIZE(CmdLine), L"\"%s\" JobObject killchild", Self);

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessW(Self, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(FALSE, "CreateProcessW failed: %lu\n", GetLastError());
        return;
    }

    Wait = WaitForSingleObject(pi.hProcess, 30000);
    /* The important assertion: the child terminated (and the machine survived).
       On an unfixed kernel the kill-on-close path bugchecks and we never get
       here at all. */
    ok(Wait == WAIT_OBJECT_0, "kill-on-close child did not terminate (hang/bugcheck), wait=%lu\n", Wait);
    if (Wait == WAIT_OBJECT_0)
    {
        GetExitCodeProcess(pi.hProcess, &Code);
        ok(Code != 123, "kill-on-close did not terminate the self-assigned process (exit=%lu)\n", Code);
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

/*
 * Nested jobs (Windows 8 and later): a process that already is in a job can be
 * assigned to a second one, which then becomes a child of the first. Chromium
 * and Firefox need this: their sandbox puts every child process into a job of
 * its own, and the children already are in the job of whatever started the
 * browser (a CI agent, Playwright, a test runner).
 *
 * The expected results were taken from Windows 10 22H2.
 */
static
BOOL
CreateSleepChild(
    _In_ DWORD Flags,
    _Out_ PROCESS_INFORMATION *pi)
{
    WCHAR Self[MAX_PATH];
    WCHAR CmdLine[MAX_PATH + 32];
    STARTUPINFOW si;
    DWORD Length;

    Length = GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    if (Length == 0 || Length >= ARRAYSIZE(Self))
        return FALSE;

    StringCchPrintfW(CmdLine, ARRAYSIZE(CmdLine), L"\"%s\" JobObject sleepchild", Self);
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    return CreateProcessW(Self, CmdLine, NULL, NULL, FALSE, Flags | CREATE_SUSPENDED,
                          NULL, NULL, &si, pi);
}

static
HANDLE
CreateJobWithFlags(
    _In_ DWORD LimitFlags,
    _In_ DWORD ActiveProcessLimit)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Eli;
    HANDLE hJob;

    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob != NULL && LimitFlags != 0)
    {
        ZeroMemory(&Eli, sizeof(Eli));
        Eli.BasicLimitInformation.LimitFlags = LimitFlags;
        Eli.BasicLimitInformation.ActiveProcessLimit = ActiveProcessLimit;
        ok(SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Eli, sizeof(Eli)),
           "SetInformationJobObject failed with %lu\n", GetLastError());
    }
    return hJob;
}

static
BOOL
InJob(
    _In_ HANDLE hProcess,
    _In_ HANDLE hJob)
{
    BOOL Result = FALSE;

    ok(IsProcessInJob(hProcess, hJob, &Result), "IsProcessInJob failed with %lu\n", GetLastError());
    return Result;
}

static
void
CheckAccounting(
    _In_ HANDLE hJob,
    _In_ ULONG Total,
    _In_ ULONG Active,
    _In_ ULONG Line)
{
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION Info;

    ZeroMemory(&Info, sizeof(Info));
    ok(QueryInformationJobObject(hJob, JobObjectBasicAccountingInformation, &Info, sizeof(Info), NULL),
       "line %lu: QueryInformationJobObject failed with %lu\n", Line, GetLastError());
    ok(Info.TotalProcesses == Total, "line %lu: TotalProcesses = %lu, expected %lu\n", Line, Info.TotalProcesses, Total);
    ok(Info.ActiveProcesses == Active, "line %lu: ActiveProcesses = %lu, expected %lu\n", Line, Info.ActiveProcesses, Active);
}

static
void
CheckProcessCount(
    _In_ HANDLE hJob,
    _In_ ULONG Count,
    _In_ ULONG Line)
{
    struct
    {
        JOBOBJECT_BASIC_PROCESS_ID_LIST List;
        ULONG_PTR More[7];
    } Buffer;

    ZeroMemory(&Buffer, sizeof(Buffer));
    ok(QueryInformationJobObject(hJob, JobObjectBasicProcessIdList, &Buffer, sizeof(Buffer), NULL),
       "line %lu: QueryInformationJobObject failed with %lu\n", Line, GetLastError());
    ok(Buffer.List.NumberOfAssignedProcesses == Count,
       "line %lu: NumberOfAssignedProcesses = %lu, expected %lu\n", Line, Buffer.List.NumberOfAssignedProcesses, Count);
    ok(Buffer.List.NumberOfProcessIdsInList == Count,
       "line %lu: NumberOfProcessIdsInList = %lu, expected %lu\n", Line, Buffer.List.NumberOfProcessIdsInList, Count);
}

static
void
KillAndClose(PROCESS_INFORMATION *pi)
{
    TerminateProcess(pi->hProcess, 1);
    CloseHandle(pi->hThread);
    CloseHandle(pi->hProcess);
}

static
void
test_NestedAssignment(void)
{
    PROCESS_INFORMATION Child, Other, Third;
    HANDLE hOuter, hInner, hRoot, hLimit;
    DWORD Wait, Code;
    BOOL Success;

    hOuter = CreateJobWithFlags(0, 0);
    hInner = CreateJobWithFlags(0, 0);
    hRoot = CreateJobWithFlags(0, 0);
    hLimit = CreateJobWithFlags(JOB_OBJECT_LIMIT_ACTIVE_PROCESS, 1);

    /* Whatever job the test itself runs in, the child is in it too. */
    ok(CreateSleepChild(0, &Child), "CreateProcess failed with %lu\n", GetLastError());
    ok(CreateSleepChild(0, &Other), "CreateProcess failed with %lu\n", GetLastError());
    ok(CreateSleepChild(0, &Third), "CreateProcess failed with %lu\n", GetLastError());

    /* The outer job takes the child (nesting under the job of the test, if there is one) */
    Success = AssignProcessToJobObject(hOuter, Child.hProcess);
    ok(Success, "assigning to the outer job failed with %lu\n", GetLastError());
    ok(InJob(Child.hProcess, hOuter), "child is not in the outer job\n");
    CheckAccounting(hOuter, 1, 1, __LINE__);

    /* The child is in a job already, the second one nests below the first */
    SetLastError(0xDEADBEEF);
    Success = AssignProcessToJobObject(hInner, Child.hProcess);
    ok(Success, "assigning a process in a job to a second job failed with %lu\n", GetLastError());
    ok(InJob(Child.hProcess, hInner), "child is not in the inner job\n");
    ok(InJob(Child.hProcess, hOuter), "child left the outer job\n");
    ok(InJob(Child.hProcess, NULL), "child is in no job\n");
    ok(!InJob(GetCurrentProcess(), hInner), "the test process is in the inner job\n");

    /* Members of a child job count in the parent too, once */
    CheckAccounting(hInner, 1, 1, __LINE__);
    CheckAccounting(hOuter, 1, 1, __LINE__);
    CheckProcessCount(hInner, 1, __LINE__);
    CheckProcessCount(hOuter, 1, __LINE__);

    /* Assigning to a job the process is in already, or to a parent of it, succeeds */
    Success = AssignProcessToJobObject(hInner, Child.hProcess);
    ok(Success, "assigning to the job it is in failed with %lu\n", GetLastError());
    Success = AssignProcessToJobObject(hOuter, Child.hProcess);
    ok(Success, "assigning to the parent job failed with %lu\n", GetLastError());
    CheckAccounting(hInner, 1, 1, __LINE__);
    CheckAccounting(hOuter, 1, 1, __LINE__);

    /* The inner job has a parent, so only members of that parent may join it */
    Success = AssignProcessToJobObject(hRoot, Other.hProcess);
    ok(Success, "assigning to an unrelated job failed with %lu\n", GetLastError());
    SetLastError(0xDEADBEEF);
    Success = AssignProcessToJobObject(hInner, Other.hProcess);
    ok(!Success, "assigning to a job whose parent the process is not in succeeded\n");
    ok_err(ERROR_ACCESS_DENIED);
    ok(!InJob(Other.hProcess, hInner), "process joined the inner job\n");

    KillAndClose(&Other);

    /* The active process limit counts the members of the job itself */
    ok(CreateSleepChild(0, &Other), "CreateProcess failed with %lu\n", GetLastError());
    Success = AssignProcessToJobObject(hOuter, Third.hProcess);
    ok(Success, "assigning to the outer job failed with %lu\n", GetLastError());
    Success = AssignProcessToJobObject(hOuter, Other.hProcess);
    ok(Success, "assigning to the outer job failed with %lu\n", GetLastError());
    Success = AssignProcessToJobObject(hLimit, Third.hProcess);
    ok(Success, "assigning below the outer job to the limited job failed with %lu\n", GetLastError());
    SetLastError(0xDEADBEEF);
    Success = AssignProcessToJobObject(hLimit, Other.hProcess);
    ok(!Success, "assigning beyond the active process limit succeeded\n");
    ok_err(ERROR_NOT_ENOUGH_QUOTA);
    ok(!InJob(Other.hProcess, hLimit), "process joined the full job\n");
    CheckAccounting(hLimit, 1, 1, __LINE__);

    /* Terminating the outer job terminates the members of the inner job */
    ResumeThread(Child.hThread);
    Success = TerminateJobObject(hOuter, 77);
    ok(Success, "TerminateJobObject failed with %lu\n", GetLastError());
    Wait = WaitForSingleObject(Child.hProcess, 5000);
    ok(Wait == WAIT_OBJECT_0, "member of the inner job survived TerminateJobObject on the outer job (wait=%lu)\n", Wait);
    Code = 0xDEADBEEF;
    GetExitCodeProcess(Child.hProcess, &Code);
    ok(Code == 77, "exit code = %lu, expected 77\n", Code);
    Wait = WaitForSingleObject(Third.hProcess, 5000);
    ok(Wait == WAIT_OBJECT_0, "member of the limited job survived TerminateJobObject on the outer job (wait=%lu)\n", Wait);
    Wait = WaitForSingleObject(Other.hProcess, 5000);
    ok(Wait == WAIT_OBJECT_0, "member of the outer job survived TerminateJobObject (wait=%lu)\n", Wait);
    CheckAccounting(hOuter, 3, 0, __LINE__);
    CheckAccounting(hInner, 1, 0, __LINE__);
    CheckProcessCount(hOuter, 0, __LINE__);
    CheckProcessCount(hInner, 0, __LINE__);

    KillAndClose(&Child);
    KillAndClose(&Other);
    KillAndClose(&Third);
    CloseHandle(hLimit);
    CloseHandle(hRoot);
    CloseHandle(hInner);
    CloseHandle(hOuter);
}

static
HANDLE
CreateUIJob(DWORD UIRestrictions)
{
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;
    HANDLE hJob = CreateJobWithFlags(0, 0);

    Info.UIRestrictionsClass = UIRestrictions;
    if (hJob && UIRestrictions)
        ok(SetInformationJobObject(hJob, JobObjectBasicUIRestrictions, &Info, sizeof(Info)),
           "setting UI limits 0x%lx failed with %lu\n", UIRestrictions, GetLastError());
    return hJob;
}

/*
 * Only one job of a chain sets UI limits. Measured on Windows 10 22H2, also when the test
 * runs in a job of its own without UI limits: a process may join a job with UI limits when
 * none of its jobs has them, and a job without them when one of its jobs has them; joining
 * a job with UI limits when one of its jobs has them fails with ERROR_NOT_SUPPORTED.
 */
static
void
test_NestedUILimits(void)
{
    static const struct
    {
        DWORD First, Second, Third;
        BOOL HasThird, SecondOk, ThirdOk;
    } Rows[] =
    {
        { 0, JOB_OBJECT_UILIMIT_READCLIPBOARD, 0, FALSE, TRUE, FALSE },
        { JOB_OBJECT_UILIMIT_HANDLES, JOB_OBJECT_UILIMIT_READCLIPBOARD, 0, FALSE, FALSE, FALSE },
        { JOB_OBJECT_UILIMIT_HANDLES, 0, 0, FALSE, TRUE, FALSE },
        { 0, JOB_OBJECT_UILIMIT_READCLIPBOARD, JOB_OBJECT_UILIMIT_HANDLES, TRUE, TRUE, FALSE },
        { 0, JOB_OBJECT_UILIMIT_READCLIPBOARD, 0, TRUE, TRUE, TRUE },
        { JOB_OBJECT_UILIMIT_HANDLES, 0, JOB_OBJECT_UILIMIT_READCLIPBOARD, TRUE, TRUE, FALSE },
    };
    PROCESS_INFORMATION Child;
    HANDLE hFirst, hSecond, hThird;
    BOOL Success;
    UINT i;

    for (i = 0; i < _countof(Rows); i++)
    {
        hFirst = CreateUIJob(Rows[i].First);
        hSecond = CreateUIJob(Rows[i].Second);
        hThird = Rows[i].HasThird ? CreateUIJob(Rows[i].Third) : NULL;
        if (!CreateSleepChild(0, &Child))
        {
            skip("%u: CreateProcess failed with %lu\n", i, GetLastError());
            break;
        }

        ok(AssignProcessToJobObject(hFirst, Child.hProcess), "%u: first job failed with %lu\n", i, GetLastError());

        SetLastError(0xDEADBEEF);
        Success = AssignProcessToJobObject(hSecond, Child.hProcess);
        ok(Success == Rows[i].SecondOk, "%u: second job %s\n", i, Success ? "took the process" : "failed");
        if (!Rows[i].SecondOk)
            ok(GetLastError() == ERROR_NOT_SUPPORTED, "%u: second job error %lu\n", i, GetLastError());
        ok(!!InJob(Child.hProcess, hSecond) == Rows[i].SecondOk, "%u: membership of the second job\n", i);
        ok(InJob(Child.hProcess, hFirst), "%u: the process left the first job\n", i);

        if (Rows[i].HasThird)
        {
            SetLastError(0xDEADBEEF);
            Success = AssignProcessToJobObject(hThird, Child.hProcess);
            ok(Success == Rows[i].ThirdOk, "%u: third job %s\n", i, Success ? "took the process" : "failed");
            if (!Rows[i].ThirdOk)
                ok(GetLastError() == ERROR_NOT_SUPPORTED, "%u: third job error %lu\n", i, GetLastError());
            ok(!!InJob(Child.hProcess, hThird) == Rows[i].ThirdOk, "%u: membership of the third job\n", i);
        }

        KillAndClose(&Child);
        if (hThird) CloseHandle(hThird);
        CloseHandle(hSecond);
        CloseHandle(hFirst);
    }
}

/*
 * UI limits set after the nesting, measured on Windows 10 22H2: they may be set on a
 * job of a chain where no other job has them, and changed or cleared on the job that
 * has them; setting them on a job when a job above or below it has them fails with
 * ERROR_NOT_SUPPORTED.
 */
static
void
test_NestedUILimitsLater(void)
{
    static const struct
    {
        DWORD Ui[3];
        UINT Count, SetIndex;
        DWORD SetUi;
        BOOL SetOk;
    } Rows[] =
    {
        { { 0, 0, 0 }, 2, 0, JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS, TRUE },
        { { 0, 0, 0 }, 2, 1, JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS, TRUE },
        { { 0, JOB_OBJECT_UILIMIT_HANDLES, 0 }, 2, 0, JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS, FALSE },
        { { JOB_OBJECT_UILIMIT_HANDLES, 0, 0 }, 2, 1, JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS, FALSE },
        { { 0, JOB_OBJECT_UILIMIT_HANDLES, 0 }, 2, 1, JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS, TRUE },
        { { 0, JOB_OBJECT_UILIMIT_HANDLES, 0 }, 2, 1, 0, TRUE },
        { { 0, 0, JOB_OBJECT_UILIMIT_HANDLES }, 3, 1, JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS, FALSE },
    };
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;
    PROCESS_INFORMATION Child;
    HANDLE hJob[3];
    BOOL Success;
    UINT i, j;

    for (i = 0; i < _countof(Rows); i++)
    {
        if (!CreateSleepChild(0, &Child))
        {
            skip("%u: CreateProcess failed with %lu\n", i, GetLastError());
            break;
        }
        for (j = 0; j < Rows[i].Count; j++)
        {
            hJob[j] = CreateUIJob(Rows[i].Ui[j]);
            ok(AssignProcessToJobObject(hJob[j], Child.hProcess), "%u: job %u failed with %lu\n", i, j, GetLastError());
        }

        Info.UIRestrictionsClass = Rows[i].SetUi;
        SetLastError(0xDEADBEEF);
        Success = SetInformationJobObject(hJob[Rows[i].SetIndex], JobObjectBasicUIRestrictions, &Info, sizeof(Info));
        ok(Success == Rows[i].SetOk, "%u: setting UI limits %s\n", i, Success ? "succeeded" : "failed");
        if (!Rows[i].SetOk)
            ok(GetLastError() == ERROR_NOT_SUPPORTED, "%u: error %lu\n", i, GetLastError());

        ok(QueryInformationJobObject(hJob[Rows[i].SetIndex], JobObjectBasicUIRestrictions, &Info, sizeof(Info), NULL),
           "%u: query failed with %lu\n", i, GetLastError());
        ok(Info.UIRestrictionsClass == (Rows[i].SetOk ? Rows[i].SetUi : Rows[i].Ui[Rows[i].SetIndex]),
           "%u: UI limits 0x%lx\n", i, Info.UIRestrictionsClass);

        KillAndClose(&Child);
        for (j = 0; j < Rows[i].Count; j++)
            CloseHandle(hJob[j]);
    }
}

static
BOOL
SetUILimits(
    _In_ HANDLE hJob,
    _In_ DWORD UIRestrictions)
{
    JOBOBJECT_BASIC_UI_RESTRICTIONS Info;

    Info.UIRestrictionsClass = UIRestrictions;
    return SetInformationJobObject(hJob, JobObjectBasicUIRestrictions, &Info, sizeof(Info));
}

/*
 * A job whose UI limits were set and cleared again still counts as a job with UI limits
 * of its chain, measured on Windows 10 22H2: for setting them on a job above or below it,
 * and for nesting either way round. A job never given UI limits does not.
 */
static
void
test_NestedUILimitsCleared(void)
{
    PROCESS_INFORMATION Child, Second;
    HANDLE hOuter, hInner, hLimited;
    BOOL Success;
    UINT Row;

    for (Row = 0; Row < 3; Row++)
    {
        if (!CreateSleepChild(0, &Child))
        {
            skip("%u: CreateProcess failed with %lu\n", Row, GetLastError());
            return;
        }
        hOuter = CreateUIJob(0);
        hInner = CreateUIJob(0);
        ok(AssignProcessToJobObject(hOuter, Child.hProcess), "%u: outer job failed with %lu\n", Row, GetLastError());
        ok(AssignProcessToJobObject(hInner, Child.hProcess), "%u: inner job failed with %lu\n", Row, GetLastError());

        /* Rows 0 and 2: set and cleared on the inner job; row 1: on the outer one */
        ok(SetUILimits(Row == 1 ? hOuter : hInner, JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS),
           "%u: setting UI limits failed with %lu\n", Row, GetLastError());
        ok(SetUILimits(Row == 1 ? hOuter : hInner, 0), "%u: clearing UI limits failed with %lu\n", Row, GetLastError());

        if (Row < 2)
        {
            SetLastError(0xDEADBEEF);
            Success = SetUILimits(Row == 1 ? hInner : hOuter, JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS);
            ok(!Success, "%u: UI limits were set on the other job\n", Row);
            ok_err(ERROR_NOT_SUPPORTED);
        }
        else if (CreateSleepChild(0, &Second))
        {
            /* A second process of the inner job may not join a job with UI limits below it */
            hLimited = CreateUIJob(JOB_OBJECT_UILIMIT_HANDLES);
            ok(AssignProcessToJobObject(hInner, Second.hProcess), "inner job failed with %lu\n", GetLastError());
            SetLastError(0xDEADBEEF);
            Success = AssignProcessToJobObject(hLimited, Second.hProcess);
            ok(!Success, "a job with UI limits took a process of a job whose limits were cleared\n");
            ok_err(ERROR_NOT_SUPPORTED);
            KillAndClose(&Second);
            CloseHandle(hLimited);
        }

        KillAndClose(&Child);
        CloseHandle(hInner);
        CloseHandle(hOuter);
    }

    /* The other way round: a process of a job with UI limits joins a job whose UI limits
       were set and cleared (refused), or one never given any (allowed); a process of a
       plain job joins the cleared one (allowed) */
    for (Row = 0; Row < 3; Row++)
    {
        if (!CreateSleepChild(0, &Child))
        {
            skip("%u: CreateProcess failed with %lu\n", Row, GetLastError());
            return;
        }
        hOuter = CreateUIJob(Row == 1 ? 0 : JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS);
        hInner = CreateUIJob(0);
        if (Row != 2)
        {
            ok(SetUILimits(hInner, JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS), "%u: setting failed with %lu\n", Row, GetLastError());
            ok(SetUILimits(hInner, 0), "%u: clearing failed with %lu\n", Row, GetLastError());
        }
        ok(AssignProcessToJobObject(hOuter, Child.hProcess), "%u: first job failed with %lu\n", Row, GetLastError());
        SetLastError(0xDEADBEEF);
        Success = AssignProcessToJobObject(hInner, Child.hProcess);
        ok(Success == (Row != 0), "%u: the second job %s\n", Row, Success ? "took the process" : "failed");
        if (Row == 0)
            ok_err(ERROR_NOT_SUPPORTED);

        KillAndClose(&Child);
        CloseHandle(hInner);
        CloseHandle(hOuter);
    }
}

/*
 * A chain as deep as it may get: Windows 10 22H2 puts a process that is in no job into 101
 * jobs one inside the other and refuses the 102nd with ERROR_NOT_SUPPORTED (measured). The
 * jobs below the top one are all looked at when UI limits are set on it, and closing the
 * handles from the top down leaves the whole chain to go away with the last one.
 */
#define DEEP_CHAIN 101

static
void
test_NestedUILimitsDeep(void)
{
    PROCESS_INFORMATION Child;
    HANDLE hJob[DEEP_CHAIN], hExtra;
    UINT Count, Levels, i;
    BOOL Success, InJob = TRUE;

    /* The limit counts the jobs the process was already in: start from none if possible */
    if (!CreateSleepChild(CREATE_BREAKAWAY_FROM_JOB, &Child) &&
        !CreateSleepChild(0, &Child))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        return;
    }
    if (!IsProcessInJob(Child.hProcess, NULL, &InJob))
        InJob = TRUE;
    Levels = InJob ? 32 : DEEP_CHAIN;
    if (InJob)
        skip("the child is in a job already, the depth limit is not tested\n");

    for (Count = 0; Count < Levels; Count++)
    {
        hJob[Count] = CreateUIJob(0);
        if (!AssignProcessToJobObject(hJob[Count], Child.hProcess))
        {
            ok(0, "job %u of the chain failed with %lu\n", Count, GetLastError());
            CloseHandle(hJob[Count]);
            break;
        }
    }

    if (Count == DEEP_CHAIN)
    {
        /* One more is refused, and the process stays where it was */
        hExtra = CreateUIJob(0);
        SetLastError(0xDEADBEEF);
        Success = AssignProcessToJobObject(hExtra, Child.hProcess);
        ok(!Success, "job %u of the chain took the process\n", Count);
        ok_err(ERROR_NOT_SUPPORTED);
        ok(IsProcessInJob(Child.hProcess, hJob[Count - 1], &Success) && Success,
           "the process left the deepest job\n");
        ok(IsProcessInJob(Child.hProcess, hExtra, &Success) && !Success,
           "the process is in the refused job\n");
        CloseHandle(hExtra);
    }

    if (Count == Levels)
    {
        ok(SetUILimits(hJob[Count - 1], JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS),
           "setting UI limits on the deepest job failed with %lu\n", GetLastError());
        SetLastError(0xDEADBEEF);
        Success = SetUILimits(hJob[0], JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS);
        ok(!Success, "UI limits were set on the top job above the deepest one\n");
        ok_err(ERROR_NOT_SUPPORTED);
        SetLastError(0xDEADBEEF);
        Success = SetUILimits(hJob[Count / 2], JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS);
        ok(!Success, "UI limits were set on a job in the middle\n");
        ok_err(ERROR_NOT_SUPPORTED);
    }

    KillAndClose(&Child);
    for (i = 0; i < Count; i++)
        CloseHandle(hJob[i]);
}

typedef struct _UI_RACE
{
    HANDLE hStart;
    HANDLE hJob;
    BOOL Success;
} UI_RACE;

static
DWORD
WINAPI
UIRaceThread(
    _In_ LPVOID Param)
{
    UI_RACE *Race = Param;

    WaitForSingleObject(Race->hStart, INFINITE);
    Race->Success = SetUILimits(Race->hJob, JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS);
    return 0;
}

/* Two threads setting UI limits at once on a job and on one two levels below it: never both */
static
void
test_NestedUILimitsRace(void)
{
    PROCESS_INFORMATION Child;
    UI_RACE Race[2];
    HANDLE hJob[3], hThread[2], hStart;
    UINT Round, i, Both = 0, Neither = 0;

    if (!CreateSleepChild(0, &Child))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        return;
    }
    for (Round = 0; Round < 200; Round++)
    {
        for (i = 0; i < 3; i++)
        {
            hJob[i] = CreateUIJob(0);
            AssignProcessToJobObject(hJob[i], Child.hProcess);
        }
        hStart = CreateEventW(NULL, TRUE, FALSE, NULL);
        for (i = 0; i < 2; i++)
        {
            Race[i].hStart = hStart;
            Race[i].hJob = hJob[i * 2];
            Race[i].Success = FALSE;
            hThread[i] = CreateThread(NULL, 0, UIRaceThread, &Race[i], 0, NULL);
        }
        SetEvent(hStart);
        WaitForMultipleObjects(2, hThread, TRUE, INFINITE);
        if (Race[0].Success && Race[1].Success)
            Both++;
        if (!Race[0].Success && !Race[1].Success)
            Neither++;
        for (i = 0; i < 2; i++)
            CloseHandle(hThread[i]);
        CloseHandle(hStart);

        /* The next round needs a fresh child: it stays a member of these jobs */
        KillAndClose(&Child);
        for (i = 0; i < 3; i++)
            CloseHandle(hJob[i]);
        if (!CreateSleepChild(0, &Child))
        {
            skip("CreateProcess failed with %lu\n", GetLastError());
            return;
        }
    }
    ok(Both == 0, "both jobs of a chain got UI limits in %u of 200 rounds\n", Both);
    ok(Neither == 0, "neither job got UI limits in %u of 200 rounds\n", Neither);
    KillAndClose(&Child);
}

static
void
test_NestedKillOnClose(void)
{
    PROCESS_INFORMATION Child;
    HANDLE hOuter, hInner;
    DWORD Wait;

    hOuter = CreateJobWithFlags(JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE, 0);
    hInner = CreateJobWithFlags(0, 0);

    ok(CreateSleepChild(0, &Child), "CreateProcess failed with %lu\n", GetLastError());
    ok(AssignProcessToJobObject(hOuter, Child.hProcess), "assign failed with %lu\n", GetLastError());
    ok(AssignProcessToJobObject(hInner, Child.hProcess), "nested assign failed with %lu\n", GetLastError());
    ResumeThread(Child.hThread);

    /* The last handle of the outer job is closed; its members include those of the inner job */
    CloseHandle(hOuter);
    Wait = WaitForSingleObject(Child.hProcess, 5000);
    ok(Wait == WAIT_OBJECT_0, "member of the inner job survived kill-on-close of the outer job (wait=%lu)\n", Wait);

    KillAndClose(&Child);
    CloseHandle(hInner);
}

/*
 * What a process of nested jobs gives to its children. Run in a process of its
 * own, as it joins the jobs for good. The exit code encodes the outcome:
 * bit 0 the child was created, bit 1 it is in the outer job, bit 2 in the
 * inner job, bit 7 something else went wrong.
 */
static
int
NestedCaseChild(
    _In_ DWORD OuterFlags,
    _In_ DWORD InnerFlags,
    _In_ DWORD CreateFlags)
{
    PROCESS_INFORMATION Child;
    HANDLE hOuter, hInner;
    BOOL Result;
    int Code = 0;

    hOuter = CreateJobWithFlags(OuterFlags, 0);
    hInner = CreateJobWithFlags(InnerFlags, 0);
    if (hOuter == NULL || hInner == NULL)
        return 0x80;

    if (!AssignProcessToJobObject(hOuter, GetCurrentProcess()) ||
        !AssignProcessToJobObject(hInner, GetCurrentProcess()))
        return 0x80;

    if (!CreateSleepChild(CreateFlags, &Child))
        return GetLastError() == ERROR_ACCESS_DENIED ? 0 : 0x80;

    Code |= 1;
    if (IsProcessInJob(Child.hProcess, hOuter, &Result) && Result)
        Code |= 2;
    if (IsProcessInJob(Child.hProcess, hInner, &Result) && Result)
        Code |= 4;

    TerminateProcess(Child.hProcess, 0);
    return Code;
}

static
void
CheckNestedCase(
    _In_ DWORD OuterFlags,
    _In_ DWORD InnerFlags,
    _In_ DWORD CreateFlags,
    _In_ int Expected,
    _In_ PCSTR Name)
{
    WCHAR Self[MAX_PATH];
    WCHAR CmdLine[MAX_PATH + 64];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD Wait, Code = 0xDEADBEEF;

    if (GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self)) == 0)
        return;

    StringCchPrintfW(CmdLine, ARRAYSIZE(CmdLine), L"\"%s\" JobObject nestedcase %lu %lu %lu",
                     Self, OuterFlags, InnerFlags, CreateFlags);
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(Self, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(FALSE, "%s: CreateProcessW failed: %lu\n", Name, GetLastError());
        return;
    }

    Wait = WaitForSingleObject(pi.hProcess, 30000);
    ok(Wait == WAIT_OBJECT_0, "%s: child did not terminate, wait=%lu\n", Name, Wait);
    if (Wait == WAIT_OBJECT_0)
    {
        GetExitCodeProcess(pi.hProcess, &Code);
        ok(Code == (DWORD)Expected, "%s: result 0x%lx, expected 0x%x\n", Name, Code, Expected);
    }
    else
    {
        TerminateProcess(pi.hProcess, 1);
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

static
void
test_NestedBreakaway(void)
{
    /* Without a request the new process leaves every job that allows silent
       breakaway, starting with the innermost, and stays in the first that does not */
    CheckNestedCase(0, 0, 0, 1 | 2 | 4, "inherit");
    CheckNestedCase(0, JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK, 0, 1 | 2, "silent inner");
    CheckNestedCase(JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK, 0, 0, 1 | 2 | 4, "silent outer");
    CheckNestedCase(JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK, JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK, 0, 1, "silent both");

    /* A requested breakaway fails unless the innermost job allows it, and
       then leaves the jobs that allow it, again from the inside */
    CheckNestedCase(0, 0, CREATE_BREAKAWAY_FROM_JOB, 0, "breakaway none");
    CheckNestedCase(JOB_OBJECT_LIMIT_BREAKAWAY_OK, 0, CREATE_BREAKAWAY_FROM_JOB, 0, "breakaway outer only");
    CheckNestedCase(0, JOB_OBJECT_LIMIT_BREAKAWAY_OK, CREATE_BREAKAWAY_FROM_JOB, 1 | 2, "breakaway inner only");
    CheckNestedCase(JOB_OBJECT_LIMIT_BREAKAWAY_OK, JOB_OBJECT_LIMIT_BREAKAWAY_OK, CREATE_BREAKAWAY_FROM_JOB, 1, "breakaway both");
}

/*
 * Two threads assign a process of job X to job Y and a process of job Y to
 * job X, over and over. Both always fail (a job that has processes cannot be
 * nested), but taking the job locks in opposite orders used to deadlock.
 */
typedef struct _CROSS_ASSIGN
{
    HANDLE hProcess;
    HANDLE hTarget;
    DWORD EndTime;
    ULONG Count;
    ULONG Unexpected;
} CROSS_ASSIGN, *PCROSS_ASSIGN;

static
DWORD
WINAPI
CrossAssignThread(LPVOID Param)
{
    PCROSS_ASSIGN Info = Param;

    while ((LONG)(Info->EndTime - GetTickCount()) > 0)
    {
        SetLastError(0);
        if (AssignProcessToJobObject(Info->hTarget, Info->hProcess) ||
            GetLastError() != ERROR_ACCESS_DENIED)
        {
            Info->Unexpected++;
        }
        Info->Count++;
    }
    return 0;
}

static
void
test_CrossAssignStress(void)
{
    PROCESS_INFORMATION P1, P2;
    HANDLE hX, hY, Threads[2];
    CROSS_ASSIGN A, B;
    DWORD Wait;

    hX = CreateJobWithFlags(0, 0);
    hY = CreateJobWithFlags(0, 0);
    ok(CreateSleepChild(0, &P1), "CreateProcess failed with %lu\n", GetLastError());
    ok(CreateSleepChild(0, &P2), "CreateProcess failed with %lu\n", GetLastError());
    ok(AssignProcessToJobObject(hX, P1.hProcess), "assign failed with %lu\n", GetLastError());
    ok(AssignProcessToJobObject(hY, P2.hProcess), "assign failed with %lu\n", GetLastError());

    A.hProcess = P1.hProcess; A.hTarget = hY;
    B.hProcess = P2.hProcess; B.hTarget = hX;
    A.Count = A.Unexpected = B.Count = B.Unexpected = 0;
    A.EndTime = B.EndTime = GetTickCount() + 10000;

    Threads[0] = CreateThread(NULL, 0, CrossAssignThread, &A, 0, NULL);
    Threads[1] = CreateThread(NULL, 0, CrossAssignThread, &B, 0, NULL);
    ok(Threads[0] != NULL && Threads[1] != NULL, "CreateThread failed\n");
    if (Threads[0] != NULL && Threads[1] != NULL)
    {
        Wait = WaitForMultipleObjects(2, Threads, TRUE, 60000);
        ok(Wait == WAIT_OBJECT_0, "cross-assigning threads hung (deadlock), wait=%lu\n", Wait);
        if (Wait == WAIT_OBJECT_0)
        {
            ok(A.Unexpected == 0 && B.Unexpected == 0,
               "unexpected results: %lu of %lu, %lu of %lu\n", A.Unexpected, A.Count, B.Unexpected, B.Count);
            trace("cross assignments: %lu + %lu\n", A.Count, B.Count);
        }
        else
        {
            /* The threads are stuck for good; do not wait for them again */
            return;
        }
    }
    if (Threads[0]) CloseHandle(Threads[0]);
    if (Threads[1]) CloseHandle(Threads[1]);

    CheckAccounting(hX, 1, 1, __LINE__);
    CheckAccounting(hY, 1, 1, __LINE__);

    KillAndClose(&P1);
    KillAndClose(&P2);
    CloseHandle(hX);
    CloseHandle(hY);
}

/* The classes past JobObjectJobSetInformation that a JVM queries at startup (and warns about when they fail):
   JobObjectGroupInformation, JobObjectGroupInformationEx, JobObjectCpuRateControlInformation */
static
void
test_GroupAndCpuRate(void)
{
    typedef struct { ULONG_PTR Mask; USHORT Group; USHORT Reserved[3]; } GROUP_AFF;
    typedef struct { ULONG ControlFlags; ULONG Value; } CPU_RATE;
    const JOBOBJECTINFOCLASS GroupInfo = (JOBOBJECTINFOCLASS)11;
    const JOBOBJECTINFOCLASS GroupInfoEx = (JOBOBJECTINFOCLASS)14;
    const JOBOBJECTINFOCLASS CpuRateInfo = (JOBOBJECTINFOCLASS)15;
    HANDLE hJob;
    USHORT Groups[4];
    GROUP_AFF Aff[2];
    CPU_RATE Rate;
    DWORD Length;
    BOOL Success;

    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (!hJob)
        return;

    /* no group assignment: an empty array */
    Length = 0x55555555;
    memset(Groups, 0x55, sizeof(Groups));
    Success = QueryInformationJobObject(hJob, GroupInfo, Groups, sizeof(Groups), &Length);
    ok(Success, "JobObjectGroupInformation failed with %lu\n", GetLastError());
    ok(Length == 0, "JobObjectGroupInformation returned %lu bytes\n", Length);

    /* one affinity entry: group 0 with its processors */
    Length = 0x55555555;
    memset(Aff, 0x55, sizeof(Aff));
    Success = QueryInformationJobObject(hJob, GroupInfoEx, Aff, sizeof(Aff), &Length);
    ok(Success, "JobObjectGroupInformationEx failed with %lu\n", GetLastError());
    ok(Length == sizeof(GROUP_AFF), "JobObjectGroupInformationEx returned %lu bytes, expected %lu\n",
       Length, (DWORD)sizeof(GROUP_AFF));
    if (Success)
    {
        ok(Aff[0].Mask != 0, "Empty group affinity mask\n");
        ok(Aff[0].Group == 0, "Group %u\n", Aff[0].Group);
    }
    Success = QueryInformationJobObject(hJob, GroupInfoEx, Aff, sizeof(GROUP_AFF), &Length);
    ok(Success, "JobObjectGroupInformationEx (exact size) failed with %lu\n", GetLastError());
    /* the length is a whole number of entries; none at all asks for the size */
    SetLastError(0xdeadbeef);
    Length = 0x55555555;
    Success = QueryInformationJobObject(hJob, GroupInfoEx, Aff, sizeof(ULONG), &Length);
    ok(!Success && GetLastError() == ERROR_INVALID_PARAMETER,
       "JobObjectGroupInformationEx with a short buffer: %d, %lu\n", Success, GetLastError());
    SetLastError(0xdeadbeef);
    Length = 0x55555555;
    Success = QueryInformationJobObject(hJob, GroupInfoEx, Aff, sizeof(GROUP_AFF) + 8, &Length);
    ok(!Success && GetLastError() == ERROR_INVALID_PARAMETER,
       "JobObjectGroupInformationEx with a partial second entry: %d, %lu\n", Success, GetLastError());
    SetLastError(0xdeadbeef);
    Length = 0x55555555;
    Success = QueryInformationJobObject(hJob, GroupInfoEx, NULL, 0, &Length);
    ok(!Success && GetLastError() == ERROR_INSUFFICIENT_BUFFER,
       "JobObjectGroupInformationEx sizing call: %d, %lu\n", Success, GetLastError());
    ok(Length == sizeof(GROUP_AFF), "JobObjectGroupInformationEx sizing call returned %lu bytes\n", Length);
    SetLastError(0xdeadbeef);
    Success = QueryInformationJobObject(hJob, GroupInfo, Groups, 1, &Length);
    ok(!Success && GetLastError() == ERROR_BAD_LENGTH,
       "JobObjectGroupInformation with a one byte buffer: %d, %lu\n", Success, GetLastError());

    /* rate control is off; the buffer must be exactly the structure */
    Length = 0x55555555;
    memset(&Rate, 0x55, sizeof(Rate));
    Success = QueryInformationJobObject(hJob, CpuRateInfo, &Rate, sizeof(Rate), &Length);
    ok(Success, "JobObjectCpuRateControlInformation failed with %lu\n", GetLastError());
    ok(Length == sizeof(Rate), "JobObjectCpuRateControlInformation returned %lu bytes\n", Length);
    ok(Rate.ControlFlags == 0, "Control flags %lx\n", Rate.ControlFlags);
    SetLastError(0xdeadbeef);
    Success = QueryInformationJobObject(hJob, CpuRateInfo, Aff, sizeof(Aff), &Length);
    ok(!Success && GetLastError() == ERROR_BAD_LENGTH,
       "JobObjectCpuRateControlInformation with a long buffer: %d, %lu\n", Success, GetLastError());

    CloseHandle(hJob);
}

/*
 * Memory limits. The rows below drive a child process that commits and returns memory on command, the same
 * way on Windows 10 (build 19045), where the expected values were measured. The child reads one line per
 * command from its standard input and answers with one line.
 */
#define MB_ ((SIZE_T)1024 * 1024)
/* The longest a child may take to answer (all answers take milliseconds, the slowest rows a second). After the first
   child that does not answer no other child is started and the other live children get only a short time, so a hang
   costs 60 s once plus a few seconds for each child that is still alive */
#define MEMCHILD_ANSWER_TIMEOUT 60000
#define MEMCHILD_ANSWER_TIMEOUT_AFTER_HANG 5000
static BOOL g_MemChildHung;

typedef struct _MEMCHILD
{
    HANDLE Process;
    HANDLE Thread;
    HANDLE In;
    HANDLE Out;
} MEMCHILD;

/* The number of regions VirtualQuery finds in the user address space: a view that leaked shows up in it */
static
ULONG
CountRegions(void)
{
    SYSTEM_INFO Si;
    MEMORY_BASIC_INFORMATION Mbi;
    PUCHAR Address;
    ULONG Count = 0;

    GetSystemInfo(&Si);
    for (Address = Si.lpMinimumApplicationAddress;
         Address < (PUCHAR)Si.lpMaximumApplicationAddress;
         Address += Mbi.RegionSize)
    {
        if (!VirtualQuery(Address, &Mbi, sizeof(Mbi)))
            break;
        Count++;
    }
    return Count;
}

static
int
MemChildMain(void)
{
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    PVOID Last = NULL, Resv = NULL;
    SIZE_T LastSize = 0, ResvSize = 0;
    char Line[320], Reply[128];
    DWORD Read, Written, Length;

    for (;;)
    {
        Length = 0;
        do
        {
            if (!ReadFile(hIn, Line + Length, 1, &Read, NULL) || Read == 0)
                return 1;
        } while (Line[Length++] != '\n' && Length < sizeof(Line) - 1);
        Line[Length - 1] = 0;

        Reply[0] = 0;
        if (!strncmp(Line, "alloc ", 6))
        {
            SIZE_T Size = strtoul(Line + 6, NULL, 10) * MB_;
            PVOID Base = VirtualAlloc(NULL, Size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);

            if (Base != NULL)
            {
                Last = Base;
                LastSize = Size;
                strcpy(Reply, "ok\n");
            }
            else
            {
                StringCchPrintfA(Reply, sizeof(Reply), "FAIL %lu\n", GetLastError());
            }
        }
        else if (!strncmp(Line, "decommit ", 9))
        {
            SIZE_T Size = strtoul(Line + 9, NULL, 10) * MB_;

            if (Last != NULL && Size <= LastSize && VirtualFree(Last, Size, MEM_DECOMMIT))
                strcpy(Reply, "ok\n");
            else
                StringCchPrintfA(Reply, sizeof(Reply), "FAIL %lu\n", GetLastError());
        }
        else if (!strncmp(Line, "fill ", 5))
        {
            /* Commit in steps of N MB until a call fails; answer how many worked and the error */
            SIZE_T Size, Cap = 512;
            ULONG Count = 0, Error = 0;
            unsigned long StepMb = 0, CapMb = 512;

            /* "fill STEP [CAP]": CAP is the total in MB at which the loop stops without an error, so that an
               enforcement that no longer works cannot commit all the memory of the guest (default 512 MB) */
            sscanf(Line + 5, "%lu %lu", &StepMb, &CapMb);
            Size = StepMb * MB_;
            Cap = CapMb;
            for (;;)
            {
                PVOID Base = VirtualAlloc(NULL, Size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);

                if (Base == NULL)
                {
                    Error = GetLastError();
                    break;
                }
                Count++;
                if (Count * Size >= Cap * MB_)
                    break;
            }
            StringCchPrintfA(Reply, sizeof(Reply), "n %lu %lu\n", Count, Error);
        }
        else if (!strncmp(Line, "resv ", 5))
        {
            /* Reserve N MB, to be committed by commitloop */
            Resv = VirtualAlloc(NULL, strtoul(Line + 5, NULL, 10) * MB_, MEM_RESERVE, PAGE_READWRITE);
            ResvSize = strtoul(Line + 5, NULL, 10) * MB_;
            if (Resv != NULL)
                strcpy(Reply, "ok\n");
            else
                StringCchPrintfA(Reply, sizeof(Reply), "FAIL %lu\n", GetLastError());
        }
        else if (!strncmp(Line, "commitloop ", 11))
        {
            SIZE_T Step, Done = 0, Cap;
            ULONG Count = 0, Error = 0;
            unsigned long StepMb = 0, CapMb = 512;

            /* "commitloop STEP [CAP]": stops without an error once CAP MB (default 512) are committed */
            sscanf(Line + 11, "%lu %lu", &StepMb, &CapMb);
            Step = StepMb * MB_;
            Cap = CapMb * MB_;
            while (Resv != NULL && Done + Step <= ResvSize && Done < Cap)
            {
                if (VirtualAlloc((PUCHAR)Resv + Done, Step, MEM_COMMIT, PAGE_READWRITE) == NULL)
                {
                    Error = GetLastError();
                    break;
                }
                Done += Step;
                Count++;
            }
            StringCchPrintfA(Reply, sizeof(Reply), "n %lu %lu\n", Count, Error);
        }
        else if (!strncmp(Line, "mapcopy ", 8))
        {
            /* Map a copy-on-write view of a file N times, unmapping each success; answer the successes, the
               refusals, the last error and the handles and regions of the address space before and after */
            char Path[MAX_PATH];
            unsigned long Mb, Rounds, i, Ok = 0, Failed = 0, LastError = 0;
            DWORD HandlesBefore = 0, HandlesAfter = 0;
            ULONG RegionsBefore, RegionsAfter;
            HANDLE hFile, hMap;

            if (sscanf(Line + 8, "%259s %lu %lu", Path, &Mb, &Rounds) != 3)
            {
                strcpy(Reply, "FAIL args\n");
            }
            else
            {
                hFile = CreateFileA(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
                hMap = (hFile == INVALID_HANDLE_VALUE) ? NULL : CreateFileMappingW(hFile, NULL, PAGE_WRITECOPY, 0, 0, NULL);
                if (hMap == NULL)
                {
                    StringCchPrintfA(Reply, sizeof(Reply), "FAIL %lu\n", GetLastError());
                }
                else
                {
                    RegionsBefore = CountRegions();
                    GetProcessHandleCount(GetCurrentProcess(), &HandlesBefore);
                    for (i = 0; i < Rounds; i++)
                    {
                        PVOID View = MapViewOfFile(hMap, FILE_MAP_COPY, 0, 0, 0);

                        if (View != NULL)
                        {
                            Ok++;
                            UnmapViewOfFile(View);
                        }
                        else
                        {
                            Failed++;
                            LastError = GetLastError();
                        }
                    }
                    RegionsAfter = CountRegions();
                    GetProcessHandleCount(GetCurrentProcess(), &HandlesAfter);
                    StringCchPrintfA(Reply, sizeof(Reply), "n %lu %lu %lu %lu %lu %lu %lu\n", Ok, Failed, LastError,
                                     HandlesBefore, HandlesAfter, RegionsBefore, RegionsAfter);
                }
            }
        }
        else if (!strcmp(Line, "exit"))
        {
            return 0;
        }
        else
        {
            strcpy(Reply, "unknown\n");
        }

        if (!WriteFile(hOut, Reply, (DWORD)strlen(Reply), &Written, NULL))
            return 2;
    }
}

static
BOOL
MemChildCreate(
    _Out_ MEMCHILD *Child,
    _In_opt_ HANDLE hJob)
{
    WCHAR Self[MAX_PATH];
    WCHAR CmdLine[MAX_PATH + 32];
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    HANDLE InRead, InWrite, OutRead, OutWrite;
    DWORD Length;

    ZeroMemory(Child, sizeof(*Child));
    if (g_MemChildHung)
        return FALSE;
    Length = GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    if (Length == 0 || Length >= ARRAYSIZE(Self))
        return FALSE;
    if (!CreatePipe(&InRead, &InWrite, &Sa, 0))
        return FALSE;
    if (!CreatePipe(&OutRead, &OutWrite, &Sa, 0))
        return FALSE;
    SetHandleInformation(InWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(OutRead, HANDLE_FLAG_INHERIT, 0);

    StringCchPrintfW(CmdLine, ARRAYSIZE(CmdLine), L"\"%s\" JobObject memchild", Self);
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = InRead;
    si.hStdOutput = OutWrite;
    si.hStdError = OutWrite;
    if (!CreateProcessW(Self, CmdLine, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &si, &pi))
        return FALSE;
    CloseHandle(InRead);
    CloseHandle(OutWrite);

    Child->Process = pi.hProcess;
    Child->Thread = pi.hThread;
    Child->In = InWrite;
    Child->Out = OutRead;
    if (hJob != NULL && !AssignProcessToJobObject(hJob, Child->Process))
    {
        ok(FALSE, "AssignProcessToJobObject failed with %lu\n", GetLastError());
        return FALSE;
    }

    ResumeThread(Child->Thread);
    return TRUE;
}

static
BOOL
MemChildCmd(
    _In_ MEMCHILD *Child,
    _In_ const char *Cmd,
    _Out_ char *Reply,
    _In_ DWORD Size)
{
    char Buffer[128];
    DWORD Done, Length = 0, Avail, Start;

    Reply[0] = 0;
    StringCchPrintfA(Buffer, sizeof(Buffer), "%s\n", Cmd);
    if (!WriteFile(Child->In, Buffer, (DWORD)strlen(Buffer), &Done, NULL))
        return FALSE;
    Start = GetTickCount();
    do
    {
        /* Wait for the answer in bounded time: a child that hangs must not hang the suite */
        for (;;)
        {
            Avail = 0;
            if (!PeekNamedPipe(Child->Out, NULL, 0, NULL, &Avail, NULL))
                return FALSE;
            if (Avail != 0)
                break;
            if (WaitForSingleObject(Child->Process, 10) == WAIT_OBJECT_0)
            {
                /* It ended: only what is still in the pipe can be read */
                if (!PeekNamedPipe(Child->Out, NULL, 0, NULL, &Avail, NULL) || Avail == 0)
                    return FALSE;
                break;
            }
            if (GetTickCount() - Start > (g_MemChildHung ? MEMCHILD_ANSWER_TIMEOUT_AFTER_HANG : MEMCHILD_ANSWER_TIMEOUT))
            {
                ok(FALSE, "the child did not answer %s in time, terminated\n", Cmd);
                TerminateProcess(Child->Process, 1);
                g_MemChildHung = TRUE;
                return FALSE;
            }
        }
        if (!ReadFile(Child->Out, Reply + Length, 1, &Done, NULL) || Done == 0)
            return FALSE;
    } while (Reply[Length++] != '\n' && Length < Size - 1);
    Reply[Length] = 0;
    return TRUE;
}

static
void
MemChildEnd(
    _Inout_ MEMCHILD *Child)
{
    if (Child->Process == NULL)
        return;
    TerminateProcess(Child->Process, 0);
    WaitForSingleObject(Child->Process, 10000);
    CloseHandle(Child->Thread);
    CloseHandle(Child->Process);
    CloseHandle(Child->In);
    CloseHandle(Child->Out);
    Child->Process = NULL;
}

static
void
MemChildOk(
    _In_ MEMCHILD *Child,
    _In_ const char *Cmd,
    _In_ ULONG Line)
{
    char Reply[128];

    ok(MemChildCmd(Child, Cmd, Reply, sizeof(Reply)), "line %lu: no answer to %s\n", Line, Cmd);
    ok(!strncmp(Reply, "ok", 2), "line %lu: %s answered %s", Line, Cmd, Reply);
}

static
void
GetMemoryPeaks(
    _In_ HANDLE hJob,
    _Out_ SIZE_T *PeakProcess,
    _Out_ SIZE_T *PeakJob,
    _In_ ULONG Line)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Eli;

    ZeroMemory(&Eli, sizeof(Eli));
    ok(QueryInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Eli, sizeof(Eli), NULL),
       "line %lu: QueryInformationJobObject failed with %lu\n", Line, GetLastError());
    *PeakProcess = Eli.PeakProcessMemoryUsed;
    *PeakJob = Eli.PeakJobMemoryUsed;
}

/* The peaks of a process of a job, in MB, with the slack an empty process of this system carries (10 MB on i386) */
#define CHECK_PEAKS(hJob, Min, Max)                                                         \
    do {                                                                                    \
        SIZE_T PeakProcess_, PeakJob_;                                                      \
        GetMemoryPeaks(hJob, &PeakProcess_, &PeakJob_, __LINE__);                           \
        ok(PeakProcess_ >= (Min) * MB_ && PeakProcess_ < ((Min) + (Max)) * MB_,             \
           "line %d: PeakProcessMemoryUsed %Iu KB\n", __LINE__, PeakProcess_ / 1024);       \
        ok(PeakJob_ >= (Min) * MB_ && PeakJob_ < ((Min) + (Max)) * MB_,                     \
           "line %d: PeakJobMemoryUsed %Iu KB\n", __LINE__, PeakJob_ / 1024);               \
    } while (0)

/*
 * The commit of a process is counted in its job whether or not a limit is set, and what it returns is
 * taken out again. Measured on Windows 10 (build 19045): the peaks follow the process, including what it
 * committed before it joined the job, and the jobs of a chain all have them.
 */
static
void
test_JobMemoryCounters(void)
{
    MEMCHILD Child, Second;
    HANDLE hJob, hOuter, hInner;
    char Reply[128];
    int i;

    /* Commit in the job, return a part and commit again: the peak does not add up */
    hJob = CreateJobObjectW(NULL, NULL);
    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return;
    if (!MemChildCreate(&Child, hJob))
    {
        skip("Cannot start the child, error %lu\n", GetLastError());
        CloseHandle(hJob);
        return;
    }
    MemChildOk(&Child, "alloc 100", __LINE__);
    CHECK_PEAKS(hJob, 100, 16);
    MemChildOk(&Child, "decommit 60", __LINE__);
    MemChildOk(&Child, "alloc 30", __LINE__);
    CHECK_PEAKS(hJob, 100, 16);
    MemChildEnd(&Child);
    CloseHandle(hJob);

    /* Memory committed before the process joins the job counts at once */
    hJob = CreateJobObjectW(NULL, NULL);
    if (hJob != NULL && MemChildCreate(&Second, NULL))
    {
        MemChildOk(&Second, "alloc 50", __LINE__);
        ok(AssignProcessToJobObject(hJob, Second.Process), "AssignProcessToJobObject failed with %lu\n", GetLastError());
        CHECK_PEAKS(hJob, 50, 16);
        MemChildEnd(&Second);
    }
    if (hJob != NULL)
        CloseHandle(hJob);

    /* A process of nested jobs is counted in both */
    hOuter = CreateJobObjectW(NULL, NULL);
    hInner = CreateJobObjectW(NULL, NULL);
    if (hOuter != NULL && hInner != NULL && MemChildCreate(&Child, hOuter))
    {
        ok(AssignProcessToJobObject(hInner, Child.Process), "nested assign failed with %lu\n", GetLastError());
        MemChildOk(&Child, "alloc 40", __LINE__);
        CHECK_PEAKS(hOuter, 40, 16);
        CHECK_PEAKS(hInner, 40, 16);
        MemChildEnd(&Child);
    }
    if (hOuter != NULL)
        CloseHandle(hOuter);
    if (hInner != NULL)
        CloseHandle(hInner);

    /* Balance: a process that commits and ends inside a job returns all of it. A checked kernel asserts when
       a job is deleted with a count left (PspDeleteJob). */
    for (i = 0; i < 100; i++)
    {
        hJob = CreateJobObjectW(NULL, NULL);
        if (hJob == NULL || !MemChildCreate(&Child, hJob))
        {
            ok(FALSE, "round %d: cannot create the job or the child, error %lu\n", i, GetLastError());
            if (hJob != NULL)
                CloseHandle(hJob);
            break;
        }
        ok(MemChildCmd(&Child, "alloc 8", Reply, sizeof(Reply)) && !strncmp(Reply, "ok", 2),
           "round %d: alloc answered %s", i, Reply);
        MemChildEnd(&Child);
        CloseHandle(hJob);
    }
}

/* The answer of a command that reports "n <count> <error>" */
static
BOOL
MemChildCount(
    _In_ MEMCHILD *Child,
    _In_ const char *Cmd,
    _Out_ ULONG *Count,
    _Out_ ULONG *Error,
    _In_ ULONG Line)
{
    char Reply[128];

    *Count = 0;
    *Error = 0xdeadbeef;
    if (!MemChildCmd(Child, Cmd, Reply, sizeof(Reply)) || sscanf(Reply, "n %lu %lu", Count, Error) != 2)
    {
        ok(FALSE, "line %lu: %s answered %s", Line, Cmd, Reply);
        return FALSE;
    }
    return TRUE;
}

static
HANDLE
CreateJobWithLimit(
    _In_ ULONG Flags,
    _In_ SIZE_T ProcessLimit,
    _In_ SIZE_T JobLimit)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Eli;
    HANDLE hJob = CreateJobObjectW(NULL, NULL);

    ok(hJob != NULL, "CreateJobObject failed with %lu\n", GetLastError());
    if (hJob == NULL)
        return NULL;
    ZeroMemory(&Eli, sizeof(Eli));
    Eli.BasicLimitInformation.LimitFlags = Flags;
    Eli.ProcessMemoryLimit = ProcessLimit;
    Eli.JobMemoryLimit = JobLimit;
    ok(SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Eli, sizeof(Eli)),
       "SetInformationJobObject failed with %lu\n", GetLastError());
    return hJob;
}

/*
 * JOB_OBJECT_LIMIT_PROCESS_MEMORY. Windows 10 (build 19045) fails a commit that takes the process above its
 * limit with ERROR_COMMITMENT_LIMIT (1455, STATUS_COMMITMENT_LIMIT), counts what the process committed before it
 * joined, and lets the next commit succeed after memory was returned. The refused charge is not in the process peak.
 */
static
void
test_JobProcessMemoryLimit(void)
{
    MEMCHILD Child;
    HANDLE hJob;
    ULONG Count, Error;
    char Reply[128], Cmd[320], Path[MAX_PATH], Temp[MAX_PATH];
    HANDLE hFile;
    SIZE_T PeakProcess, PeakJob;

    /* R1: 64 MB steps against 256 MB; the process has a little more than nothing already */
    hJob = CreateJobWithLimit(JOB_OBJECT_LIMIT_PROCESS_MEMORY, 256 * MB_, 0);
    if (hJob != NULL && MemChildCreate(&Child, hJob))
    {
        if (MemChildCount(&Child, "fill 64 320", &Count, &Error, __LINE__))
        {
            ok(Count >= 2 && Count <= 3, "%lu steps of 64 MB succeeded\n", Count);
            ok(Error == ERROR_COMMITMENT_LIMIT, "error %lu\n", Error);
        }
        GetMemoryPeaks(hJob, &PeakProcess, &PeakJob, __LINE__);
        ok(PeakProcess <= 256 * MB_, "PeakProcessMemoryUsed %Iu KB\n", PeakProcess / 1024);
        MemChildEnd(&Child);
    }
    if (hJob != NULL)
        CloseHandle(hJob);

    /* R1b: the same for a reservation committed in 1 MB steps */
    hJob = CreateJobWithLimit(JOB_OBJECT_LIMIT_PROCESS_MEMORY, 256 * MB_, 0);
    if (hJob != NULL && MemChildCreate(&Child, hJob))
    {
        MemChildOk(&Child, "resv 1024", __LINE__);
        if (MemChildCount(&Child, "commitloop 1 320", &Count, &Error, __LINE__))
        {
            ok(Count >= 200 && Count <= 255, "%lu steps of 1 MB succeeded\n", Count);
            ok(Error == ERROR_COMMITMENT_LIMIT, "error %lu\n", Error);
        }
        MemChildEnd(&Child);
    }
    if (hJob != NULL)
        CloseHandle(hJob);

    /* R3: a limit set after the process committed 200 MB applies to the next commit, 128 MB is below what it has */
    hJob = CreateJobObjectW(NULL, NULL);
    if (hJob != NULL && MemChildCreate(&Child, hJob))
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION Eli;

        MemChildOk(&Child, "alloc 200", __LINE__);
        ZeroMemory(&Eli, sizeof(Eli));
        Eli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        Eli.ProcessMemoryLimit = 128 * MB_;
        ok(SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Eli, sizeof(Eli)),
           "lowering the limit under the usage failed with %lu\n", GetLastError());
        ok(MemChildCmd(&Child, "alloc 1", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
           "alloc 1 over the limit answered %s", Reply);

        /* R4: what is returned can be committed again */
        MemChildOk(&Child, "decommit 100", __LINE__);
        MemChildOk(&Child, "alloc 1", __LINE__);
        MemChildEnd(&Child);
    }
    if (hJob != NULL)
        CloseHandle(hJob);

    /* Refused views: a copy-on-write view of a file is charged in full when it is mapped. At the limit 1000 maps
       are refused and leave no handle and no region behind (R1d) */
    GetTempPathA(sizeof(Temp), Temp);
    GetTempFileNameA(Temp, "jm", 0, Path);
    hFile = CreateFileA(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "cannot create %s: %lu\n", Path, GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
    {
        LARGE_INTEGER Size;
        ULONG Ok, Failed, LastError, HandlesBefore, HandlesAfter, RegionsBefore, RegionsAfter;

        Size.QuadPart = 100 * MB_;
        ok(SetFilePointerEx(hFile, Size, NULL, FILE_BEGIN) && SetEndOfFile(hFile),
           "cannot extend %s: %lu\n", Path, GetLastError());
        CloseHandle(hFile);

        hJob = CreateJobWithLimit(JOB_OBJECT_LIMIT_PROCESS_MEMORY, 256 * MB_, 0);
        if (hJob != NULL && MemChildCreate(&Child, hJob))
        {
            /* 192 MB and a little: another 100 MB is over the limit */
            MemChildCount(&Child, "fill 64 320", &Count, &Error, __LINE__);
            StringCchPrintfA(Cmd, sizeof(Cmd), "mapcopy %s 100 1000", Path);
            if (MemChildCmd(&Child, Cmd, Reply, sizeof(Reply)) &&
                sscanf(Reply, "n %lu %lu %lu %lu %lu %lu %lu", &Ok, &Failed, &LastError, &HandlesBefore,
                       &HandlesAfter, &RegionsBefore, &RegionsAfter) == 7)
            {
                ok(Ok == 0 && Failed == 1000, "%lu maps worked, %lu were refused\n", Ok, Failed);
                ok(LastError == ERROR_COMMITMENT_LIMIT, "error %lu\n", LastError);
                ok(HandlesBefore == HandlesAfter, "handles %lu -> %lu\n", HandlesBefore, HandlesAfter);
                ok(RegionsBefore == RegionsAfter, "regions %lu -> %lu\n", RegionsBefore, RegionsAfter);
            }
            else
            {
                ok(FALSE, "mapcopy answered %s", Reply);
            }
            MemChildEnd(&Child);
        }
        if (hJob != NULL)
            CloseHandle(hJob);
        DeleteFileA(Path);
    }

    /* A process in no job is not limited by any of this */
    if (MemChildCreate(&Child, NULL))
    {
        MemChildOk(&Child, "alloc 300", __LINE__);
        MemChildEnd(&Child);
    }
}

/*
 * JOB_OBJECT_LIMIT_JOB_MEMORY and nested jobs. Windows 10 (build 19045): the commit that takes the sum of the
 * processes of a job above the limit fails with ERROR_COMMITMENT_LIMIT; a job limit above a nested job counts the
 * processes of the nested job too; joining a job over its limit succeeds and the next commit fails; the peak of
 * a job holds the commit it refused, the peak of its processes does not.
 */
static
void
test_JobMemoryLimit(void)
{
    MEMCHILD First, Second;
    HANDLE hJob, hOuter, hInner;
    char Reply[128];
    SIZE_T PeakProcess, PeakJob, PeakProcess2, PeakJob2;

    /* R5: 256 MB for the job, 160 MB in the first process: a commit of 160 MB in the second, a small one, fails */
    hJob = CreateJobWithLimit(JOB_OBJECT_LIMIT_JOB_MEMORY, 0, 256 * MB_);
    if (hJob != NULL && MemChildCreate(&First, hJob))
    {
        if (MemChildCreate(&Second, hJob))
        {
            SIZE_T PeakProcessBefore, PeakJobBefore;

            MemChildOk(&First, "alloc 160", __LINE__);
            MemChildOk(&Second, "alloc 1", __LINE__);
            GetMemoryPeaks(hJob, &PeakProcessBefore, &PeakJobBefore, __LINE__);
            ok(MemChildCmd(&Second, "alloc 160", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
               "the second commit answered %s", Reply);

            /* The refused commit is in both peaks: the job's, and the process peak the job reports (the second
               process would have had 1 MB and the 160 MB more, a little over the first). The same refusal again,
               and a smaller one, change nothing; a larger one raises them (Windows 10, build 19045) */
            GetMemoryPeaks(hJob, &PeakProcess, &PeakJob, __LINE__);
            ok(PeakProcess > PeakProcessBefore && PeakProcess < PeakProcessBefore + 16 * MB_,
               "PeakProcessMemoryUsed %Iu KB, was %Iu KB\n", PeakProcess / 1024, PeakProcessBefore / 1024);
            ok(PeakJob >= PeakJobBefore + 159 * MB_ && PeakJob < PeakJobBefore + 161 * MB_,
               "PeakJobMemoryUsed %Iu KB, was %Iu KB\n", PeakJob / 1024, PeakJobBefore / 1024);
            ok(MemChildCmd(&Second, "alloc 160", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
               "the same commit again answered %s", Reply);
            GetMemoryPeaks(hJob, &PeakProcess2, &PeakJob2, __LINE__);
            ok(PeakProcess2 == PeakProcess && PeakJob2 == PeakJob, "peaks moved by the same refusal again\n");
            ok(MemChildCmd(&Second, "alloc 200", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
               "a larger commit answered %s", Reply);
            GetMemoryPeaks(hJob, &PeakProcess2, &PeakJob2, __LINE__);
            ok(PeakProcess2 >= PeakProcess + 39 * MB_ && PeakJob2 >= PeakJob + 39 * MB_,
               "peaks %Iu, %Iu KB after the larger refusal, were %Iu, %Iu KB\n",
               PeakProcess2 / 1024, PeakJob2 / 1024, PeakProcess / 1024, PeakJob / 1024);
            PeakProcess = PeakProcess2;
            PeakJob = PeakJob2;
            ok(MemChildCmd(&Second, "alloc 100", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
               "a smaller commit answered %s", Reply);
            GetMemoryPeaks(hJob, &PeakProcess2, &PeakJob2, __LINE__);
            ok(PeakProcess2 == PeakProcess && PeakJob2 == PeakJob, "peaks moved by a smaller refusal\n");

            /* what the first process gives back, the second can take */
            MemChildOk(&First, "decommit 160", __LINE__);
            MemChildOk(&Second, "alloc 160", __LINE__);
            MemChildEnd(&Second);
        }
        MemChildEnd(&First);
    }
    if (hJob != NULL)
        CloseHandle(hJob);

    /* Balance in a build without the assertion: processes that end return what they committed. 20 processes of
       200 MB one after the other in a job limited to 256 MB; a count left behind would refuse the second one */
    hJob = CreateJobWithLimit(JOB_OBJECT_LIMIT_JOB_MEMORY, 0, 256 * MB_);
    if (hJob != NULL)
    {
        int Round;

        for (Round = 0; Round < 20; Round++)
        {
            if (!MemChildCreate(&First, hJob))
            {
                ok(FALSE, "round %d: cannot create the child, error %lu\n", Round, GetLastError());
                break;
            }
            ok(MemChildCmd(&First, "alloc 200", Reply, sizeof(Reply)) && !strncmp(Reply, "ok", 2),
               "round %d: 200 MB in a job whose earlier processes ended answered %s", Round, Reply);
            MemChildEnd(&First);
        }
        CloseHandle(hJob);
    }

    /* R6: 400 MB for the outer job, 256 MB per process in the job nested in it; two processes of the inner job with
       200 MB each: the second fails against the outer job, and the inner job's own limit is never the one hit */
    hOuter = CreateJobWithLimit(JOB_OBJECT_LIMIT_JOB_MEMORY, 0, 400 * MB_);
    hInner = CreateJobWithLimit(JOB_OBJECT_LIMIT_PROCESS_MEMORY, 256 * MB_, 0);
    if (hOuter != NULL && hInner != NULL && MemChildCreate(&First, hOuter))
    {
        ok(AssignProcessToJobObject(hInner, First.Process), "nested assign failed with %lu\n", GetLastError());
        if (MemChildCreate(&Second, hOuter))
        {
            ok(AssignProcessToJobObject(hInner, Second.Process), "nested assign failed with %lu\n", GetLastError());
            MemChildOk(&First, "alloc 200", __LINE__);
            ok(MemChildCmd(&Second, "alloc 200", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
               "the second commit answered %s", Reply);

            /* the process limit of the inner job applies to each process alone */
            ok(MemChildCmd(&First, "alloc 100", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
               "a commit past the process limit of the inner job answered %s", Reply);
            GetMemoryPeaks(hInner, &PeakProcess, &PeakJob, __LINE__);
            ok(PeakProcess < 256 * MB_, "inner PeakProcessMemoryUsed %Iu KB\n", PeakProcess / 1024);
            ok(PeakJob >= 400 * MB_, "inner PeakJobMemoryUsed %Iu KB\n", PeakJob / 1024);
            MemChildEnd(&Second);
        }
        MemChildEnd(&First);
    }
    if (hOuter != NULL)
        CloseHandle(hOuter);
    if (hInner != NULL)
        CloseHandle(hInner);

    /* R7: a process with 200 MB joins a job limited to 128 MB: joining works, the next commit fails; it
       is the same for the process limit */
    hJob = CreateJobWithLimit(JOB_OBJECT_LIMIT_JOB_MEMORY, 0, 128 * MB_);
    if (hJob != NULL && MemChildCreate(&First, NULL))
    {
        MemChildOk(&First, "alloc 200", __LINE__);
        ok(AssignProcessToJobObject(hJob, First.Process), "assign over the job limit failed with %lu\n", GetLastError());
        GetMemoryPeaks(hJob, &PeakProcess, &PeakJob, __LINE__);
        ok(MemChildCmd(&First, "alloc 1", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
           "alloc 1 in a job over its limit answered %s", Reply);
        GetMemoryPeaks(hJob, &PeakProcess2, &PeakJob2, __LINE__);
        ok(PeakProcess2 == PeakProcess + MB_ && PeakJob2 == PeakJob + MB_,
           "peaks %Iu, %Iu KB after a refusal by the job limit, were %Iu, %Iu KB\n",
           PeakProcess2 / 1024, PeakJob2 / 1024, PeakProcess / 1024, PeakJob / 1024);
        MemChildEnd(&First);
    }
    if (hJob != NULL)
        CloseHandle(hJob);

    hJob = CreateJobWithLimit(JOB_OBJECT_LIMIT_PROCESS_MEMORY, 128 * MB_, 0);
    if (hJob != NULL && MemChildCreate(&First, NULL))
    {
        MemChildOk(&First, "alloc 200", __LINE__);
        ok(AssignProcessToJobObject(hJob, First.Process), "assign over the process limit failed with %lu\n", GetLastError());
        GetMemoryPeaks(hJob, &PeakProcess, &PeakJob, __LINE__);
        ok(MemChildCmd(&First, "alloc 1", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
           "alloc 1 over the process limit answered %s", Reply);
        GetMemoryPeaks(hJob, &PeakProcess2, &PeakJob2, __LINE__);
        ok(PeakProcess2 == PeakProcess && PeakJob2 == PeakJob,
           "peaks %Iu, %Iu KB after a refusal by the process limit, were %Iu, %Iu KB\n",
           PeakProcess2 / 1024, PeakJob2 / 1024, PeakProcess / 1024, PeakJob / 1024);
        MemChildEnd(&First);
    }
    if (hJob != NULL)
        CloseHandle(hJob);
}

/* One packet of a job completion port: the message, the completion key, the process id */
static
BOOL
GetJobPacket(
    _In_ HANDLE hPort,
    _In_ DWORD Wait,
    _Out_ DWORD *Message,
    _Out_ ULONG_PTR *Key,
    _Out_ ULONG_PTR *Pid)
{
    LPOVERLAPPED Overlapped = NULL;

    *Message = 0;
    *Key = 0;
    if (!GetQueuedCompletionStatus(hPort, Message, Key, &Overlapped, Wait))
        return FALSE;
    *Pid = (ULONG_PTR)Overlapped;
    return TRUE;
}

static
HANDLE
AssociatePort(
    _In_ HANDLE hJob,
    _In_ ULONG_PTR Key)
{
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT Assoc;
    HANDLE hPort = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);

    ok(hPort != NULL, "CreateIoCompletionPort failed with %lu\n", GetLastError());
    if (hPort == NULL)
        return NULL;
    Assoc.CompletionKey = (PVOID)Key;
    Assoc.CompletionPort = hPort;
    ok(SetInformationJobObject(hJob, JobObjectAssociateCompletionPortInformation, &Assoc, sizeof(Assoc)),
       "associating the completion port failed with %lu\n", GetLastError());
    return hPort;
}

#define EXPECT_PACKET(hPort, Msg, Pid_)                                                         \
    do {                                                                                        \
        DWORD Message_;                                                                         \
        ULONG_PTR Key_, Pid2_;                                                                  \
        BOOL Got_ = GetJobPacket(hPort, 2000, &Message_, &Key_, &Pid2_);                        \
        ok(Got_ && Message_ == (Msg) && Key_ == 0xA0 && Pid2_ == (Pid_),                        \
           "line %d: packet %lu, key %Ix, pid %Iu (got %d), wanted %lu for %lu\n", __LINE__,   \
           Message_, Key_, Pid2_, Got_, (DWORD)(Msg), (DWORD)(Pid_));                           \
    } while (0)

#define EXPECT_NO_PACKET(hPort)                                                                 \
    do {                                                                                        \
        DWORD Message_;                                                                         \
        ULONG_PTR Key_, Pid2_;                                                                  \
        BOOL Got_ = GetJobPacket(hPort, 0, &Message_, &Key_, &Pid2_);                           \
        ok(!Got_, "line %d: unexpected packet %lu for %Iu\n", __LINE__, Message_, Pid2_);       \
    } while (0)

/*
 * The completion port of a job is told once per process about a refused commit: message 9 with the process id
 * when the process limit refuses it, message 10 when the job limit does, and message 10 at the join of a process
 * that is over the job limit; the failing calls after the first post nothing. Measured on Windows 10 (build
 * 19045): the same packets, the key of the job and the process id as the completion value.
 */
static
void
test_JobMemoryMessages(void)
{
    MEMCHILD First, Second;
    HANDLE hJob, hPort;
    ULONG Count, Error;
    char Reply[128];

    /* Process limit: NEW_PROCESS, then one packet 9; more failing calls post nothing */
    hJob = CreateJobWithLimit(JOB_OBJECT_LIMIT_PROCESS_MEMORY, 256 * MB_, 0);
    hPort = (hJob != NULL) ? AssociatePort(hJob, 0xA0) : NULL;
    if (hPort != NULL && MemChildCreate(&First, hJob))
    {
        DWORD Pid = GetProcessId(First.Process);

        EXPECT_PACKET(hPort, JOB_OBJECT_MSG_NEW_PROCESS, Pid);
        EXPECT_NO_PACKET(hPort);
        if (MemChildCount(&First, "fill 64 320", &Count, &Error, __LINE__))
            ok(Error == ERROR_COMMITMENT_LIMIT, "error %lu\n", Error);
        EXPECT_PACKET(hPort, JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT, Pid);
        ok(MemChildCmd(&First, "alloc 64", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
           "a second refused commit answered %s", Reply);
        EXPECT_NO_PACKET(hPort);
        MemChildOk(&First, "alloc 1", __LINE__);
        EXPECT_NO_PACKET(hPort);
        MemChildEnd(&First);
    }
    if (hPort != NULL)
        CloseHandle(hPort);
    if (hJob != NULL)
        CloseHandle(hJob);

    /* Job limit: the packet 10 is for the process that was refused */
    hJob = CreateJobWithLimit(JOB_OBJECT_LIMIT_JOB_MEMORY, 0, 256 * MB_);
    hPort = (hJob != NULL) ? AssociatePort(hJob, 0xA0) : NULL;
    if (hPort != NULL && MemChildCreate(&First, hJob))
    {
        if (MemChildCreate(&Second, hJob))
        {
            DWORD Pid1 = GetProcessId(First.Process), Pid2 = GetProcessId(Second.Process);

            EXPECT_PACKET(hPort, JOB_OBJECT_MSG_NEW_PROCESS, Pid1);
            EXPECT_PACKET(hPort, JOB_OBJECT_MSG_NEW_PROCESS, Pid2);
            MemChildOk(&First, "alloc 160", __LINE__);
            EXPECT_NO_PACKET(hPort);
            ok(MemChildCmd(&Second, "alloc 160", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
               "the second commit answered %s", Reply);
            EXPECT_PACKET(hPort, JOB_OBJECT_MSG_JOB_MEMORY_LIMIT, Pid2);
            ok(MemChildCmd(&Second, "alloc 160", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
               "the second commit answered %s", Reply);
            EXPECT_NO_PACKET(hPort);
            MemChildEnd(&Second);
        }
        MemChildEnd(&First);
    }
    if (hPort != NULL)
        CloseHandle(hPort);
    if (hJob != NULL)
        CloseHandle(hJob);

    /* Joining over the job limit: NEW_PROCESS and the packet 10 at once, and nothing for the refusal after it */
    hJob = CreateJobWithLimit(JOB_OBJECT_LIMIT_JOB_MEMORY, 0, 128 * MB_);
    hPort = (hJob != NULL) ? AssociatePort(hJob, 0xA0) : NULL;
    if (hPort != NULL && MemChildCreate(&First, NULL))
    {
        DWORD Pid = GetProcessId(First.Process);

        MemChildOk(&First, "alloc 200", __LINE__);
        ok(AssignProcessToJobObject(hJob, First.Process), "assign failed with %lu\n", GetLastError());
        EXPECT_PACKET(hPort, JOB_OBJECT_MSG_NEW_PROCESS, Pid);
        EXPECT_PACKET(hPort, JOB_OBJECT_MSG_JOB_MEMORY_LIMIT, Pid);
        ok(MemChildCmd(&First, "alloc 1", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
           "alloc 1 in a job over its limit answered %s", Reply);
        EXPECT_NO_PACKET(hPort);
        MemChildEnd(&First);
    }
    if (hPort != NULL)
        CloseHandle(hPort);
    if (hJob != NULL)
        CloseHandle(hJob);

    /* Joining over the process limit posts nothing; the first refused commit does */
    hJob = CreateJobWithLimit(JOB_OBJECT_LIMIT_PROCESS_MEMORY, 128 * MB_, 0);
    hPort = (hJob != NULL) ? AssociatePort(hJob, 0xA0) : NULL;
    if (hPort != NULL && MemChildCreate(&First, NULL))
    {
        DWORD Pid = GetProcessId(First.Process);

        MemChildOk(&First, "alloc 200", __LINE__);
        ok(AssignProcessToJobObject(hJob, First.Process), "assign failed with %lu\n", GetLastError());
        EXPECT_PACKET(hPort, JOB_OBJECT_MSG_NEW_PROCESS, Pid);
        EXPECT_NO_PACKET(hPort);
        ok(MemChildCmd(&First, "alloc 1", Reply, sizeof(Reply)) && !strcmp(Reply, "FAIL 1455\n"),
           "alloc 1 over the process limit answered %s", Reply);
        EXPECT_PACKET(hPort, JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT, Pid);
        MemChildEnd(&First);
    }
    if (hPort != NULL)
        CloseHandle(hPort);
    if (hJob != NULL)
        CloseHandle(hJob);

    /* A job without a completion port: the refusal is the same and nothing else happens */
    hJob = CreateJobWithLimit(JOB_OBJECT_LIMIT_PROCESS_MEMORY, 128 * MB_, 0);
    if (hJob != NULL && MemChildCreate(&First, hJob))
    {
        if (MemChildCount(&First, "fill 64 192", &Count, &Error, __LINE__))
            ok(Error == ERROR_COMMITMENT_LIMIT, "error %lu\n", Error);
        MemChildEnd(&First);
    }
    if (hJob != NULL)
        CloseHandle(hJob);
}

START_TEST(JobObject)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    /* Child mode for test_KillOnClose: self-assign to a KILL_ON_JOB_CLOSE job
       and close the last handle. */
    if (argc >= 3 && !strcmp(argv[2], "killchild"))
    {
        ExitProcess(KillOnCloseChild());
    }

    /* Child mode for test_ImageDeleteAfterActiveZero: end at once */
    if (argc >= 3 && !strcmp(argv[2], "exitchild"))
    {
        ExitProcess(0);
    }

    /* Child mode for the memory rows: commits and returns memory on command */
    if (argc >= 3 && !strcmp(argv[2], "memchild"))
    {
        ExitProcess(MemChildMain());
    }

    /* Child mode for test_NestedAssignment and others: just stay around */
    if (argc >= 3 && !strcmp(argv[2], "sleepchild"))
    {
        Sleep(60000);
        ExitProcess(0);
    }

    /* Child mode for test_NestedBreakaway */
    if (argc >= 6 && !strcmp(argv[2], "nestedcase"))
    {
        ExitProcess(NestedCaseChild(strtoul(argv[3], NULL, 10),
                                    strtoul(argv[4], NULL, 10),
                                    strtoul(argv[5], NULL, 10)));
    }

    test_LimitQuery();
    test_LimitQueryLarge();
    test_CompletionPort();
    test_ImageDeleteAfterActiveZero();
    test_RoundTrip();
    test_InvalidParameters();
    test_Access();
    test_SandboxPolicies();
    test_KillOnClose();
    test_NestedAssignment();
    test_NestedUILimits();
    test_NestedUILimitsLater();
    test_NestedUILimitsCleared();
    test_NestedUILimitsDeep();
    test_NestedUILimitsRace();
    test_NestedKillOnClose();
    test_NestedBreakaway();
    test_CrossAssignStress();
    test_GroupAndCpuRate();
    test_JobMemoryCounters();
    test_JobProcessMemoryLimit();
    test_JobMemoryLimit();
    test_JobMemoryMessages();
}
