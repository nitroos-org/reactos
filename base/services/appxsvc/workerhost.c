/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Starts the sandboxed package worker and reads its records
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The worker gets a restricted, low-integrity token, a job that allows one process and a memory limit, and exactly two
 * inherited handles: a read handle of the package and the write end of a pipe. It has no window station and no
 * privilege; a package that takes it over gets no more than that.
 */

#include <windows.h>
#include <wincrypt.h>
#include <winerror.h>
#include <aclapi.h>
#include <stdio.h>
#include "appxpkg.h"
#include "appxhost.h"

#ifndef EXTENDED_STARTUPINFO_PRESENT
#define EXTENDED_STARTUPINFO_PRESENT 0x00080000
#endif
#ifndef PROC_THREAD_ATTRIBUTE_HANDLE_LIST
#define PROC_THREAD_ATTRIBUTE_HANDLE_LIST 0x00020002
#endif

typedef BOOL (WINAPI *INITIALIZE_LIST)(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD, PSIZE_T);
typedef BOOL (WINAPI *UPDATE_LIST)(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD_PTR, PVOID, SIZE_T, PVOID, PSIZE_T);
typedef VOID (WINAPI *DELETE_LIST)(LPPROC_THREAD_ATTRIBUTE_LIST);

/* the step of appxhost_run that failed and the Win32 error: 0x8000SSEE, to find a failure in a service that has no console */
#define HOST_FAILED(step) ((DWORD)(0x80000000 | ((step) << 16) | (GetLastError() & 0xFFFF)))

/* ---- the token ---- */

/* What the worker token must never be: an administrator (the Administrators group enabled: the admin flag, which the kernel and
 * drivers trust by itself) or SYSTEM (the user and the logon session). The service checks the token it made, before the worker is
 * started; a deny-only Administrators group clears the flag and passes. */
BOOL appxhost_token_is_safe(HANDLE worker_token)
{
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    PSID admins = NULL, system = NULL;
    TOKEN_GROUPS *got = NULL;
    TOKEN_USER *who = NULL;
    BOOL safe = FALSE;
    DWORD need = 0, k;

    if (!AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins) ||
        !AllocateAndInitializeSid(&nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &system))
        goto done;
    GetTokenInformation(worker_token, TokenGroups, NULL, 0, &need);
    got = HeapAlloc(GetProcessHeap(), 0, need ? need : 1);
    if (!got || !GetTokenInformation(worker_token, TokenGroups, got, need, &need)) goto done;
    for (k = 0; k < got->GroupCount; k++)
        if (EqualSid(got->Groups[k].Sid, admins) && (got->Groups[k].Attributes & SE_GROUP_ENABLED)) goto done;
    need = 0;
    GetTokenInformation(worker_token, TokenUser, NULL, 0, &need);
    who = HeapAlloc(GetProcessHeap(), 0, need ? need : 1);
    if (!who || !GetTokenInformation(worker_token, TokenUser, who, need, &need) || EqualSid(who->User.Sid, system)) goto done;
    safe = TRUE;
done:
    HeapFree(GetProcessHeap(), 0, got);
    HeapFree(GetProcessHeap(), 0, who);
    if (admins) FreeSid(admins);
    if (system) FreeSid(system);
    return safe;
}

BOOL appxhost_make_token(HANDLE source, HANDLE *worker_token)
{
    SID_IDENTIFIER_AUTHORITY world = { SECURITY_WORLD_SID_AUTHORITY }, nt = { SECURITY_NT_AUTHORITY };
    SID_IDENTIFIER_AUTHORITY label = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    PSID everyone = NULL, users = NULL, restricted = NULL, low = NULL, system = NULL, admins = NULL;
    HANDLE primary = NULL, result = NULL;
    TOKEN_GROUPS *groups = NULL;
    TOKEN_USER *user = NULL;
    SID_AND_ATTRIBUTES *disable = NULL, restricting[3];
    TOKEN_MANDATORY_LABEL mandatory;
    TOKEN_TYPE type;
    DWORD length, count = 0, i, acl_size, error = ERROR_SUCCESS;
    PACL acl = NULL;
    TOKEN_DEFAULT_DACL default_dacl;
    BOOL ok = FALSE;

    *worker_token = NULL;
    /* an impersonation token is copied into a primary one; a primary one (the process's own) is used as it is, which
     * lets a caller without SeAssignPrimaryTokenPrivilege start the worker */
    if (!GetTokenInformation(source, TokenType, &type, sizeof(type), &length)) return FALSE;
    if (type == TokenImpersonation)
    {
        if (!DuplicateTokenEx(source, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &primary)) return FALSE;
        source = primary;
    }

    length = 0;
    GetTokenInformation(source, TokenGroups, NULL, 0, &length);
    groups = HeapAlloc(GetProcessHeap(), 0, length ? length : 1);
    if (!groups || !GetTokenInformation(source, TokenGroups, groups, length, &length)) { error = GetLastError(); goto done; }
    length = 0;
    GetTokenInformation(source, TokenUser, NULL, 0, &length);
    user = HeapAlloc(GetProcessHeap(), 0, length ? length : 1);
    if (!user || !GetTokenInformation(source, TokenUser, user, length, &length)) { error = GetLastError(); goto done; }

    if (!AllocateAndInitializeSid(&world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &everyone) ||
        !AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS, 0, 0, 0, 0, 0, 0, &users) ||
        !AllocateAndInitializeSid(&nt, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &restricted) ||
        !AllocateAndInitializeSid(&nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &system) ||
        !AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins) ||
        !AllocateAndInitializeSid(&label, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &low))
    { error = GetLastError(); goto done; }

    disable = HeapAlloc(GetProcessHeap(), 0, (groups->GroupCount + 1) * sizeof(*disable));
    if (!disable) { error = ERROR_OUTOFMEMORY; goto done; }
    /* The user and every group except Everyone and Users are deny-only. The source is a LocalService logon (the caller makes it):
     * no Administrators group at all, so no admin flag, and a user and a logon session that are no privileged identity. */
    disable[count].Sid = user->User.Sid;
    disable[count++].Attributes = 0;
    for (i = 0; i < groups->GroupCount; i++)
    {
        if (groups->Groups[i].Attributes & SE_GROUP_INTEGRITY) continue;
        if (EqualSid(groups->Groups[i].Sid, everyone) || EqualSid(groups->Groups[i].Sid, users)) continue;
        disable[count].Sid = groups->Groups[i].Sid;
        disable[count++].Attributes = 0;
    }
    restricting[0].Sid = everyone; restricting[0].Attributes = 0;
    restricting[1].Sid = users; restricting[1].Attributes = 0;
    restricting[2].Sid = restricted; restricting[2].Attributes = 0;
    if (!CreateRestrictedToken(source, DISABLE_MAX_PRIVILEGE, count, disable, 0, NULL, 3, restricting, &result))
    { error = GetLastError(); goto done; }

    {
        HANDLE dup = NULL;
        /* The handle CreateRestrictedToken returns for the token of a SYSTEM service does not carry TOKEN_ADJUST_DEFAULT (the label
         * below is refused with ERROR_ACCESS_DENIED): a duplicate with every right the service has is the one that is adjusted. */
        if (DuplicateTokenEx(result, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &dup)) { CloseHandle(result); result = dup; }
    }
    mandatory.Label.Sid = low;
    mandatory.Label.Attributes = SE_GROUP_INTEGRITY;
    if (!SetTokenInformation(result, TokenIntegrityLevel, &mandatory, sizeof(mandatory))) { error = GetLastError(); goto done; }

    /* what the worker creates is for SYSTEM only */
    acl_size = sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + GetLengthSid(system);
    acl = HeapAlloc(GetProcessHeap(), 0, acl_size);
    if (!acl || !InitializeAcl(acl, acl_size, ACL_REVISION) || !AddAccessAllowedAce(acl, ACL_REVISION, GENERIC_ALL, system))
    { error = acl ? GetLastError() : ERROR_OUTOFMEMORY; goto done; }
    default_dacl.DefaultDacl = acl;
    if (!SetTokenInformation(result, TokenDefaultDacl, &default_dacl, sizeof(default_dacl))) { error = GetLastError(); goto done; }

    /* The worker runs in our session, not in the caller's: a process of another session cannot be put in our job
     * (AssignProcessToJobObject fails with ERROR_ACCESS_DENIED, measured on Windows 10 and here), and the worker
     * stays out of the user's session objects. The service holds SeTcbPrivilege, which this needs; a caller whose
     * token is of its own session (the tests) changes nothing. */
    {
        DWORD ours = 0, theirs = 0;
        HANDLE self;

        if (!GetTokenInformation(result, TokenSessionId, &theirs, sizeof(theirs), &length)) { error = GetLastError(); goto done; }
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &self)) { error = GetLastError(); goto done; }
        if (!GetTokenInformation(self, TokenSessionId, &ours, sizeof(ours), &length)) error = GetLastError();
        CloseHandle(self);
        if (error) goto done;
        if (theirs != ours && !SetTokenInformation(result, TokenSessionId, &ours, sizeof(ours))) { error = GetLastError(); goto done; }
    }

    *worker_token = result;
    result = NULL;
    ok = TRUE;
done:
    if (result) CloseHandle(result);
    if (primary) CloseHandle(primary);
    if (everyone) FreeSid(everyone);
    if (users) FreeSid(users);
    if (restricted) FreeSid(restricted);
    if (system) FreeSid(system);
    if (low) FreeSid(low);
    if (admins) FreeSid(admins);
    HeapFree(GetProcessHeap(), 0, groups);
    HeapFree(GetProcessHeap(), 0, user);
    HeapFree(GetProcessHeap(), 0, disable);
    HeapFree(GetProcessHeap(), 0, acl);
    if (!ok) SetLastError(error);
    return ok;
}

/* ---- the pipe, with the deadlines ---- */

struct pipe_reader
{
    HANDLE pipe, event, process;
    DWORD idle_ms;
    DWORD start, total_ms;      /* GetTickCount at the start, and the time the whole run may take */
    SIZE_T memory_limit;
    BOOL over_limit;            /* the worker used more memory than allowed */
    DWORD checked;              /* GetTickCount of the last look at the worker's memory */
};

/* the commit charge of the worker is watched here as well as in the job's limit: the job's limit may not be enforced by
 * the system, and the worker is dead within 100 ms of crossing it either way */
typedef struct
{
    DWORD cb, PageFaultCount;
    SIZE_T PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage, QuotaPeakNonPagedPoolUsage,
           QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage;
} WORKER_MEMORY_COUNTERS;
typedef BOOL (WINAPI *GET_PROCESS_MEMORY_INFO)(HANDLE, WORKER_MEMORY_COUNTERS *, DWORD);

static BOOL worker_over_limit(struct pipe_reader *r)
{
    static GET_PROCESS_MEMORY_INFO get_info;
    WORKER_MEMORY_COUNTERS counters = { sizeof(counters) };

    if (!get_info) get_info = (GET_PROCESS_MEMORY_INFO)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32GetProcessMemoryInfo");
    if (!get_info || !r->memory_limit || !get_info(r->process, &counters, sizeof(counters))) return FALSE;
    return counters.PagefileUsage > r->memory_limit || counters.PeakPagefileUsage > r->memory_limit;
}

static BOOL pipe_read(void *context, void *buffer, DWORD length, DWORD *error)
{
    struct pipe_reader *r = context;
    BYTE *p = buffer;

    while (length)
    {
        OVERLAPPED ov = { 0 };
        DWORD got = 0, wait, left, elapsed = GetTickCount() - r->start;
        HANDLE waits[2];

        if (elapsed >= r->total_ms) { *error = ERROR_TIMEOUT; return FALSE; }
        /* a worker that keeps the pipe full is never waited for below: look at its memory here as well */
        if (GetTickCount() - r->checked >= 100)
        {
            r->checked = GetTickCount();
            if (worker_over_limit(r)) { r->over_limit = TRUE; *error = ERROR_NOT_ENOUGH_QUOTA; return FALSE; }
        }
        ov.hEvent = r->event;
        ResetEvent(r->event);
        if (!ReadFile(r->pipe, p, length, &got, &ov))
        {
            DWORD e = GetLastError();

            if (e != ERROR_IO_PENDING)
            {
                *error = e;
                return FALSE;
            }
            left = min(r->idle_ms, r->total_ms - elapsed);
            waits[0] = r->event;
            waits[1] = r->process;
            for (;;)
            {
                DWORD slice = min(left, 100);

                wait = WaitForMultipleObjects(2, waits, FALSE, slice);
                if (wait != WAIT_TIMEOUT) break;
                left -= slice;
                if (worker_over_limit(r)) { r->over_limit = TRUE; break; }
                if (!left) break;
            }
            if (wait == WAIT_OBJECT_0 + 1)
            {
                /* the process ended: what it wrote is in the pipe; give the read a moment to finish */
                wait = WaitForSingleObject(r->event, 1000);
                if (wait != WAIT_OBJECT_0)
                {
                    CancelIo(r->pipe);
                    GetOverlappedResult(r->pipe, &ov, &got, TRUE);
                    *error = ERROR_BROKEN_PIPE;
                    return FALSE;
                }
            }
            else if (wait != WAIT_OBJECT_0)
            {
                CancelIo(r->pipe);
                GetOverlappedResult(r->pipe, &ov, &got, TRUE);
                *error = r->over_limit ? ERROR_NOT_ENOUGH_QUOTA : ERROR_TIMEOUT;
                return FALSE;
            }
            if (!GetOverlappedResult(r->pipe, &ov, &got, FALSE))
            {
                *error = GetLastError();
                return FALSE;
            }
        }
        if (got == 0) { *error = ERROR_BROKEN_PIPE; return FALSE; }
        p += got;
        length -= got;
    }
    return TRUE;
}

/* ---- the run ---- */

static HANDLE make_job(SIZE_T memory_limit)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    JOBOBJECT_BASIC_UI_RESTRICTIONS ui;
    HANDLE job = CreateJobObjectW(NULL, NULL);

    if (!job) return NULL;
    memset(&limits, 0, sizeof(limits));
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
                                              JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    limits.ProcessMemoryLimit = memory_limit;
    ui.UIRestrictionsClass = JOB_OBJECT_UILIMIT_HANDLES | JOB_OBJECT_UILIMIT_READCLIPBOARD | JOB_OBJECT_UILIMIT_WRITECLIPBOARD |
                             JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS |
                             JOB_OBJECT_UILIMIT_GLOBALATOMS | JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_EXITWINDOWS;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
        !SetInformationJobObject(job, JobObjectBasicUIRestrictions, &ui, sizeof(ui)))
    {
        DWORD e = GetLastError();

        CloseHandle(job);
        SetLastError(e);
        return NULL;
    }
    return job;
}

DWORD appxhost_run(HANDLE worker_token, HANDLE package, const struct appxhost_options *options,
                   const struct appxhost_sink *sink, void *context, DWORD *extended, struct appxrec_state **state)
{
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    INITIALIZE_LIST initialize = (INITIALIZE_LIST)GetProcAddress(kernel32, "InitializeProcThreadAttributeList");
    UPDATE_LIST update = (UPDATE_LIST)GetProcAddress(kernel32, "UpdateProcThreadAttribute");
    DELETE_LIST delete_list = (DELETE_LIST)GetProcAddress(kernel32, "DeleteProcThreadAttributeList");
    SECURITY_ATTRIBUTES inherit = { sizeof(inherit), NULL, TRUE };
    WCHAR pipe_name[96], *command = NULL;
    static LONG counter;
    HANDLE server = INVALID_HANDLE_VALUE, client = INVALID_HANDLE_VALUE, package_copy = NULL, job = NULL;
    STARTUPINFOEXW si = { { 0 } };
    PROCESS_INFORMATION pi = { 0 };
    SIZE_T attr_size = 0, command_len;
    HANDLE inherited[2];
    struct pipe_reader reader;
    struct appxrec_io io;
    DWORD status, exit_code = 0, error = ERROR_SUCCESS;
    BOOL attributes = FALSE, started = FALSE;

    *state = NULL;
    *extended = 0;
    if (!initialize || !update || !delete_list) return ERROR_INSTALL_FAILED;

    _snwprintf(pipe_name, _countof(pipe_name) - 1, L"\\\\.\\pipe\\appxwork-%lu-%lu-%ld", GetCurrentProcessId(),
               GetTickCount(), InterlockedIncrement(&counter));
    pipe_name[_countof(pipe_name) - 1] = 0;
    server = CreateNamedPipeW(pipe_name, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                              PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 0, 128 * 1024, 0, NULL);
    if (server == INVALID_HANDLE_VALUE) { *extended = HOST_FAILED(1); return ERROR_INSTALL_FAILED; }
    client = CreateFileW(pipe_name, GENERIC_WRITE, 0, &inherit, OPEN_EXISTING, 0, NULL);
    if (client == INVALID_HANDLE_VALUE) { *extended = HOST_FAILED(2); status = ERROR_INSTALL_FAILED; goto done; }
    /* the worker reads the package through this handle and nothing else */
    if (!DuplicateHandle(GetCurrentProcess(), package, GetCurrentProcess(), &package_copy,
                         FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE, TRUE, 0))
    { *extended = HOST_FAILED(3); status = ERROR_INSTALL_FAILED; goto done; }

    job = make_job(options->memory_limit);
    if (!job) { *extended = HOST_FAILED(4); status = ERROR_INSTALL_FAILED; goto done; }

    inherited[0] = package_copy;
    inherited[1] = client;
    initialize(NULL, 1, 0, &attr_size);
    memset(&si, 0, sizeof(si));
    si.StartupInfo.cb = sizeof(si);
    si.lpAttributeList = HeapAlloc(GetProcessHeap(), 0, attr_size);
    if (!si.lpAttributeList || !initialize(si.lpAttributeList, 1, 0, &attr_size))
    { *extended = HOST_FAILED(5); status = ERROR_INSTALL_FAILED; goto done; }
    attributes = TRUE;
    if (!update(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited), NULL, NULL))
    { *extended = HOST_FAILED(6); status = ERROR_INSTALL_FAILED; goto done; }

    command_len = wcslen(options->worker) + 64;
    command = HeapAlloc(GetProcessHeap(), 0, command_len * sizeof(WCHAR));
    if (!command) { *extended = ERROR_OUTOFMEMORY; status = ERROR_INSTALL_FAILED; goto done; }
    _snwprintf(command, command_len - 1, L"\"%ls\" %Ix %Ix", options->worker, (ULONG_PTR)package_copy, (ULONG_PTR)client);
    command[command_len - 1] = 0;
    /* DETACHED_PROCESS, not CREATE_NO_WINDOW: the worker needs no console, and on this token Windows refuses to set one
     * up (0xC0000142 with CREATE_NO_WINDOW or CREATE_NEW_CONSOLE, measured as the user and from SYSTEM); detached it
     * starts in every shape measured */
    if (!CreateProcessAsUserW(worker_token, NULL, command, NULL, NULL, TRUE,
                              CREATE_SUSPENDED | DETACHED_PROCESS | EXTENDED_STARTUPINFO_PRESENT,
                              NULL, NULL, &si.StartupInfo, &pi))
    { *extended = HOST_FAILED(7); status = ERROR_INSTALL_FAILED; goto done; }
    started = TRUE;
    /* in the job before it runs: it can never have started a process outside it */
    if (!AssignProcessToJobObject(job, pi.hProcess))
    {
        *extended = HOST_FAILED(8);
        TerminateProcess(pi.hProcess, 1);
        status = ERROR_INSTALL_FAILED;
        goto done;
    }
    ResumeThread(pi.hThread);
    /* the worker has its handles; ours must go so that its death ends the pipe */
    CloseHandle(client);
    client = INVALID_HANDLE_VALUE;
    CloseHandle(package_copy);
    package_copy = NULL;

    reader.pipe = server;
    reader.event = CreateEventW(NULL, TRUE, FALSE, NULL);
    reader.process = pi.hProcess;
    reader.idle_ms = options->idle_ms;
    reader.memory_limit = options->memory_limit;
    reader.over_limit = FALSE;
    reader.start = GetTickCount();
    reader.checked = reader.start;
    reader.total_ms = options->total_ms;
    io.read = pipe_read;
    io.context = &reader;
    status = appxrec_run(&io, sink, context, extended, state);
    CloseHandle(reader.event);

    if (status == ERROR_SUCCESS)
    {
        /* a worker that reported success leaves at once, with exit code 0 */
        if (WaitForSingleObject(pi.hProcess, 10000) != WAIT_OBJECT_0)
        {
            *extended = ERROR_TIMEOUT;
            status = ERROR_INSTALL_FAILED;
        }
        else if (GetExitCodeProcess(pi.hProcess, &exit_code) && exit_code != 0)
        {
            *extended = exit_code;
            status = ERROR_INSTALL_FAILED;
        }
    }
    else if (status != ERROR_INSTALL_INVALID_PACKAGE && status != ERROR_INSTALL_FAILED && status != ERROR_OUTOFMEMORY &&
             (status < 15600 || status > 15700))
    {
        /* the worker died, hung or the pipe failed: the worker's own exit code, if it has one, else the cause */
        error = status;
        status = ERROR_INSTALL_FAILED;
        *extended = error;
        if (error == ERROR_BROKEN_PIPE && WaitForSingleObject(pi.hProcess, 2000) == WAIT_OBJECT_0 &&
            GetExitCodeProcess(pi.hProcess, &exit_code) && exit_code != 0)
            *extended = exit_code;
    }
    if (status != ERROR_SUCCESS && *state)
    {
        appxrec_free(*state);
        *state = NULL;
    }

done:
    if (started)
    {
        /* the worker is dead when this function returns, whatever happened */
        TerminateJobObject(job, 1);
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    if (attributes) delete_list(si.lpAttributeList);
    HeapFree(GetProcessHeap(), 0, si.lpAttributeList);
    HeapFree(GetProcessHeap(), 0, command);
    if (job) CloseHandle(job);
    if (package_copy) CloseHandle(package_copy);
    if (client != INVALID_HANDLE_VALUE) CloseHandle(client);
    CloseHandle(server);
    return status;
}
