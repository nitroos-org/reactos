/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Staging a package: policy, the caller's file, the service's copy, the signature, the worker's table
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 *   1. the policy settings Windows documents (sideloading, standard users)
 *   2. the package file is opened AS THE CALLER (a user can only install what it can read), then copied into a
 *      directory only SYSTEM can write; the copy is reopened once, deny-write, and every later read uses that handle
 *   3. WinVerifyTrust on that handle, in the service's own context (machine stores only), then the publisher of the
 *      manifest against the signer's certificate
 *   4. the worker reads the copy (appxwork.exe, sandboxed); its table is checked against the disk and the system
 * The files are read and checked but not written in this step: a package that gets through ends with E_NOTIMPL.
 */

#include <windows.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <sddl.h>
#include <aclapi.h>
#include <winerror.h>
#include <stdio.h>
#include "appxcore.h"
#include "appxhost.h"
#include <appmodel.h>
#include "appxpkg.h"
#include "manifesttie.h"
#include "publisher.h"
#include "appxdeploy.h"
#include "stage.h"
#include "appxsvc_s.h"

WINBASEAPI BOOL WINAPI CancelSynchronousIo(HANDLE Thread);
BOOL WINAPI LogonUserExExW(LPWSTR, LPWSTR, LPWSTR, DWORD, DWORD, PTOKEN_GROUPS, PHANDLE, PSID *, PVOID *, LPDWORD, PQUOTA_LIMITS);

#ifndef TRUST_E_BAD_DIGEST
#define TRUST_E_BAD_DIGEST ((HRESULT)0x80096010L)
#endif
#ifndef TRUST_E_NOSIGNATURE
#define TRUST_E_NOSIGNATURE ((HRESULT)0x800B0100L)
#endif

/* what Windows 10 gives a caller that is not an administrator, whatever went wrong with the package */
#define HR_GENERIC_REFUSAL          ((DWORD)0x80073D19)
#define HR_E_ACCESSDENIED           ((DWORD)0x80070005)
#define HR_MIN_VERSION              ((DWORD)0x80080204)
#define HR_UNLISTED_PART            ((DWORD)0x80080205)
#define HR_BLOCK_HASH               ((DWORD)0x80080207)

#define MIN_FLOOR                   ((ULONGLONG)2 * 1024 * 1024 * 1024)
#define COPY_BUFFER                 (1024 * 1024)
#define SDDL_ROOT                   L"O:SYD:P(A;OICI;FA;;;SY)(A;OICI;0x1200a9;;;BA)(A;;0x100020;;;AU)"
/* SYSTEM only, except that administrators may list the names in it (what is left behind can be seen) */
#define SDDL_STAGING                L"O:SYD:P(A;OICI;FA;;;SY)(A;;0x100081;;;BA)"

struct stage
{
    struct appx_operation *operation;
    const struct appx_caller *caller;
    WCHAR root[MAX_PATH], staging[MAX_PATH], copy[MAX_PATH];
    HANDLE copy_handle;
    HANDLE trust_state;                 /* the WinVerifyTrust state, closed at the end */
    WINTRUST_FILE_INFO file_info;
    WINTRUST_DATA trust_data;
    GUID trust_action;
    BOOL trust_open;
    PCCERT_CONTEXT signer;
    ULONGLONG source_size;
    DWORD extended;
    GUID guid;                          /* names the copy and the extraction directory of this operation */
    struct appx_env env;                /* where the writer works; test is a constant FALSE, nothing turns it on */
    struct appx_add *add;               /* the stage-2 library's operation: names, journal, writer, commit */
    ULONGLONG floor, written, next_check;
    volatile LONG progress;             /* counts what the operation has done, for the watchdog */
    struct manifest_tie *tie;           /* the signed manifest (manifesttie.c), NULL when it could not be read */
};

/* the code Windows shows for a refusal of the package: the specific one for a caller that has an administrator
 * account, a generic one for the others */
static DWORD refusal(const struct appx_caller *caller, DWORD specific)
{
    return caller->admin_account ? specific : HR_GENERIC_REFUSAL;
}

/* the code of a package-state refusal of the library (same name, a lower version, in use): the specific code for an administrator
 * and the generic one for anyone else (rows P08f, P08g); other failures (disk, the system) are shown as they are */
static DWORD state_refusal(const struct appx_caller *caller, DWORD error)
{
    if (error == ERROR_ALREADY_EXISTS || error == ERROR_PACKAGE_ALREADY_EXISTS || error == ERROR_INSTALL_PACKAGE_DOWNGRADE || error == ERROR_PACKAGES_IN_USE)
        return refusal(caller, HRESULT_FROM_WIN32(error));
    return HRESULT_FROM_WIN32(error);
}

/* ---- the policy ---- */

static BOOL read_dword(PCWSTR key_path, PCWSTR name, DWORD *value)
{
    HKEY key;
    DWORD type, size = sizeof(*value);
    BOOL found = FALSE;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key_path, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return FALSE;
    if (RegQueryValueExW(key, name, NULL, &type, (BYTE *)value, &size) == ERROR_SUCCESS && type == REG_DWORD) found = TRUE;
    RegCloseKey(key);
    return found;
}

/* The settings of Windows (rows P00e, P00f of the measured set): Policies\...\Appx AllowAllTrustedApps = 0 refuses
 * sideloading; BlockNonAdminUserInstall <> 0 refuses callers that have no administrator account. The values are read at
 * every operation. AppModelUnlock decides nothing (rows P00e2, P00e3). */
static DWORD check_policy(const struct appx_caller *caller, DWORD *extended)
{
    static const WCHAR key[] = L"SOFTWARE\\Policies\\Microsoft\\Windows\\Appx";
    DWORD value;

    if (read_dword(key, L"AllowAllTrustedApps", &value) && value == 0)
    {
        *extended = refusal(caller, HRESULT_FROM_WIN32(ERROR_INSTALL_POLICY_FAILURE));
        return ERROR_INSTALL_POLICY_FAILURE;
    }
    if (!caller->admin_account && read_dword(key, L"BlockNonAdminUserInstall", &value) && value != 0)
    {
        *extended = HR_E_ACCESSDENIED;
        return ERROR_INSTALL_POLICY_FAILURE;
    }
    return ERROR_SUCCESS;
}

/* ---- the directories ---- */

static BOOL system_owns(PCWSTR path)
{
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    PSID owner = NULL, system = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    BOOL ok = FALSE;

    if (GetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, NULL, NULL, NULL, &sd) != ERROR_SUCCESS) return FALSE;
    if (AllocateAndInitializeSid(&nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &system))
    {
        ok = EqualSid(owner, system);
        FreeSid(system);
    }
    LocalFree(sd);
    return ok;
}

static DWORD make_directory(PCWSTR path, PCWSTR sddl, BOOL hidden)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    DWORD error = ERROR_SUCCESS;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL)) return GetLastError();
    if (!CreateDirectoryW(path, &sa)) error = GetLastError();
    if (error == ERROR_SUCCESS && hidden) SetFileAttributesW(path, FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    LocalFree(sa.lpSecurityDescriptor);
    return error;
}

/* the DACL of an existing directory is brought to the rule (an administrator may have changed it). Done on a handle opened without
 * following a reparse point: a junction put in place of the directory is refused, so the DACL cannot land on its target. */
static DWORD set_dacl(PCWSTR path, PCWSTR sddl)
{
    PSECURITY_DESCRIPTOR sd;
    PACL dacl;
    BOOL present, defaulted;
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE handle;
    DWORD error;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL)) return GetLastError();
    if (!GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted)) { error = GetLastError(); LocalFree(sd); return error; }
    handle = CreateFileW(path, WRITE_DAC | READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                         OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (handle == INVALID_HANDLE_VALUE) { error = GetLastError(); LocalFree(sd); return error; }
    if (!GetFileInformationByHandle(handle, &info)) error = GetLastError();
    else if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        error = ERROR_REPARSE_POINT_ENCOUNTERED;
    else
        error = SetSecurityInfo(handle, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL, dacl, NULL);
    CloseHandle(handle);
    LocalFree(sd);
    return error;
}

/* %ProgramFiles%\WindowsApps and its .nitro-staging, owned by SYSTEM. A WindowsApps that exists with another owner was made
 * by somebody else before the first install: it is renamed aside and made again. */
DWORD appx_prepare_root(WCHAR *root, DWORD root_count, WCHAR *staging, DWORD staging_count)
{
    WCHAR program_files[MAX_PATH];
    DWORD error, length;

    length = GetEnvironmentVariableW(L"ProgramFiles", program_files, _countof(program_files));
    if (!length || length >= _countof(program_files)) wcscpy(program_files, L"C:\\Program Files");
    /* the package folders are protected by their ACLs: a volume that keeps none cannot hold them */
    {
        WCHAR volume[MAX_PATH];
        DWORD flags = 0;

        if (!GetVolumePathNameW(program_files, volume, _countof(volume)) ||
            !GetVolumeInformationW(volume, NULL, 0, NULL, NULL, &flags, NULL, 0))
            return GetLastError();
        if (!(flags & FILE_PERSISTENT_ACLS)) return ERROR_PACKAGE_NOT_SUPPORTED_ON_FILESYSTEM;
    }
    if (_snwprintf(root, root_count, L"%ls\\WindowsApps", program_files) < 0) return ERROR_FILENAME_EXCED_RANGE;
    root[root_count - 1] = 0;
    if (_snwprintf(staging, staging_count, L"%ls\\.nitro-staging", root) < 0) return ERROR_FILENAME_EXCED_RANGE;
    staging[staging_count - 1] = 0;

    if (GetFileAttributesW(root) != INVALID_FILE_ATTRIBUTES && !system_owns(root))
    {
        WCHAR aside[MAX_PATH + 40];

        _snwprintf(aside, _countof(aside), L"%ls.untrusted-%lu", root, GetTickCount());
        aside[_countof(aside) - 1] = 0;
        if (!MoveFileW(root, aside)) return GetLastError();
    }
    error = make_directory(root, SDDL_ROOT, FALSE);
    if (error == ERROR_ALREADY_EXISTS) error = set_dacl(root, SDDL_ROOT);
    if (error) return error;
    if (GetFileAttributesW(staging) != INVALID_FILE_ATTRIBUTES && !system_owns(staging))
    {
        /* nobody but SYSTEM could have made it: whatever is in it is not ours */
        WCHAR aside[MAX_PATH + 40];

        _snwprintf(aside, _countof(aside), L"%ls.untrusted-%lu", staging, GetTickCount());
        aside[_countof(aside) - 1] = 0;
        if (!MoveFileW(staging, aside)) return GetLastError();
    }
    error = make_directory(staging, SDDL_STAGING, TRUE);
    if (error == ERROR_ALREADY_EXISTS) error = set_dacl(staging, SDDL_STAGING);
    return error;
}

/* ---- the disk ---- */

static ULONGLONG floor_for(const WCHAR *path, ULONGLONG *free_bytes)
{
    ULARGE_INTEGER free_for_caller, total, total_free;
    ULONGLONG floor;

    *free_bytes = 0;
    if (!GetDiskFreeSpaceExW(path, &free_for_caller, &total, &total_free)) return MIN_FLOOR;
    *free_bytes = total_free.QuadPart;
    floor = total.QuadPart / 20;
    return max(floor, MIN_FLOOR);
}

/* ---- the watchdog: the caller's file may stall the open or a read for ever (an oplock, a link to a share that does not answer) ---- */

struct watchdog
{
    HANDLE thread, stop, target;
    struct stage *stage;
};

#define WATCHDOG_IDLE_MS    60000
#define WATCHDOG_OPEN_MS    15000       /* the open itself: an oplock that is not given up, a link to a share that does not answer */

static DWORD WINAPI watchdog_run(PVOID context)
{
    struct watchdog *w = context;
    LONG last = w->stage->progress;
    DWORD idle = 0;

    while (WaitForSingleObject(w->stop, 500) == WAIT_TIMEOUT)
    {
        if (appx_operation_canceled(w->stage->operation)) { CancelSynchronousIo(w->target); continue; }
        if (w->stage->progress != last) { last = w->stage->progress; idle = 0; continue; }
        idle += 500;
        if (idle >= (last ? WATCHDOG_IDLE_MS : WATCHDOG_OPEN_MS)) { CancelSynchronousIo(w->target); idle = 0; }
    }
    return 0;
}

static BOOL watchdog_start(struct watchdog *w, struct stage *s)
{
    memset(w, 0, sizeof(*w));
    w->stage = s;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &w->target, 0, FALSE, DUPLICATE_SAME_ACCESS)) return FALSE;
    w->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    w->thread = w->stop ? CreateThread(NULL, 0, watchdog_run, w, 0, NULL) : NULL;
    return w->thread != NULL;
}

static void watchdog_stop(struct watchdog *w)
{
    if (w->thread) { SetEvent(w->stop); WaitForSingleObject(w->thread, INFINITE); CloseHandle(w->thread); }
    if (w->stop) CloseHandle(w->stop);
    if (w->target) CloseHandle(w->target);
}

/* ---- the source and the copy ---- */

static BOOL is_local_path(PCWSTR path)
{
    if (!wcsncmp(path, L"\\\\?\\", 4)) path += 4;
    return ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) && path[1] == L':' && path[2] == L'\\';
}

ULONG NTAPI RtlIsDosDeviceName_U(PCWSTR Name);
LONG NTAPI NtQueryVolumeInformationFile(HANDLE File, PVOID IoStatusBlock, PVOID Information, ULONG Length, ULONG Class);

#ifndef SYSTEM_MANDATORY_LABEL_NO_READ_UP
#define SYSTEM_MANDATORY_LABEL_NO_READ_UP 0x2
#endif

/* May the caller read the OPENED file? Decided on the object the handle names, never on the path: AccessCheck of the caller's
 * identification token for FILE_GENERIC_READ against the owner, group, DACL and label read from the handle, plus the
 * mandatory label compared explicitly (a caller of a lower integrity level does not read a file marked no-read-up above it;
 * the rows say whether the system's AccessCheck does that by itself). */
static BOOL caller_may_read(const struct appx_caller *caller, HANDLE file)
{
    GENERIC_MAPPING mapping = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
    PRIVILEGE_SET privileges;
    PSECURITY_DESCRIPTOR sd = NULL;
    TOKEN_MANDATORY_LABEL *level = NULL;
    DWORD length = 0, granted = 0, privileges_length = sizeof(privileges), token_level = 0, needed = 0;
    BOOL allowed = FALSE, result = FALSE, present = FALSE, defaulted = FALSE;
    PACL sacl = NULL;
    SECURITY_INFORMATION info = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
                                LABEL_SECURITY_INFORMATION;

    GetKernelObjectSecurity(file, info, NULL, 0, &length);
    if (!length || length > 64 * 1024) return FALSE;
    sd = HeapAlloc(GetProcessHeap(), 0, length);
    if (!sd) return FALSE;
    if (!GetKernelObjectSecurity(file, info, sd, length, &length)) goto done;
    {
        /* a file system may report generic rights in the ACEs of its descriptor (FAT reports GENERIC_ALL for Everyone): they are mapped to
         * the file rights first, in this copy, as the access check expects specific rights */
        PACL dacl = NULL;
        BOOL dacl_present = FALSE, dacl_defaulted = FALSE;
        DWORD k;

        if (GetSecurityDescriptorDacl(sd, &dacl_present, &dacl, &dacl_defaulted) && dacl_present && dacl)
            for (k = 0; k < dacl->AceCount; k++)
            {
                ACCESS_ALLOWED_ACE *ace;

                if (GetAce(dacl, k, (void **)&ace) && (ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE || ace->Header.AceType == ACCESS_DENIED_ACE_TYPE))
                    MapGenericMask(&ace->Mask, &mapping);
            }
    }
    if (!AccessCheck(sd, caller->token, FILE_GENERIC_READ, &mapping, &privileges, &privileges_length, &granted, &allowed) || !allowed ||
        (granted & FILE_GENERIC_READ) != FILE_GENERIC_READ)
        goto done;

    /* the mandatory label of the object against the integrity level of the caller */
    GetTokenInformation(caller->token, TokenIntegrityLevel, NULL, 0, &needed);
    if (!needed) goto done;
    level = HeapAlloc(GetProcessHeap(), 0, needed);
    if (!level || !GetTokenInformation(caller->token, TokenIntegrityLevel, level, needed, &needed)) goto done;
    token_level = *GetSidSubAuthority(level->Label.Sid, *GetSidSubAuthorityCount(level->Label.Sid) - 1);
    if (GetSecurityDescriptorSacl(sd, &present, &sacl, &defaulted) && present && sacl)
    {
        DWORD i;

        for (i = 0; i < sacl->AceCount; i++)
        {
            SYSTEM_MANDATORY_LABEL_ACE *ace;

            if (!GetAce(sacl, i, (void **)&ace) || ace->Header.AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE) continue;
            if ((ace->Mask & SYSTEM_MANDATORY_LABEL_NO_READ_UP) &&
                *GetSidSubAuthority((PSID)&ace->SidStart, *GetSidSubAuthorityCount((PSID)&ace->SidStart) - 1) > token_level)
                goto done;
        }
    }
    result = TRUE;
done:
    HeapFree(GetProcessHeap(), 0, level);
    HeapFree(GetProcessHeap(), 0, sd);
    return result;
}

/* The device a file lives on, from the object name of the OPENED file (\Device\Name\path -> \Device\Name), opened for READ_CONTROL only:
 * nothing is read from it. Not taken from the path the caller gave, and not from the drive letter: a junction can lead the path to another
 * volume. */
struct nt_ustr { USHORT Length, MaximumLength; PWSTR Buffer; };
struct nt_oa { ULONG Length; HANDLE Root; struct nt_ustr *Name; ULONG Attributes; PVOID Sd, Sqos; };
LONG NTAPI NtQueryObject(HANDLE Handle, ULONG Class, PVOID Information, ULONG Length, PULONG Returned);
LONG NTAPI NtOpenFile(PHANDLE File, ACCESS_MASK Access, struct nt_oa *Attributes, PVOID IoStatus, ULONG Share, ULONG Options);

static HANDLE open_device_of(HANDLE file)
{
    struct { struct nt_ustr Name; WCHAR Buffer[MAX_PATH + 64]; } info;
    struct nt_ustr device;
    struct nt_oa oa;
    struct { LONG Status; ULONG_PTR Information; } iosb;
    HANDLE volume = NULL;
    ULONG returned = 0, units, i, slashes = 0;
    WCHAR *name;

    if (NtQueryObject(file, 1 /* ObjectNameInformation */, &info, sizeof(info), &returned) < 0 || !info.Name.Buffer) return NULL;
    name = info.Name.Buffer;
    units = info.Name.Length / sizeof(WCHAR);
    if (units < 9 || _wcsnicmp(name, L"\\Device\\", 8)) return NULL;
    for (i = 0; i < units; i++)
        if (name[i] == L'\\' && ++slashes == 3) break;
    if (slashes < 2 || i <= 8) return NULL;
    device.Buffer = name;
    device.Length = device.MaximumLength = (USHORT)(i * sizeof(WCHAR));
    memset(&oa, 0, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.Name = &device;
    oa.Attributes = 0x40;               /* OBJ_CASE_INSENSITIVE */
    if (NtOpenFile(&volume, READ_CONTROL | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &oa, &iosb, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0x20 /* FILE_SYNCHRONOUS_IO_NONALERT */) < 0)
        return NULL;
    return volume;
}

/* May the caller read the VOLUME? The SYSTEM open skips the descriptor of the volume device, and some volumes keep their only guard
 * there (a drive the virtual CD-ROM driver mounted for one user, an attached disk with a restricted descriptor), so the caller
 * is also checked against the descriptor of the device the file lives on (security review M2). A volume that cannot be named or opened
 * this way is refused. */
static BOOL caller_may_read_volume(const struct appx_caller *caller, HANDLE file)
{
    GENERIC_MAPPING mapping = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
    PRIVILEGE_SET privileges;
    PSECURITY_DESCRIPTOR sd = NULL;
    DWORD length = 0, granted = 0, privileges_length = sizeof(privileges), want = FILE_READ_ATTRIBUTES | FILE_EXECUTE;
    BOOL allowed = FALSE, result = FALSE;
    HANDLE volume = open_device_of(file);
    SECURITY_INFORMATION info = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;

    if (!volume) return FALSE;
    GetKernelObjectSecurity(volume, info, NULL, 0, &length);
    if (length && length <= 64 * 1024 && (sd = HeapAlloc(GetProcessHeap(), 0, length)) &&
        GetKernelObjectSecurity(volume, info, sd, length, &length))
    {
        /* a device without a DACL lets everyone in, as AccessCheck says. What the caller needs is what every user holds on an
         * ordinary volume (Everyone: read attributes and traverse, no read of the raw volume): a descriptor that keeps other users
         * off a volume, as a private virtual drive does, gives them none of it */
        result = AccessCheck(sd, caller->token, want, &mapping, &privileges, &privileges_length, &granted, &allowed) &&
                 allowed && (granted & want) == want;
    }
    HeapFree(GetProcessHeap(), 0, sd);
    CloseHandle(volume);
    return result;
}

#define OPEN_RETRY_MS       250
#define OPEN_RETRY_COUNT    20      /* a file the caller holds open exclusively: five seconds, then it is refused */

/* The service opens the path ITSELF, as SYSTEM, read only, sharing read, and decides on the opened object alone (the caller's
 * DosDevices are never consulted, there is no second lookup to race, and the token of the caller is never impersonated): the
 * caller may install what it can read. */
static DWORD open_source(struct stage *s, PCWSTR path, HANDLE *file)
{
    BY_HANDLE_FILE_INFORMATION info;
    struct { ULONG DeviceType, Characteristics; } device = { 0, 0 };
    struct { LONG Status; ULONG_PTR Information; } iosb;
    DWORD error = ERROR_SUCCESS, tries;

    *file = INVALID_HANDLE_VALUE;
    if (!is_local_path(path)) return ERROR_INSTALL_OPEN_PACKAGE_FAILED;
    /* a device (CON, NUL, COM1...) is not a package, and opening one may block or do something */
    if (RtlIsDosDeviceName_U(path + (!wcsncmp(path, L"\\\\?\\", 4) ? 4 : 0))) return ERROR_INSTALL_OPEN_PACKAGE_FAILED;
    for (tries = 0;; tries++)
    {
        *file = CreateFileW(path, FILE_READ_DATA | FILE_READ_ATTRIBUTES | READ_CONTROL | SYNCHRONIZE, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                            FILE_FLAG_SEQUENTIAL_SCAN | SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, NULL);   /* the open is SYSTEM's of a path the caller chose: a
                                                                                                          * junction may lead it to a server of the caller's, which then gets no
                                                                                                          * identity (security review M1) */
        if (*file != INVALID_HANDLE_VALUE) break;
        error = GetLastError();
        /* a sharing violation is the caller holding the file open for writing: a bounded wait, so the caller cannot park the
         * service's one operation thread on it */
        if (error != ERROR_SHARING_VIOLATION || tries >= OPEN_RETRY_COUNT) return error;
        if (appx_operation_canceled(s->operation)) return ERROR_OPERATION_ABORTED;
        Sleep(OPEN_RETRY_MS);
    }
    /* what was opened: a regular file on a local disk (a network file system, a virtual device and anything else is refused), asked of the handle, whatever the path was: a drive letter, a
     * symbolic link, a junction), not a directory and not a reparse point left unfollowed */
    if (NtQueryVolumeInformationFile(*file, &iosb, &device, sizeof(device), 4 /* FileFsDeviceInformation */) < 0 ||
        (device.DeviceType != 0x07 /* FILE_DEVICE_DISK */ && device.DeviceType != 0x02 /* FILE_DEVICE_CD_ROM */) ||
        (device.Characteristics & 0x10 /* FILE_REMOTE_DEVICE */) ||
        GetFileType(*file) != FILE_TYPE_DISK || !GetFileInformationByHandle(*file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
    {
        CloseHandle(*file);
        *file = INVALID_HANDLE_VALUE;
        return ERROR_INSTALL_OPEN_PACKAGE_FAILED;
    }
    if (!caller_may_read_volume(s->caller, *file) || !caller_may_read(s->caller, *file))
    {
        CloseHandle(*file);
        *file = INVALID_HANDLE_VALUE;
        return ERROR_ACCESS_DENIED;
    }
    s->source_size = ((ULONGLONG)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    return ERROR_SUCCESS;
}

static DWORD copy_package(struct stage *s, HANDLE source, PCWSTR source_path)
{
    ULONGLONG floor, free_bytes, copied = 0, next_check = 64 * 1024 * 1024;
    GUID id;
    WCHAR name[48];
    BYTE *buffer;
    HANDLE out;
    DWORD got, written, error = ERROR_SUCCESS;
    size_t length = wcslen(source_path);
    BOOL appx = length >= 5 && !_wcsicmp(source_path + length - 5, L".appx");

    floor = floor_for(s->staging, &free_bytes);
    if (free_bytes < floor || free_bytes - floor < s->source_size) return ERROR_INSTALL_OUT_OF_DISK_SPACE;
    if (UuidCreate(&id) == RPC_S_UUID_NO_ADDRESS) return ERROR_OUTOFMEMORY;
    s->guid = id;
    _snwprintf(name, _countof(name), L"%08lX%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X%ls", id.Data1, id.Data2, id.Data3, id.Data4[0],
               id.Data4[1], id.Data4[2], id.Data4[3], id.Data4[4], id.Data4[5], id.Data4[6], id.Data4[7], appx ? L".appx" : L".msix");
    name[_countof(name) - 1] = 0;
    if (_snwprintf(s->copy, _countof(s->copy), L"%ls\\%ls", s->staging, name) < 0) return ERROR_FILENAME_EXCED_RANGE;
    buffer = HeapAlloc(GetProcessHeap(), 0, COPY_BUFFER);
    if (!buffer) return ERROR_OUTOFMEMORY;
    out = CreateFileW(s->copy, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) { error = GetLastError(); HeapFree(GetProcessHeap(), 0, buffer); return error; }
    for (;;)
    {
        ULONGLONG remaining = s->source_size - copied;

        /* no more than the size the free space was checked for: the source may be written by its owner while it is copied */
        if (!remaining)
        {
            /* it must end here; a source that went on growing is not the package that was looked at */
            if (!ReadFile(source, buffer, 1, &got, NULL) || got) error = ERROR_INSTALL_OPEN_PACKAGE_FAILED;
            break;
        }
        if (!ReadFile(source, buffer, remaining < COPY_BUFFER ? (DWORD)remaining : COPY_BUFFER, &got, NULL)) { error = GetLastError(); break; }
        if (!got) { error = ERROR_INSTALL_OPEN_PACKAGE_FAILED; break; }     /* it got shorter */
        if (!WriteFile(out, buffer, got, &written, NULL) || written != got)
        {
            error = GetLastError();
            if (error == ERROR_DISK_FULL || error == ERROR_HANDLE_DISK_FULL) error = ERROR_INSTALL_OUT_OF_DISK_SPACE;
            break;
        }
        copied += got;
        InterlockedIncrement(&s->progress);
        if (appx_operation_canceled(s->operation)) { error = ERROR_INSTALL_CANCEL; break; }
        if (copied >= next_check)
        {
            /* somebody else filling the disk while we copy */
            next_check += 64 * 1024 * 1024;
            floor_for(s->staging, &free_bytes);
            if (free_bytes < floor / 2) { error = ERROR_INSTALL_OUT_OF_DISK_SPACE; break; }
        }
    }
    HeapFree(GetProcessHeap(), 0, buffer);
    if (!error && !FlushFileBuffers(out)) error = GetLastError();
    CloseHandle(out);
    if (error) return error;
    /* the one handle: deny write and delete, nothing but SYSTEM could have changed the file in between */
    s->copy_handle = CreateFileW(s->copy, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (s->copy_handle == INVALID_HANDLE_VALUE) { s->copy_handle = NULL; return GetLastError(); }
    return ERROR_SUCCESS;
}

/* ---- the signature ---- */

static BOOL signer_may_sign_code(PCCERT_CONTEXT cert);

/* The certificate itself (the same encoded certificate) is in LocalMachine\\TrustedPeople */
static BOOL in_trusted_people(PCCERT_CONTEXT cert)
{
    HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE | CERT_STORE_OPEN_EXISTING_FLAG |
                                     CERT_STORE_READONLY_FLAG, L"TrustedPeople");
    PCCERT_CONTEXT found;

    if (!store) return FALSE;
    found = CertFindCertificateInStore(store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, CERT_FIND_EXISTING, cert, NULL);
    if (found) CertFreeCertificateContext(found);
    CertCloseStore(store, 0);
    return found != NULL;
}

/* WinVerifyTrust gives one status: the override of the untrusted root must not hide another error of the chain (expired, revoked, a bad
 * signature on an intermediate). The chain's own error bits may be the untrusted root and a partial chain only, and the signer's
 * certificate must be valid in time now (review msix-10 M1). No chain context: no override. */
static BOOL chain_only_untrusted(CRYPT_PROVIDER_SGNR *signer)
{
    if (!signer->pChainContext) return FALSE;
    if (signer->pChainContext->TrustStatus.dwErrorStatus & ~(DWORD)(CERT_TRUST_IS_UNTRUSTED_ROOT | CERT_TRUST_IS_PARTIAL_CHAIN)) return FALSE;
    return CertVerifyTimeValidity(NULL, signer->pasCertChain[0].pCert->pCertInfo) == 0;
}

static DWORD verify_signature(struct stage *s, DWORD *extended)
{
    CRYPT_PROVIDER_DATA *provider;
    CRYPT_PROVIDER_SGNR *signer;
    LONG status;

    memset(&s->file_info, 0, sizeof(s->file_info));
    s->file_info.cbStruct = sizeof(s->file_info);
    s->file_info.pcwszFilePath = s->copy;
    s->file_info.hFile = s->copy_handle;
    memset(&s->trust_data, 0, sizeof(s->trust_data));
    s->trust_data.cbStruct = sizeof(s->trust_data);
    s->trust_data.dwUIChoice = WTD_UI_NONE;
    s->trust_data.fdwRevocationChecks = WTD_REVOKE_NONE;
    s->trust_data.dwUnionChoice = WTD_CHOICE_FILE;
    s->trust_data.pFile = &s->file_info;
    s->trust_data.dwStateAction = WTD_STATEACTION_VERIFY;
    s->trust_action = (GUID)WINTRUST_ACTION_GENERIC_VERIFY_V2;
    status = WinVerifyTrust(INVALID_HANDLE_VALUE, &s->trust_action, &s->trust_data);
    s->trust_open = TRUE;
    s->trust_state = s->trust_data.hWVTStateData;
    provider = s->trust_state ? WTHelperProvDataFromStateData(s->trust_state) : NULL;
    signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : NULL;
    /* a signer that is itself in the machine's Trusted People store needs no trusted root (measured P00g) */
    if (status == (LONG)CERT_E_UNTRUSTEDROOT && signer && signer->csCertChain && signer->pasCertChain[0].pCert &&
        in_trusted_people(signer->pasCertChain[0].pCert) && chain_only_untrusted(signer))
        status = 0;
    if (status != 0)
    {
        *extended = (DWORD)status;
        return ERROR_INSTALL_FAILED;
    }
    if (!signer || !signer->csCertChain || !signer->pasCertChain[0].pCert)
    {
        *extended = (DWORD)TRUST_E_NOSIGNATURE;
        return ERROR_INSTALL_FAILED;
    }
    if (!signer_may_sign_code(signer->pasCertChain[0].pCert))
    {
        *extended = (DWORD)CERT_E_WRONG_USAGE;
        return ERROR_INSTALL_FAILED;
    }
    s->signer = CertDuplicateCertificateContext(signer->pasCertChain[0].pCert);
    return ERROR_SUCCESS;
}

/* The signer must be allowed to sign code: a certificate with an extended key usage extension must name code signing (or
 * any usage); one without the extension is not restricted (the Authenticode policy; wintrust of this tree does not apply it
 * to an appx signature, row "no code signing EKU") */
static BOOL signer_may_sign_code(PCCERT_CONTEXT cert)
{
    CERT_ENHKEY_USAGE *usage;
    DWORD size = 0, i;
    BOOL ok = FALSE;

    SetLastError(0);
    if (!CertGetEnhancedKeyUsage(cert, 0, NULL, &size))
        return GetLastError() == CRYPT_E_NOT_FOUND;    /* no extension and no property: any use */
    usage = HeapAlloc(GetProcessHeap(), 0, size);
    if (!usage) return FALSE;
    SetLastError(0);
    if (CertGetEnhancedKeyUsage(cert, 0, usage, &size))
    {
        if (!usage->cUsageIdentifier) ok = GetLastError() == CRYPT_E_NOT_FOUND;
        for (i = 0; i < usage->cUsageIdentifier; i++)
            if (!strcmp(usage->rgpszUsageIdentifier[i], szOID_PKIX_KP_CODE_SIGNING) || !strcmp(usage->rgpszUsageIdentifier[i], "2.5.29.37.0"))
                ok = TRUE;
    }
    HeapFree(GetProcessHeap(), 0, usage);
    return ok;
}

/* the Publisher of the manifest is the subject of the certificate that signed the package (what is compared: publisher.h) */
static BOOL publisher_matches(const struct stage *s, PCWSTR publisher)
{
    return s->signer && appx_publisher_matches(publisher, &s->signer->pCertInfo->Subject);
}

/* ---- the worker's table ---- */

static BOOL sink_table(void *context, const struct appxrec_package *package, const struct appxrec_table *table, DWORD *error)
{
    struct stage *s = context;
    ULONGLONG floor, free_bytes;

    /* The signed manifest is parsed by the service itself and the worker's summary must be the same in every field (the tie
     * above makes the manifest the writer gets the signed one): what runs as SYSTEM comes from the service's own summary. A
     * manifest that could not be read leaves the package without privileged parts (appx_add_table). */
    if (s->tie)
    {
        struct tie_manifest parsed;
        DWORD status = appx_tie_table(s->tie, table) ? appx_tie_parse(s->tie, table, &parsed) : ERROR_INSTALL_INVALID_PACKAGE;

        if (!status)
        {
            status = appx_add_manifest(s->add, &parsed.manifest, package);
            appx_tie_manifest_free(&parsed);
        }
        if (status)
        {
            s->extended = refusal(s->caller, HRESULT_FROM_WIN32(ERROR_INSTALL_INVALID_PACKAGE));
            *error = ERROR_INSTALL_INVALID_PACKAGE;
            return FALSE;
        }
    }
    if (!publisher_matches(s, package->publisher))
    {
        /* measured: a Publisher in the reversed order or differing in the case of a value is 0x80073CF0 (open package failed) */
        s->extended = refusal(s->caller, HRESULT_FROM_WIN32(ERROR_INSTALL_OPEN_PACKAGE_FAILED));
        *error = ERROR_INSTALL_OPEN_PACKAGE_FAILED;
        return FALSE;
    }
#ifndef _WIN64
    if (package->architecture == APPXPKG_ARCH_X64)
    {
        s->extended = refusal(s->caller, HRESULT_FROM_WIN32(ERROR_INSTALL_WRONG_PROCESSOR_ARCHITECTURE));
        *error = ERROR_INSTALL_WRONG_PROCESSOR_ARCHITECTURE;
        return FALSE;
    }
#endif
    /* the files, the footprint and what must be left on the disk */
    floor = floor_for(s->staging, &free_bytes);
    if (free_bytes < floor || free_bytes - floor < table->total)
    {
        s->extended = HRESULT_FROM_WIN32(ERROR_INSTALL_OUT_OF_DISK_SPACE);
        *error = ERROR_INSTALL_OUT_OF_DISK_SPACE;
        return FALSE;
    }
    s->floor = floor;
    s->next_check = 64 * 1024 * 1024;
    /* the full and family name are computed by the library from the manifest summary (never from the worker's text), the family and
     * digest rules applied, the journal entry written and the writer started */
    if (!appx_add_table(s->add, package, table, error))
    {
        if (*error == ERROR_INSTALL_INVALID_PACKAGE) s->extended = refusal(s->caller, HRESULT_FROM_WIN32(*error));
        else s->extended = state_refusal(s->caller, *error);
        return FALSE;
    }
    return TRUE;
}

/* The files go to the writer, in table order, as they come from the worker (which checks every block against the block map
 * before it sends it). A cancel, or the disk running below half of the floor while somebody else fills it, ends the run. */
static BOOL sink_file_begin(void *context, DWORD index, DWORD *error)
{
    struct stage *s = context;

    if (appx_operation_canceled(s->operation)) { *error = ERROR_INSTALL_CANCEL; return FALSE; }
    return appx_add_file_begin(s->add, index, error);
}

static BOOL sink_data(void *context, DWORD index, const BYTE *data, DWORD length, DWORD *error)
{
    struct stage *s = context;

    if (appx_operation_canceled(s->operation)) { *error = ERROR_INSTALL_CANCEL; return FALSE; }
    if (s->tie && !appx_tie_data(s->tie, index, data, length))
    {
        /* the manifest the writer gets must be the signed one, byte for byte */
        s->extended = refusal(s->caller, HRESULT_FROM_WIN32(ERROR_INSTALL_INVALID_PACKAGE));
        *error = ERROR_INSTALL_INVALID_PACKAGE;
        return FALSE;
    }
    if (!appx_add_data(s->add, index, data, length, error)) return FALSE;
    s->written += length;
    if (s->written >= s->next_check)
    {
        ULONGLONG free_bytes;

        s->next_check += 64 * 1024 * 1024;
        floor_for(s->staging, &free_bytes);
        if (free_bytes < s->floor / 2) { *error = ERROR_INSTALL_OUT_OF_DISK_SPACE; return FALSE; }
    }
    return TRUE;
}

static BOOL sink_file_end(void *context, DWORD index, DWORD *error)
{
    struct stage *s = context;

    if (s->tie && !appx_tie_end(s->tie, index))
    {
        s->extended = refusal(s->caller, HRESULT_FROM_WIN32(ERROR_INSTALL_INVALID_PACKAGE));
        *error = ERROR_INSTALL_INVALID_PACKAGE;
        return FALSE;
    }
    return appx_add_file_end(s->add, index, error);
}

/* the digest of the verified package: SHA-256 of the service's own copy (opened deny-write, so what was verified is what is hashed).
 * DESIGN 2.2 step 4 names the signed digest blob of the signature; this is the hash of the whole signed file, the same for the same
 * file and never equal for two different ones, which is what the "same full name" rule needs. A re-signed copy of the same content is
 * refused as a different package: the conservative side. */
static BOOL hash_copy(struct stage *s, BYTE digest[32])
{
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    BYTE *buffer = HeapAlloc(GetProcessHeap(), 0, COPY_BUFFER);
    DWORD got, length = 32;
    BOOL ok = FALSE;

    if (!buffer) return FALSE;
    if (!CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) || !CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash)) goto done;
    if (SetFilePointer(s->copy_handle, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER) goto done;
    for (;;)
    {
        if (!ReadFile(s->copy_handle, buffer, COPY_BUFFER, &got, NULL)) goto done;
        if (!got) break;
        if (!CryptHashData(hash, buffer, got, 0)) goto done;
    }
    ok = CryptGetHashParam(hash, HP_HASHVAL, digest, &length, 0) && length == 32;
done:
    if (hash) CryptDestroyHash(hash);
    if (provider) CryptReleaseContext(provider, 0);
    HeapFree(GetProcessHeap(), 0, buffer);
    return ok;
}

/* the library's operation of this Add or Stage: the caller's SID (from the identification token), the digest and the signer */
static DWORD begin_add(struct stage *s)
{
    struct appx_add_input input;
    BYTE digest[32], thumb[20];
    WCHAR thumbprint[64], subject[512], *sid = NULL;
    DWORD length = sizeof(thumb), i, error;

    if (!hash_copy(s, digest)) return GetLastError() ? GetLastError() : ERROR_INSTALL_FAILED;
    if (!CertGetCertificateContextProperty(s->signer, CERT_HASH_PROP_ID, thumb, &length)) return GetLastError();
    for (i = 0; i < length; i++) _snwprintf(thumbprint + i * 2, 3, L"%02X", thumb[i]);
    /* a subject that does not fit is refused, never cut: a cut string could compare equal to another one */
    if (CertNameToStrW(X509_ASN_ENCODING, &s->signer->pCertInfo->Subject, CERT_X500_NAME_STR, NULL, 0) > _countof(subject)) return ERROR_INSTALL_INVALID_PACKAGE;
    if (!CertNameToStrW(X509_ASN_ENCODING, &s->signer->pCertInfo->Subject, CERT_X500_NAME_STR, subject, _countof(subject))) return GetLastError();
    if (!ConvertSidToStringSidW(s->caller->user, &sid)) return GetLastError();
    memset(&input, 0, sizeof(input));
    input.kind = appx_operation_kind(s->operation);
    input.sid = sid;
    input.digest = digest;
    /* 3c review M2: the signed manifest read by the service itself; the sinks refuse any other bytes for AppxManifest.xml, so what the
     * library registers is the signed manifest, and sink_table parses it and refuses a worker summary that differs from it. Without it
     * (not readable, or over 1 MB) a package with a service, firewall rules or a service capability is refused. The copy was verified
     * (WinVerifyTrust on the deny-write copy) before this operation began. */
    appx_tie_load(s->copy_handle, &s->tie);
    input.caller_administrator = s->caller->administrator;      /* the library refuses a package with a service or firewall rules to anyone else (0x80073D19) */
    input.digest_length = sizeof(digest);
    input.signer_thumbprint = thumbprint;
    input.signer_subject = subject;
    error = appx_add_begin(&s->env, appx_operation_id(s->operation), &input, &s->add);
    LocalFree(sid);
    return error;
}

/* the specific code of a refusal by the worker, as Windows shows it where that is measured (rows P08c-P08j) */
static DWORD worker_refusal(const struct appx_caller *caller, DWORD code)
{
    switch (code)
    {
    case APPXW_E_CRC: return (DWORD)HRESULT_FROM_WIN32(ERROR_INSTALL_OPEN_PACKAGE_FAILED);     /* measured P08c: the same for every caller */
    case APPXW_E_BLOCK_HASH: return caller->admin_account ? HR_BLOCK_HASH : HR_GENERIC_REFUSAL;
    case APPXPKG_E_MANIFEST_ARCHITECTURE: return refusal(caller, HRESULT_FROM_WIN32(ERROR_INSTALL_WRONG_PROCESSOR_ARCHITECTURE));
    case APPXPKG_E_MANIFEST_MIN_VERSION: return HR_MIN_VERSION;
    /* a windows.service extension without the packagedServices capability: an invalid manifest for every caller, before the elevation
     * refusal (row M36-42 S2, Windows 10 19045: 0x80080204 for a standard user and for an administrator) */
    case APPXPKG_E_MANIFEST_SERVICE_CAPABILITY: return HR_MIN_VERSION;
    case APPXPKG_E_MANIFEST_PUBLISHER_KEY: return refusal(caller, HR_MIN_VERSION);     /* 0x80080204 (invalid manifest), measured elevated */
    /* a zip entry with a content type that the block map does not list (rows A1: 0x80080205 for AddPackage and StagePackage) */
    case APPXPKG_E_TABLE_NO_FILE: return refusal(caller, HR_UNLISTED_PART);
    /* a File of the block map that no zip entry answers to, also one whose entry is not a part name (zip-name rows: 0x80080205) */
    case APPXPKG_E_TABLE_NO_ENTRY: return refusal(caller, HR_UNLISTED_PART);
    /* a content-type Override that names an entry that is not a part (zip-name rows: 0x80073CF0, the same for every caller) */
    case APPXPKG_E_NAME_RAW_ENCODING:       /* a zip name that is not UTF-8 (zip-name rows: 0x80073CF0 too) */
    case APPXPKG_E_NAME_OVERRIDE: return (DWORD)HRESULT_FROM_WIN32(ERROR_INSTALL_OPEN_PACKAGE_FAILED);
    case APPXPKG_E_MANIFEST_DEPENDENCY:
    case APPXPKG_E_MANIFEST_FRAMEWORK: return refusal(caller, HRESULT_FROM_WIN32(ERROR_INSTALL_RESOLVE_DEPENDENCY_FAILED));
    default: return refusal(caller, HRESULT_FROM_WIN32(ERROR_INSTALL_INVALID_PACKAGE));
    }
}

/* ---- the operation ---- */

static void stage_free(struct stage *s)
{
    if (s->signer) CertFreeCertificateContext(s->signer);
    if (s->trust_open)
    {
        s->trust_data.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(INVALID_HANDLE_VALUE, &s->trust_action, &s->trust_data);
    }
    if (s->add) appx_add_abort(s->add);             /* an operation that did not finish: what it made goes */
    appx_tie_free(s->tie);
    if (s->copy_handle) CloseHandle(s->copy_handle);
    if (s->copy[0]) DeleteFileW(s->copy);
}

/* ---- a probe for damaged zip data ---- */

static BOOL probe_table(void *context, const struct appxrec_package *package, const struct appxrec_table *table, DWORD *error) { return TRUE; }
static BOOL probe_begin(void *context, DWORD index, DWORD *error) { return TRUE; }
static BOOL probe_data(void *context, DWORD index, const BYTE *data, DWORD length, DWORD *error) { return TRUE; }
static BOOL probe_end(void *context, DWORD index, DWORD *error) { return TRUE; }

/* Run the worker over the copy with a sink that keeps nothing: TRUE when it refuses the package for a stale CRC */
static BOOL crc_probe(struct stage *s)
{
    struct appxhost_options options;
    struct appxhost_sink sink = { probe_table, probe_begin, probe_data, probe_end };
    struct appxrec_state *state = NULL;
    WCHAR worker[MAX_PATH];
    HANDLE self_token = NULL, worker_token = NULL;
    DWORD status, worker_extended = 0;

    GetSystemDirectoryW(worker, _countof(worker));
    wcscat(worker, L"\\appxwork.exe");
    options.worker = worker;
    options.idle_ms = APPXHOST_IDLE_MS;
    options.total_ms = APPXHOST_TOTAL_MS;
    options.memory_limit = APPXHOST_MEMORY_LIMIT;
    if (!LogonUserExExW(L"LocalService", L"NT AUTHORITY", L"", LOGON32_LOGON_SERVICE, LOGON32_PROVIDER_DEFAULT, NULL, &self_token, NULL, NULL, NULL, NULL) ||
        !appxhost_make_token(self_token, &worker_token) || !appxhost_token_is_safe(worker_token))
    {
        if (self_token) CloseHandle(self_token);
        if (worker_token) CloseHandle(worker_token);
        return FALSE;
    }
    status = appxhost_run(worker_token, s->copy_handle, &options, &sink, s, &worker_extended, &state);
    CloseHandle(worker_token);
    CloseHandle(self_token);
    if (state) appxrec_free(state);
    return status == ERROR_INSTALL_INVALID_PACKAGE && worker_extended == APPXW_E_CRC;
}

DWORD appx_stage_run(struct appx_operation *operation, DWORD *extended)
{
    struct stage s;
    struct appxhost_options options;
    struct appxhost_sink sink = { sink_table, sink_file_begin, sink_data, sink_file_end };
    struct appxrec_state *state = NULL;
    struct watchdog dog;
    WCHAR worker[MAX_PATH];
    HANDLE source = INVALID_HANDLE_VALUE, worker_token = NULL, self_token = NULL;
    DWORD error, status, worker_extended = 0;

    memset(&s, 0, sizeof(s));
    s.operation = operation;
    s.caller = appx_operation_caller(operation);
    *extended = 0;

    error = check_policy(s.caller, extended);
    if (error) return error;
    appx_operation_progress(operation, 1);
    error = appx_prepare_root(s.root, _countof(s.root), s.staging, _countof(s.staging));
    if (error == ERROR_PACKAGE_NOT_SUPPORTED_ON_FILESYSTEM) { *extended = HRESULT_FROM_WIN32(error); return error; }
    if (error) { *extended = HRESULT_FROM_WIN32(error); return ERROR_INSTALL_FAILED; }

    s.env.root = s.root;
    s.env.staging = s.staging;
    s.env.store = NULL;
    /* constants: nothing in the service (registry value, file, environment variable, RPC argument) reaches these three, which exist
     * for the tests that build their own struct appx_env */
    s.env.step_hook = NULL;
    s.env.step_context = NULL;
    s.env.test_administrators = FALSE;

    if (!watchdog_start(&dog, &s)) { watchdog_stop(&dog); *extended = HRESULT_FROM_WIN32(GetLastError()); return ERROR_INSTALL_FAILED; }
    error = open_source(&s, appx_operation_target(operation), &source);
    if (error)
    {
        watchdog_stop(&dog);
        if (error == ERROR_OPERATION_ABORTED && appx_operation_canceled(operation)) return ERROR_INSTALL_CANCEL;
        *extended = HRESULT_FROM_WIN32(error);
        return ERROR_INSTALL_OPEN_PACKAGE_FAILED;
    }
    InterlockedIncrement(&s.progress);
    error = copy_package(&s, source, appx_operation_target(operation));
    CloseHandle(source);
    watchdog_stop(&dog);
    if (error == ERROR_OPERATION_ABORTED) error = appx_operation_canceled(operation) ? ERROR_INSTALL_CANCEL : ERROR_INSTALL_OPEN_PACKAGE_FAILED;
    if (error)
    {
        *extended = HRESULT_FROM_WIN32(error);
        status = error == ERROR_INSTALL_CANCEL || error == ERROR_INSTALL_OUT_OF_DISK_SPACE ? error : ERROR_INSTALL_FAILED;
        stage_free(&s);
        return status;
    }
    appx_operation_progress(operation, 10);

    error = verify_signature(&s, extended);
    if (error)
    {
        /* a digest that does not match may be damaged zip data: Windows reads the zip first (a stale CRC is 0x80073CF0) */
        if (*extended == (DWORD)TRUST_E_BAD_DIGEST && crc_probe(&s)) *extended = worker_refusal(s.caller, APPXW_E_CRC);
        stage_free(&s);
        return error;
    }
    appx_operation_progress(operation, 20);
    if (appx_operation_canceled(operation)) { stage_free(&s); return ERROR_INSTALL_CANCEL; }
    error = begin_add(&s);
    if (error) { *extended = state_refusal(s.caller, error); stage_free(&s); return ERROR_INSTALL_FAILED; }

    GetSystemDirectoryW(worker, _countof(worker));
    wcscat(worker, L"\\appxwork.exe");
    options.worker = worker;
    options.idle_ms = APPXHOST_IDLE_MS;
    options.total_ms = APPXHOST_TOTAL_MS;
    options.memory_limit = APPXHOST_MEMORY_LIMIT;
    /* The worker's token comes from a LocalService logon (as the SCM gets the token of a service account): no Administrators group and
     * so no admin flag, a user and a logon session that are no privileged identity, BUILTIN\Users so the image opens. Not from the
     * service's own token (SYSTEM: the admin flag, the identity and the logon session of SYSTEM) and not from the caller's, which is
     * only an identification copy. (JOB_OBJECT_SECURITY_NO_ADMIN, asked by the reviewer, cannot be set: JobObjectSecurityLimitInformation is not implemented
     * on this system, and the flag governs impersonation tokens, not the worker's own.) The worker runs in the service's session (0): the caller's session is no concern of the worker. */
    if (!LogonUserExExW(L"LocalService", L"NT AUTHORITY", L"", LOGON32_LOGON_SERVICE, LOGON32_PROVIDER_DEFAULT, NULL, &self_token, NULL, NULL, NULL, NULL) ||
        !appxhost_make_token(self_token, &worker_token) || !appxhost_token_is_safe(worker_token))
    {
        *extended = HRESULT_FROM_WIN32(GetLastError());
        /* both handles on every way out: the token that was made but found unsafe is the one that leaked, once per refused stage */
        if (self_token) CloseHandle(self_token);
        if (worker_token) CloseHandle(worker_token);
        stage_free(&s);
        return ERROR_INSTALL_FAILED;
    }
    status = appxhost_run(worker_token, s.copy_handle, &options, &sink, &s, &worker_extended, &state);
    CloseHandle(worker_token);
    CloseHandle(self_token);
    if (status == ERROR_INSTALL_INVALID_PACKAGE)
    {
        if (s.extended) *extended = s.extended;      /* the sink refused (publisher, architecture, a name) */
        else *extended = worker_refusal(s.caller, worker_extended);
    }
    else if (status != ERROR_SUCCESS)
        *extended = s.extended ? s.extended : (worker_extended ? worker_extended : HRESULT_FROM_WIN32(status));
    else if (!appx_add_full_name(s.add))
    {
        *extended = (DWORD)E_FAIL;
        status = ERROR_INSTALL_FAILED;
    }
    else if (appx_operation_canceled(operation))
    {
        /* reported as a cancel during the copy is: the same status and the same extended code */
        *extended = HRESULT_FROM_WIN32(ERROR_INSTALL_CANCEL);
        status = ERROR_INSTALL_CANCEL;
    }
    else
    {
        /* Every file is written and every block was checked: the library renames the directory into the root (no replace), commits
         * the package record and ends its journal entry; for Add the caller's key goes to State 4 ("the user's own side is pending"):
         * the user side (link, protocol entries) is done by the client in the caller's own process and reported back, never by this
         * service (decision E). */
        error = appx_add_finish(s.add, ERROR_SUCCESS);
        s.add = NULL;                                       /* appx_add_finish frees the operation */
        if (error == ERROR_SUCCESS) { *extended = 0; status = ERROR_SUCCESS; }
        else
        {
            *extended = state_refusal(s.caller, error);
            status = error == ERROR_PACKAGE_ALREADY_EXISTS || error == ERROR_INSTALL_PACKAGE_DOWNGRADE || error == ERROR_PACKAGES_IN_USE ||
                     error == ERROR_INSTALL_OUT_OF_DISK_SPACE ? error : ERROR_INSTALL_FAILED;
        }
    }

    /* the library's operation ends (a no-op after appx_add_finish); then the reader's state, which the table belongs to, goes */
    if (s.add) { appx_add_abort(s.add); s.add = NULL; }
    if (state) appxrec_free(state);
    appx_operation_progress(operation, 40);
    stage_free(&s);
    return status;
}

/* ---- the service's own view of the library ---- */

/* The service's env: the root and staging made and protected, the three test constants off. FALSE: the root cannot be prepared. */
BOOL appx_service_env(struct appx_env *env, WCHAR *root, DWORD root_count, WCHAR *staging, DWORD staging_count)
{
    if (appx_prepare_root(root, root_count, staging, staging_count)) return FALSE;
    memset(env, 0, sizeof(*env));
    env->root = root;
    env->staging = staging;
    return TRUE;
}
