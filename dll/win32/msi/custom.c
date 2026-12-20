/*
 * Custom Action processing for the Microsoft Installer (msi.dll)
 *
 * Copyright 2005 Aric Stewart for CodeWeavers
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#define COBJMACROS

#include <stdarg.h>
#include <stdio.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winsvc.h"
#include "msidefs.h"
#include "winuser.h"
#include "objbase.h"
#include "oleauto.h"

#include "msipriv.h"
#include "winemsi.h"
#include "wine/asm.h"
#include "wine/debug.h"
#include "wine/exception.h"

#ifdef __REACTOS__
#undef WIN32_NO_STATUS
#include <psdk/ntstatus.h>
#include <ndk/mmfuncs.h>
#include "resource.h"
#include "sddl.h"
#include <reactos/msilaunch.h>
#endif

WINE_DEFAULT_DEBUG_CHANNEL(msi);

#define CUSTOM_ACTION_TYPE_MASK 0x3F

struct running_action
{
    struct list entry;
    HANDLE handle;
    BOOL   process;
    LPWSTR name;
};

typedef UINT (WINAPI *MsiCustomActionEntryPoint)( MSIHANDLE );

static CRITICAL_SECTION custom_action_cs;
static CRITICAL_SECTION_DEBUG custom_action_cs_debug =
{
    0, 0, &custom_action_cs,
    { &custom_action_cs_debug.ProcessLocksList,
      &custom_action_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": custom_action_cs") }
};
static CRITICAL_SECTION custom_action_cs = { &custom_action_cs_debug, -1, 0, 0, 0, 0 };

static struct list pending_custom_actions = LIST_INIT( pending_custom_actions );

void  __RPC_FAR * __RPC_USER MIDL_user_allocate(SIZE_T len)
{
    return malloc(len);
}

void __RPC_USER MIDL_user_free(void __RPC_FAR * ptr)
{
    free(ptr);
}

LONG WINAPI rpc_filter(EXCEPTION_POINTERS *eptr)
{
    return I_RpcExceptionFilter(eptr->ExceptionRecord->ExceptionCode);
}

UINT msi_schedule_action( MSIPACKAGE *package, UINT script, const WCHAR *action )
{
    UINT count;
    WCHAR **newbuf = NULL;

    if (script >= SCRIPT_MAX)
    {
        FIXME("Unknown script requested %u\n", script);
        return ERROR_FUNCTION_FAILED;
    }
    TRACE("Scheduling action %s in script %u\n", debugstr_w(action), script);

    count = package->script_actions_count[script];
    package->script_actions_count[script]++;
    if (count != 0) newbuf = realloc( package->script_actions[script],
                                      package->script_actions_count[script] * sizeof(WCHAR *) );
    else newbuf = malloc( sizeof(WCHAR *) );

    newbuf[count] = wcsdup( action );
    package->script_actions[script] = newbuf;
    return ERROR_SUCCESS;
}

UINT msi_register_unique_action( MSIPACKAGE *package, const WCHAR *action )
{
    UINT count;
    WCHAR **newbuf = NULL;

    TRACE("Registering %s as unique action\n", debugstr_w(action));

    count = package->unique_actions_count;
    package->unique_actions_count++;
    if (count != 0) newbuf = realloc( package->unique_actions,
                                      package->unique_actions_count * sizeof(WCHAR *) );
    else newbuf = malloc( sizeof(WCHAR *) );

    newbuf[count] = wcsdup( action );
    package->unique_actions = newbuf;
    return ERROR_SUCCESS;
}

BOOL msi_action_is_unique( const MSIPACKAGE *package, const WCHAR *action )
{
    UINT i;

    for (i = 0; i < package->unique_actions_count; i++)
    {
        if (!wcscmp( package->unique_actions[i], action )) return TRUE;
    }
    return FALSE;
}

static BOOL check_execution_scheduling_options(MSIPACKAGE *package, LPCWSTR action, UINT options)
{
    if ((options & msidbCustomActionTypeClientRepeat) ==
            msidbCustomActionTypeClientRepeat)
    {
        if (!(package->InWhatSequence & SEQUENCE_UI &&
            package->InWhatSequence & SEQUENCE_EXEC))
        {
            TRACE("Skipping action due to dbCustomActionTypeClientRepeat option.\n");
            return FALSE;
        }
    }
    else if (options & msidbCustomActionTypeFirstSequence)
    {
        if (package->InWhatSequence & SEQUENCE_UI &&
            package->InWhatSequence & SEQUENCE_EXEC )
        {
            TRACE("Skipping action due to msidbCustomActionTypeFirstSequence option.\n");
            return FALSE;
        }
    }
    else if (options & msidbCustomActionTypeOncePerProcess)
    {
        if (msi_action_is_unique(package, action))
        {
            TRACE("Skipping action due to msidbCustomActionTypeOncePerProcess option.\n");
            return FALSE;
        }
        else
            msi_register_unique_action(package, action);
    }

    return TRUE;
}

/* stores the following properties before the action:
 *
 *    [CustomActionData<=>UserSID<=>ProductCode]Action
 */
static WCHAR *get_deferred_action(const WCHAR *action, const WCHAR *actiondata, const WCHAR *usersid,
                                  const WCHAR *prodcode)
{
    LPWSTR deferred;
    DWORD len;

    if (!actiondata)
        return wcsdup(action);

    len = lstrlenW(action) + lstrlenW(actiondata) +
          lstrlenW(usersid) + lstrlenW(prodcode) +
          lstrlenW(L"[%s<=>%s<=>%s]%s") - 7;
    deferred = malloc(len * sizeof(WCHAR));

    swprintf(deferred, len, L"[%s<=>%s<=>%s]%s", actiondata, usersid, prodcode, action);
    return deferred;
}

static void set_deferred_action_props( MSIPACKAGE *package, const WCHAR *deferred_data )
{
    const WCHAR *end, *beg = deferred_data + 1;

    end = wcsstr(beg, L"<=>");
    msi_set_property( package->db, L"CustomActionData", beg, end - beg );
    beg = end + 3;

    end = wcsstr(beg, L"<=>");
    msi_set_property( package->db, L"UserSID", beg, end - beg );
    beg = end + 3;

    end = wcschr(beg, ']');
    msi_set_property( package->db, L"ProductCode", beg, end - beg );
}

WCHAR *msi_create_temp_file( MSIDATABASE *db )
{
    WCHAR *ret;

    if (!db->tempfolder)
    {
        WCHAR tmp[MAX_PATH];
        DWORD len = ARRAY_SIZE( tmp );

        if (msi_get_property( db, L"TempFolder", tmp, &len ) ||
            GetFileAttributesW( tmp ) != FILE_ATTRIBUTE_DIRECTORY)
        {
            GetTempPathW( MAX_PATH, tmp );
        }
        if (!(db->tempfolder = wcsdup( tmp ))) return NULL;
    }

    if ((ret = malloc( (wcslen( db->tempfolder ) + 20) * sizeof(WCHAR) )))
    {
        if (!GetTempFileNameW( db->tempfolder, L"msi", 0, ret ))
        {
            free( ret );
            return NULL;
        }
    }

    return ret;
}

static MSIBINARY *create_temp_binary(MSIPACKAGE *package, LPCWSTR source)
{
    MSIRECORD *row;
    MSIBINARY *binary = NULL;
    HANDLE file;
    CHAR buffer[1024];
    WCHAR *tmpfile;
    DWORD sz, write;
    UINT r;

    if (!(tmpfile = msi_create_temp_file( package->db ))) return NULL;

    if (!(row = MSI_QueryGetRecord( package->db, L"SELECT * FROM `Binary` WHERE `Name` = '%s'", source ))) goto error;
    if (!(binary = calloc( 1, sizeof(MSIBINARY) ))) goto error;

    file = CreateFileW( tmpfile, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL );
    if (file == INVALID_HANDLE_VALUE) goto error;

    do
    {
        sz = sizeof(buffer);
        r = MSI_RecordReadStream( row, 2, buffer, &sz );
        if (r != ERROR_SUCCESS)
        {
            ERR("Failed to get stream\n");
            break;
        }
        WriteFile( file, buffer, sz, &write, NULL );
    } while (sz == sizeof buffer);

    CloseHandle( file );
    if (r != ERROR_SUCCESS) goto error;

    binary->source = wcsdup( source );
    binary->tmpfile = tmpfile;
    list_add_tail( &package->binaries, &binary->entry );

    msiobj_release( &row->hdr );
    return binary;

error:
    if (row) msiobj_release( &row->hdr );
    DeleteFileW( tmpfile );
    free( tmpfile );
    free( binary );
    return NULL;
}

static MSIBINARY *get_temp_binary(MSIPACKAGE *package, LPCWSTR source)
{
    MSIBINARY *binary;

    LIST_FOR_EACH_ENTRY( binary, &package->binaries, MSIBINARY, entry )
    {
        if (!wcscmp( binary->source, source ))
            return binary;
    }

    return create_temp_binary(package, source);
}

static void file_running_action(MSIPACKAGE* package, HANDLE Handle,
                                BOOL process, LPCWSTR name)
{
    struct running_action *action;

    action = malloc( sizeof(*action) );

    action->handle = Handle;
    action->process = process;
    action->name = wcsdup(name);

    list_add_tail( &package->RunningActions, &action->entry );
}

static UINT custom_get_process_return( HANDLE process )
{
    DWORD rc = 0;

    GetExitCodeProcess( process, &rc );
    TRACE( "exit code is %lu\n", rc );
    if (rc != 0)
        return ERROR_INSTALL_FAILURE; /* Windows: an exe action that exits non-zero fails the install (1722, 1603) */
    return ERROR_SUCCESS;
}

static UINT custom_get_thread_return( MSIPACKAGE *package, HANDLE thread )
{
    DWORD rc = 0;

    GetExitCodeThread( thread, &rc );

    switch (rc)
    {
    case ERROR_FUNCTION_NOT_CALLED:
    case ERROR_SUCCESS:
    case ERROR_INSTALL_USEREXIT:
    case ERROR_INSTALL_FAILURE:
        return rc;
    case ERROR_NO_MORE_ITEMS:
        return ERROR_SUCCESS;
    case ERROR_INSTALL_SUSPEND:
        ACTION_ForceReboot( package );
        return ERROR_SUCCESS;
    default:
        ERR( "invalid Return Code %lu\n", rc );
        return ERROR_INSTALL_FAILURE;
    }
}

static UINT wait_process_handle(MSIPACKAGE* package, UINT type,
                           HANDLE ProcessHandle, LPCWSTR name)
{
    UINT rc = ERROR_SUCCESS;

    if (!(type & msidbCustomActionTypeAsync))
    {
        TRACE("waiting for %s\n", debugstr_w(name));

        msi_dialog_check_messages(ProcessHandle);

        if (!(type & msidbCustomActionTypeContinue))
            rc = custom_get_process_return(ProcessHandle);

        CloseHandle(ProcessHandle);
    }
    else
    {
        TRACE("%s running in background\n", debugstr_w(name));

        if (!(type & msidbCustomActionTypeContinue))
            file_running_action(package, ProcessHandle, TRUE, name);
        else
            CloseHandle(ProcessHandle);
    }

    return rc;
}

typedef struct
{
    struct list entry;
    MSIPACKAGE *package;
    LPWSTR source;
    LPWSTR target;
    HANDLE handle;
    LPWSTR action;
    INT type;
    GUID guid;
    DWORD arch;
    BOOL system;    /* served by the custom action server that the Installer service started as LocalSystem */
    MSIHANDLE hinst; /* the handle of the package the server got for the action, 0 once the server closed it */
} custom_action_info;

static void free_custom_action_data( custom_action_info *info )
{
    EnterCriticalSection( &custom_action_cs );

    list_remove( &info->entry );
    if (info->handle)
        CloseHandle( info->handle );
    free( info->action );
    free( info->source );
    free( info->target );
    msiobj_release( &info->package->hdr );
    free( info );

    LeaveCriticalSection( &custom_action_cs );
}

static UINT wait_thread_handle( custom_action_info *info )
{
    UINT rc = ERROR_SUCCESS;

    if (!(info->type & msidbCustomActionTypeAsync))
    {
        TRACE("waiting for %s\n", debugstr_w( info->action ));

        msi_dialog_check_messages( info->handle );

        if (!(info->type & msidbCustomActionTypeContinue))
            rc = custom_get_thread_return( info->package, info->handle );

        free_custom_action_data( info );
    }
    else
    {
        TRACE("%s running in background\n", debugstr_w( info->action ));
    }

    return rc;
}

static custom_action_info *find_action_by_guid( const GUID *guid )
{
    custom_action_info *info;
    BOOL found = FALSE;

    EnterCriticalSection( &custom_action_cs );

    LIST_FOR_EACH_ENTRY( info, &pending_custom_actions, custom_action_info, entry )
    {
        if (IsEqualGUID( &info->guid, guid ))
        {
            found = TRUE;
            break;
        }
    }

    LeaveCriticalSection( &custom_action_cs );

    if (!found)
        return NULL;

    return info;
}

static void handle_msi_break( const WCHAR *action )
{
    const WCHAR fmt[] = L"To debug your custom action, attach your debugger to process %u (0x%x) and press OK";
    WCHAR val[MAX_PATH], msg[100];

    if (!GetEnvironmentVariableW( L"MsiBreak", val, MAX_PATH ) || wcscmp( val, action )) return;

    swprintf( msg, ARRAY_SIZE(msg), fmt, GetCurrentProcessId(), GetCurrentProcessId() );
    MessageBoxW( NULL, msg, L"Windows Installer", MB_OK );
    DebugBreak();
}

#if defined __i386__ && defined _MSC_VER
__declspec(naked) UINT custom_proc_wrapper(MsiCustomActionEntryPoint entry, MSIHANDLE hinst)
{
    __asm
    {
        push ebp
        mov ebp, esp
        sub esp, 4
        push [ebp+12]
        call [ebp+8]
        leave
        ret
    }
}
#elif defined __i386__ && defined __GNUC__
/* wrapper for apps that don't declare the thread function correctly */
extern UINT custom_proc_wrapper( MsiCustomActionEntryPoint entry, MSIHANDLE hinst );
__ASM_GLOBAL_FUNC(custom_proc_wrapper,
                  "pushl %ebp\n\t"
                  __ASM_CFI(".cfi_adjust_cfa_offset 4\n\t")
                  __ASM_CFI(".cfi_rel_offset %ebp,0\n\t")
                  "movl %esp,%ebp\n\t"
                  __ASM_CFI(".cfi_def_cfa_register %ebp\n\t")
                  "subl $4,%esp\n\t"
                  "pushl 12(%ebp)\n\t"
                  "call *8(%ebp)\n\t"
                  "leave\n\t"
                  __ASM_CFI(".cfi_def_cfa %esp,4\n\t")
                  __ASM_CFI(".cfi_same_value %ebp\n\t")
                  "ret" )
#else
static UINT custom_proc_wrapper( MsiCustomActionEntryPoint entry, MSIHANDLE hinst )
{
    return entry(hinst);
}
#endif

UINT CDECL __wine_msi_call_dll_function(DWORD client_pid, const GUID *guid)
{
    MsiCustomActionEntryPoint fn;
    MSIHANDLE remote_package = 0;
    RPC_WSTR binding_str;
    MSIHANDLE hPackage;
    RPC_STATUS status;
    WCHAR *dll = NULL, *action = NULL;
    LPSTR proc = NULL;
    HANDLE hModule;
    INT type;
    UINT r;

    TRACE("%s\n", debugstr_guid( guid ));

    if (!rpc_handle)
    {
        WCHAR endpoint[12];

        swprintf(endpoint, ARRAY_SIZE(endpoint), L"msi%x", client_pid);
        status = RpcStringBindingComposeW(NULL, (WCHAR *)L"ncalrpc", NULL, endpoint, NULL, &binding_str);
        if (status != RPC_S_OK)
        {
            ERR("RpcStringBindingCompose failed: %#lx\n", status);
            return status;
        }
        status = RpcBindingFromStringBindingW(binding_str, &rpc_handle);
        if (status != RPC_S_OK)
        {
            ERR("RpcBindingFromStringBinding failed: %#lx\n", status);
            return status;
        }
        RpcStringFreeW(&binding_str);
    }

    r = remote_GetActionInfo(guid, &action, &type, &dll, &proc, &remote_package);
    if (r != ERROR_SUCCESS)
        return r;

    hPackage = alloc_msi_remote_handle( remote_package );
#ifdef __REACTOS__
    if (hPackage) msi_in_custom_action_process = TRUE;
#endif
    if (!hPackage)
    {
        ERR( "failed to create handle for %#lx\n", remote_package );
        midl_user_free( action );
        midl_user_free( dll );
        midl_user_free( proc );
        return ERROR_INSTALL_FAILURE;
    }

    hModule = LoadLibraryW( dll );
    if (!hModule)
    {
        ERR( "failed to load dll %s (%lu)\n", debugstr_w( dll ), GetLastError() );
        midl_user_free( action );
        midl_user_free( dll );
        midl_user_free( proc );
        MsiCloseHandle( hPackage );
        return ERROR_SUCCESS;
    }

    fn = (MsiCustomActionEntryPoint) GetProcAddress( hModule, proc );
    if (!fn) WARN( "GetProcAddress(%s) failed\n", debugstr_a(proc) );
    else
    {
        handle_msi_break(action);

        __TRY
        {
            r = custom_proc_wrapper( fn, hPackage );
        }
        __EXCEPT_PAGE_FAULT
        {
            ERR( "Custom action (%s:%s) caused a page fault: %#lx\n",
                 debugstr_w(dll), debugstr_a(proc), GetExceptionCode() );
            r = ERROR_SUCCESS;
        }
        __ENDTRY;
    }

    FreeLibrary(hModule);

    midl_user_free(action);
    midl_user_free(dll);
    midl_user_free(proc);

    MsiCloseAllHandles();
    return r;
}

static HANDLE get_admin_token(void)
{
    TOKEN_ELEVATION_TYPE type;
    TOKEN_LINKED_TOKEN linked;
    DWORD size;

#ifdef __REACTOS__
#ifndef GetCurrentThreadEffectiveToken
#define GetCurrentProcessToken() ((HANDLE)~(ULONG_PTR)3)
#define GetCurrentThreadEffectiveToken() GetCurrentProcessToken()
#endif
#endif

    if (!GetTokenInformation(GetCurrentThreadEffectiveToken(), TokenElevationType, &type, sizeof(type), &size)
            || type == TokenElevationTypeFull)
        return NULL;

    if (!GetTokenInformation(GetCurrentThreadEffectiveToken(), TokenLinkedToken, &linked, sizeof(linked), &size))
        return NULL;
    return linked.LinkedToken;
}

#ifdef __REACTOS__

/* A deferred action marked "no impersonation" is run by the Installer service as LocalSystem on Windows, not as the
 * user who started the installation. msi.dll runs in the process of that user, so for an elevated administrator
 * the program is started through the Installer service (msiexec /V, LocalSystem; see msilaunch.h). LocalSystem runs
 * the action itself; anyone else (the service would refuse them) keeps running it under their own token, as before. */
static BOOL custom_action_runs_as_system(INT type)
{
    return (type & msidbCustomActionTypeInScript) && (type & msidbCustomActionTypeNoImpersonate);
}

enum system_caller
{
    SYSTEM_CALLER_OTHER,    /* runs the action under its own token */
    SYSTEM_CALLER_ADMIN,    /* an elevated administrator: through the Installer service, or not at all */
    SYSTEM_CALLER_SYSTEM,   /* LocalSystem already */
};

/* Who is asking, by the same rules the Installer service applies (MsiLaunchCheckToken in msiexec's service.c) */
static enum system_caller get_system_caller(void)
{
    HANDLE token;
    enum system_caller ret = SYSTEM_CALLER_OTHER;
    union { TOKEN_USER user; TOKEN_MANDATORY_LABEL label; BYTE buffer[128]; } info;
    TOKEN_ELEVATION elevation;
    DWORD size, appcontainer = 0, rid;
    PSID sid;
    BOOL member = FALSE;
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token) &&
        !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return SYSTEM_CALLER_OTHER;

    if (GetTokenInformation(token, TokenUser, &info, sizeof(info), &size) && IsWellKnownSid(info.user.User.Sid, WinLocalSystemSid))
        ret = SYSTEM_CALLER_SYSTEM;
    else if (GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) && elevation.TokenIsElevated &&
             GetTokenInformation(token, TokenIntegrityLevel, &info, sizeof(info), &size) &&
             *GetSidSubAuthorityCount(info.label.Label.Sid) &&
             (rid = *GetSidSubAuthority(info.label.Label.Sid, *GetSidSubAuthorityCount(info.label.Label.Sid) - 1)) >= SECURITY_MANDATORY_HIGH_RID &&
             !IsTokenRestricted(token) &&
             (!GetTokenInformation(token, 29 /* TokenIsAppContainer */, &appcontainer, sizeof(appcontainer), &size) || !appcontainer) &&
             AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &sid))
    {
        if (CheckTokenMembership(NULL, sid, &member) && member)
            ret = SYSTEM_CALLER_ADMIN;
        FreeSid(sid);
    }
    CloseHandle(token);
    TRACE("caller %d\n", ret);
    return ret;
}

/* Starts the Installer service if needed; returns its process id, 0 when it does not run */
static DWORD start_installer_service(void)
{
    SC_HANDLE scm, service;
    SERVICE_STATUS_PROCESS status;
    DWORD size, i, pid = 0;

    if (!(scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT)))
        return 0;
    if ((service = OpenServiceW(scm, L"MSIServer", SERVICE_START | SERVICE_QUERY_STATUS)))
    {
        if (StartServiceW(service, 0, NULL) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING)
        {
            for (i = 0; i < 100; i++)
            {
                if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &size))
                    break;
                if (status.dwCurrentState == SERVICE_RUNNING)
                {
                    pid = status.dwProcessId;
                    break;
                }
                if (status.dwCurrentState == SERVICE_STOPPED)
                {
                    ERR("the Installer service stopped (exit code %lu)\n", status.dwWin32ExitCode);
                    break;
                }
                Sleep(100);
            }
        }
        else
            ERR("the Installer service cannot be started: %lu\n", GetLastError());
        CloseServiceHandle(service);
    }
    CloseServiceHandle(scm);
    return pid;
}

/* Starts a program through the Installer service. On success (0) *process is a handle to it (all access). */
static DWORD launch_through_installer_service(DWORD kind, DWORD arch, const WCHAR *app, const WCHAR *cmd,
                                               const WCHAR *dir, HANDLE *process, DWORD *process_id)
{
    MSI_LAUNCH_REQUEST *req;
    MSI_LAUNCH_REPLY reply;
    DWORD a = app ? lstrlenW(app) + 1 : 0, c = cmd ? lstrlenW(cmd) + 1 : 0, d = dir ? lstrlenW(dir) + 1 : 0;
    DWORD size, mode = PIPE_READMODE_MESSAGE, i, err = ERROR_SERVICE_NOT_ACTIVE, service_pid, server_pid = 0;
    HANDLE pipe = INVALID_HANDLE_VALUE, handle;

    WCHAR *strings;

    if (a > MSI_LAUNCH_MAX_STRING || c > MSI_LAUNCH_MAX_STRING || d > MSI_LAUNCH_MAX_STRING)
        return ERROR_INVALID_PARAMETER;
    if (!(req = calloc(1, sizeof(*req) + (a + c + d) * sizeof(WCHAR))))
        return ERROR_OUTOFMEMORY;
    req->Magic = MSI_LAUNCH_MAGIC;
    req->Kind = kind;
    req->ClientPid = GetCurrentProcessId();
    req->Arch = arch;
    req->ApplicationChars = a;
    req->CommandLineChars = c;
    req->DirectoryChars = d;
    strings = (WCHAR *)(req + 1);
    if (a) memcpy(strings, app, a * sizeof(WCHAR));
    if (c) memcpy(strings + a, cmd, c * sizeof(WCHAR));
    if (d) memcpy(strings + a + c, dir, d * sizeof(WCHAR));

    if (!(service_pid = start_installer_service()))
        goto done;

    /* The service creates its pipe a moment after it reports running. Identification is all the service needs: it
     * only queries the token (measured: msi_apitest NoImpersonateAction passes with it). */
    for (i = 0; i < 50; i++)
    {
        pipe = CreateFileW(MSI_LAUNCH_PIPE_NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                           SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (pipe != INVALID_HANDLE_VALUE) break;
        err = GetLastError();
        if (err == ERROR_PIPE_BUSY) WaitNamedPipeW(MSI_LAUNCH_PIPE_NAME, 2000);
        else if (err == ERROR_FILE_NOT_FOUND) Sleep(100);
        else break;
    }
    if (pipe == INVALID_HANDLE_VALUE)
    {
        ERR("the Installer service cannot be reached: %lu\n", err);
        goto done;
    }

    /* Whoever made the name first serves it: talk only to the Installer service (the process the service manager
     * started), checked again after the connection in case the service restarted meanwhile */
    if (!GetNamedPipeServerProcessId(pipe, &server_pid) || server_pid != service_pid ||
        start_installer_service() != service_pid)
    {
        ERR("the launch pipe is served by process %lu, not by the Installer service (%lu)\n", server_pid, service_pid);
        err = ERROR_ACCESS_DENIED;
        goto done;
    }

    if (!SetNamedPipeHandleState(pipe, &mode, NULL, NULL) ||
        !WriteFile(pipe, req, sizeof(*req) + (a + c + d) * sizeof(WCHAR), &size, NULL) ||
        !ReadFile(pipe, &reply, sizeof(reply), &size, NULL) || size != sizeof(reply) ||
        reply.Magic != MSI_LAUNCH_MAGIC)
    {
        err = GetLastError();
        ERR("the Installer service did not answer: %lu\n", err);
        if (!err) err = ERROR_INVALID_DATA;
        goto done;
    }
    if (reply.Error)
    {
        err = reply.Error;
        ERR("the Installer service refused or failed the request: %lu\n", err);
        goto done;
    }

    /* the reply's handle: a process handle of this process, for the process the reply names. Anything else is not
     * used, and not closed either (the value may be a handle of ours that something else owns). */
    handle = (HANDLE)(ULONG_PTR)reply.ProcessHandle;
    if (!reply.ProcessId || (ULONG64)(ULONG_PTR)handle != reply.ProcessHandle || GetProcessId(handle) != reply.ProcessId)
    {
        ERR("the reply of the Installer service names process %lu and a handle that is not it\n", reply.ProcessId);
        err = ERROR_INVALID_DATA;
        goto done;
    }
    *process = handle;
    if (process_id) *process_id = reply.ProcessId;
    err = ERROR_SUCCESS;

done:
    if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
    free(req);
    return err;
}

/* The descriptor of a custom action server pipe: LocalSystem and the user of this process may open it (the server
 * runs as one of them), with the rights of a client only (no FILE_CREATE_PIPE_INSTANCE = FILE_APPEND_DATA) */
static DWORD custom_server_pipe_descriptor(PSECURITY_DESCRIPTOR *sd)
{
    union { TOKEN_USER user; BYTE buffer[128]; } info;
    WCHAR *sid = NULL, sddl[160];
    HANDLE token;
    DWORD size, err = ERROR_SUCCESS;

    *sd = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return GetLastError();
    if (!GetTokenInformation(token, TokenUser, &info, sizeof(info), &size) || !ConvertSidToStringSidW(info.user.User.Sid, &sid))
        err = GetLastError();
    CloseHandle(token);
    if (err) return err;
    swprintf(sddl, ARRAY_SIZE(sddl), L"D:P(A;;0x12019b;;;SY)(A;;0x12019b;;;%s)", sid);
    LocalFree(sid);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, sd, NULL))
        return GetLastError();
    return ERROR_SUCCESS;
}

/* The full path of the program a command line starts, found as CreateProcessW finds it when it is given no
 * application name: the quoted first token, or else the shortest run of space-separated tokens that names a file;
 * ".exe" is added to a name without an extension. Returns a malloc'ed path or NULL. */
static WCHAR *resolve_command_application( const WCHAR *cmdline )
{
    WCHAR *name, *path, *end;
    const WCHAR *start;
    DWORD len, attributes;
    BOOL quoted;

    if (!cmdline) return NULL;
    while (*cmdline == ' ' || *cmdline == '\t') cmdline++;
    quoted = (*cmdline == '"');
    start = quoted ? cmdline + 1 : cmdline;
    if (!(name = wcsdup( start ))) return NULL;
    if (!(path = malloc( MAX_PATH * sizeof(WCHAR) ))) { free( name ); return NULL; }

    if (quoted)
    {
        if ((end = wcschr( name, '"' ))) *end = 0;
        end = NULL;
    }
    else
        end = name;
    for (;;)
    {
        WCHAR saved = 0;

        if (end)
        {
            /* the next candidate ends at the next blank */
            while (*end && *end != ' ' && *end != '\t') end++;
            saved = *end;
            *end = 0;
        }
        len = SearchPathW( NULL, name, L".exe", MAX_PATH, path, NULL );
        if (len && len < MAX_PATH && (attributes = GetFileAttributesW( path )) != INVALID_FILE_ATTRIBUTES &&
            !(attributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            free( name );
            return path;
        }
        if (!end || !saved) break;
        *end++ = saved;
    }
    free( name );
    free( path );
    return NULL;
}

/*
 * Who may call this process's IWineMsiRemote interface (the endpoint msi<pid>, whose pipe everyone may open): only its
 * own custom action servers, while they run. Without this check any local program could drive the installation of
 * the user who runs it (read and set properties, run actions) through the handles the servers use.
 */
static HANDLE custom_servers[32];
static CRITICAL_SECTION custom_servers_cs;
static CRITICAL_SECTION_DEBUG custom_servers_cs_debug =
{
    0, 0, &custom_servers_cs,
    { &custom_servers_cs_debug.ProcessLocksList, &custom_servers_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": custom_servers_cs") }
};
static CRITICAL_SECTION custom_servers_cs = { &custom_servers_cs_debug, -1, 0, 0, 0, 0 };

static BOOL custom_server_remember(HANDLE process)
{
    BOOL ret = FALSE;
    DWORD i;

    EnterCriticalSection(&custom_servers_cs);
    for (i = 0; i < ARRAY_SIZE(custom_servers) && !ret; i++)
    {
        if (!custom_servers[i])
        {
            custom_servers[i] = process;
            ret = TRUE;
        }
    }
    LeaveCriticalSection(&custom_servers_cs);
    return ret;
}

static void custom_server_forget(HANDLE process)
{
    DWORD i;

    EnterCriticalSection(&custom_servers_cs);
    for (i = 0; i < ARRAY_SIZE(custom_servers); i++)
        if (custom_servers[i] == process) custom_servers[i] = NULL;
    LeaveCriticalSection(&custom_servers_cs);
}

/* The interface security callback: the caller's process must be one of the running servers (a process id of a
 * server that has ended may be another process's by now) */
static RPC_STATUS CALLBACK custom_remote_callback(RPC_IF_HANDLE iface, void *context)
{
    ULONG pid = 0;
    BOOL allowed = FALSE;
    DWORD i;

    if (I_RpcBindingInqLocalClientPID(context, &pid) != RPC_S_OK || !pid)
        return RPC_S_ACCESS_DENIED;
    EnterCriticalSection(&custom_servers_cs);
    for (i = 0; i < ARRAY_SIZE(custom_servers) && !allowed; i++)
    {
        allowed = custom_servers[i] && GetProcessId(custom_servers[i]) == pid &&
                  WaitForSingleObject(custom_servers[i], 0) == WAIT_TIMEOUT;
    }
    LeaveCriticalSection(&custom_servers_cs);
    if (!allowed) WARN("refused a call of process %lu, not a custom action server of this process\n", pid);
    return allowed ? RPC_S_OK : RPC_S_ACCESS_DENIED;
}

struct connect_guard
{
    HANDLE process;     /* the server */
    HANDLE done;        /* set when ConnectNamedPipe() returned */
    const WCHAR *name;
};

/* When the server ends without connecting (or does not connect within five minutes), connect to the pipe from here
 * so that ConnectNamedPipe() returns; the client process id check then refuses the connection */
static DWORD WINAPI custom_connect_guard(void *arg)
{
    struct connect_guard *guard = arg;
    HANDLE wait[2] = { guard->done, guard->process }, client;

    if (WaitForMultipleObjects(2, wait, FALSE, 300000) != WAIT_OBJECT_0)
    {
        client = CreateFileW(guard->name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                             SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, NULL);
        if (client != INVALID_HANDLE_VALUE) CloseHandle(client);
    }
    return 0;
}

#endif /* __REACTOS__ */

static DWORD custom_start_server(MSIPACKAGE *package, DWORD arch, BOOL system)
{
    WCHAR path[MAX_PATH], cmdline[MAX_PATH + 23];
#ifdef __REACTOS__
    WCHAR cur_dir[MAX_PATH];
#else
    const WCHAR *cur_dir = NULL;
#endif
    PROCESS_INFORMATION pi = {0};
    STARTUPINFOW si = {0};
#ifdef __REACTOS__
    WCHAR buffer[40];
#else
    WCHAR buffer[24];
#endif
    HANDLE token;
    void *cookie;
    HANDLE pipe;
    BOOL started = FALSE;
    HANDLE *server_process, *server_pipe;

#ifdef __REACTOS__
    if (system)
    {
        server_process = (arch == SCS_32BIT_BINARY) ? &package->custom_server_32_system_process : &package->custom_server_64_system_process;
        server_pipe = (arch == SCS_32BIT_BINARY) ? &package->custom_server_32_system_pipe : &package->custom_server_64_system_pipe;
    }
    else
#endif
    {
        server_process = (arch == SCS_32BIT_BINARY) ? &package->custom_server_32_process : &package->custom_server_64_process;
        server_pipe = (arch == SCS_32BIT_BINARY) ? &package->custom_server_32_pipe : &package->custom_server_64_pipe;
    }
#ifdef __REACTOS__
    if (*server_process)
    {
        if (WaitForSingleObject(*server_process, 0) == WAIT_TIMEOUT)
            return ERROR_SUCCESS;

        /* The server has ended (an action ended the process, or crashed it). Its pipe is closed: the next action
         * would find it so and not run. Replace the server. A client thread reads the handles under the same lock,
         * so none uses the old ones afterwards. */
        WARN("the %d-bit custom action server has ended, starting a new one\n", arch == SCS_32BIT_BINARY ? 32 : 64);
        EnterCriticalSection(&custom_action_cs);
        custom_server_forget(*server_process);
        CloseHandle(*server_process);
        CloseHandle(*server_pipe);
        *server_process = NULL;
        *server_pipe = NULL;
        LeaveCriticalSection(&custom_action_cs);
    }
#else
    if (*server_process)
        return ERROR_SUCCESS;
#endif

#ifdef __REACTOS__
    swprintf(buffer, ARRAY_SIZE(buffer), L"\\\\.\\pipe\\msica_%x_%d%s",
             GetCurrentProcessId(), arch == SCS_32BIT_BINARY ? 32 : 64, system ? L"_s" : L"");
    /* The name is predictable: the pipe must be new (whoever made it first would receive the server, LocalSystem for
     * the "_s" one), and only LocalSystem and this user may open it; nobody may add an instance */
    {
        SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
        DWORD err;

        if ((err = custom_server_pipe_descriptor(&sa.lpSecurityDescriptor)))
        {
            ERR("no descriptor for the custom action server pipe: %lu\n", err);
            return err;
        }
        pipe = CreateNamedPipeW(buffer, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE, 0, 1, sizeof(DWORD64),
            sizeof(GUID), 0, &sa);
        err = GetLastError();
        LocalFree(sa.lpSecurityDescriptor);
        if (pipe == INVALID_HANDLE_VALUE)
        {
            ERR("failed to create custom action client pipe %s: %lu\n", debugstr_w(buffer), err);
            return err;
        }
    }
#else
    swprintf(buffer, ARRAY_SIZE(buffer), L"\\\\.\\pipe\\msica_%x_%d",
             GetCurrentProcessId(), arch == SCS_32BIT_BINARY ? 32 : 64);
    pipe = CreateNamedPipeW(buffer, PIPE_ACCESS_DUPLEX, 0, 1, sizeof(DWORD64),
        sizeof(GUID), 0, NULL);
    if (pipe == INVALID_HANDLE_VALUE)
        ERR("failed to create custom action client pipe: %lu\n", GetLastError());
#endif

    if ((sizeof(void *) == 8 || is_wow64) && arch == SCS_32BIT_BINARY)
        GetSystemWow64DirectoryW(path, MAX_PATH - ARRAY_SIZE(L"\\msiexec.exe"));
    else
        GetSystemDirectoryW(path, MAX_PATH - ARRAY_SIZE(L"\\msiexec.exe"));
    lstrcatW(path, L"\\msiexec.exe");
#ifdef __REACTOS__
    swprintf(cmdline, ARRAY_SIZE(cmdline), L"%s -Embedding %d%s", path, GetCurrentProcessId(), system ? L"s" : L"");
#else
    swprintf(cmdline, ARRAY_SIZE(cmdline), L"%s -Embedding %d", path, GetCurrentProcessId());
#endif

#ifdef __REACTOS__
    /* The custom action server runs from the system directory. That is the directory the Installer service starts
     * it in on Windows (inferred from Oracle XE's installer working there, not measured). It would otherwise inherit the directory of the client, and an action that starts a program by a bare
     * name given as the application (Oracle XE's port check starts "cmd.exe" that way, which is looked for in the
     * current directory only) would not find it unless the client was started in the system directory. */
    GetSystemDirectoryW(cur_dir, ARRAY_SIZE(cur_dir));
#endif

#ifdef __REACTOS__
    /* The server of "no impersonation" actions of an elevated administrator: the Installer service starts it as
     * LocalSystem. When it cannot, the action fails (it does not run as the administrator instead). */
    if (system)
    {
        DWORD err = launch_through_installer_service(MSI_LAUNCH_CA_SERVER, arch == SCS_32BIT_BINARY ? 32 : 64,
                                                     NULL, NULL, NULL, &pi.hProcess, &pi.dwProcessId);
        if (err)
        {
            ERR("the Installer service did not start the %d-bit custom action server: %lu\n",
                arch == SCS_32BIT_BINARY ? 32 : 64, err);
            if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
            return err;
        }
        started = TRUE;
    }
    else
#endif
    {
        token = get_admin_token();

        if (is_wow64 && arch == SCS_64BIT_BINARY)
        {
            Wow64DisableWow64FsRedirection(&cookie);
            started = CreateProcessAsUserW(token, path, cmdline, NULL, NULL, FALSE, 0, NULL, cur_dir, &si, &pi);
            Wow64RevertWow64FsRedirection(cookie);
        }
        else
            started = CreateProcessAsUserW(token, path, cmdline, NULL, NULL, FALSE, 0, NULL, cur_dir, &si, &pi);

        if (token) CloseHandle(token);
    }

#ifdef __REACTOS__
    if (!started)
    {
        /* ConnectNamedPipe() below would wait forever for a server that does not exist */
        DWORD err = GetLastError();
        ERR("failed to start %d-bit custom action server: %lu\n", arch == SCS_32BIT_BINARY ? 32 : 64, err);
        if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
        return err;
    }
#endif

    if (pi.hThread) CloseHandle(pi.hThread);

#ifdef __REACTOS__
    /* Only the server just started may be the client: anyone else allowed to open the pipe would be handed the
     * actions. A server that ends before it connects does not leave ConnectNamedPipe() waiting forever. */
    {
        struct connect_guard guard;
        HANDLE guard_thread;
        DWORD client_pid = 0, err = ERROR_SUCCESS;
        BOOL connected;

        guard.process = pi.hProcess;
        guard.name = buffer;
        guard.done = CreateEventW(NULL, TRUE, FALSE, NULL);
        guard_thread = guard.done ? CreateThread(NULL, 0, custom_connect_guard, &guard, 0, NULL) : NULL;
        if (!guard_thread)
            err = GetLastError();
        else
        {
            connected = ConnectNamedPipe(pipe, NULL) || GetLastError() == ERROR_PIPE_CONNECTED;
            if (!connected) err = GetLastError();
            SetEvent(guard.done);
            WaitForSingleObject(guard_thread, INFINITE);
            CloseHandle(guard_thread);
            if (connected && (!GetNamedPipeClientProcessId(pipe, &client_pid) || client_pid != pi.dwProcessId))
            {
                ERR("the custom action server pipe was opened by process %lu, not by the server %lu\n",
                    client_pid, pi.dwProcessId);
                err = ERROR_ACCESS_DENIED;
            }
        }
        if (guard.done) CloseHandle(guard.done);
        if (err)
        {
            ERR("failed to connect to custom action server: %lu\n", err);
            TerminateProcess(pi.hProcess, err);
            CloseHandle(pi.hProcess);
            CloseHandle(pipe);
            return err;
        }
    }

    if (!custom_server_remember(pi.hProcess))
    {
        ERR("too many custom action servers\n");
        TerminateProcess(pi.hProcess, ERROR_NOT_ENOUGH_MEMORY);
        CloseHandle(pi.hProcess);
        CloseHandle(pipe);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    *server_process = pi.hProcess;
    *server_pipe = pipe;
#else
    *server_process = pi.hProcess;
    *server_pipe = pipe;

    if (!ConnectNamedPipe(pipe, NULL))
    {
        ERR("failed to connect to custom action server: %lu\n", GetLastError());
        return GetLastError();
    }
#endif

    return ERROR_SUCCESS;
}

void custom_stop_server(HANDLE process, HANDLE pipe)
{
    DWORD size;

#ifdef __REACTOS__
    custom_server_forget(process);
#endif
    WriteFile(pipe, &GUID_NULL, sizeof(GUID_NULL), &size, NULL);
    WaitForSingleObject(process, INFINITE);
    CloseHandle(process);
    CloseHandle(pipe);
}

/* The exit code of the thread of an action in the server has this value in its high word and the result of the
 * action in its low word (base/system/msiexec/msiexec.c). A thread that ended without it did not return from the
 * action: the server's process ended it (ExitProcess, TerminateProcess; a crash: the exit code is then the exception
 * code, an NTSTATUS whose high word is never this one) */
#define CUSTOM_ACTION_DONE 0x4D530000
#define CUSTOM_ACTION_DONE_MASK 0xFFFF0000

static DWORD WINAPI custom_client_thread(void *arg)
{
    custom_action_info *info = arg;
    DWORD64 thread64;
    HANDLE process;
    HANDLE thread;
    HANDLE pipe;
#ifdef __REACTOS__
    HANDLE server = NULL;
#endif
    DWORD size;
    DWORD rc;

    CoInitializeEx(NULL, COINIT_MULTITHREADED); /* needed to marshal streams */

    /* The server may be replaced (custom_start_server, when an action has ended it): the handles are read, and the
     * thread handle taken from the server, under the lock the replacement takes */
    EnterCriticalSection(&custom_action_cs);
#ifdef __REACTOS__
    if (info->system)
    {
        if (info->arch == SCS_32BIT_BINARY)
        {
            process = info->package->custom_server_32_system_process;
            pipe = info->package->custom_server_32_system_pipe;
        }
        else
        {
            process = info->package->custom_server_64_system_process;
            pipe = info->package->custom_server_64_system_pipe;
        }
    }
    else
#endif
    if (info->arch == SCS_32BIT_BINARY)
    {
        process = info->package->custom_server_32_process;
        pipe = info->package->custom_server_32_pipe;
    }
    else
    {
        process = info->package->custom_server_64_process;
        pipe = info->package->custom_server_64_pipe;
    }

#ifdef __REACTOS__
    if (!process || !pipe ||
        !WriteFile(pipe, &info->guid, sizeof(info->guid), &size, NULL) ||
        size != sizeof(info->guid))
    {
        /* the server ended after it was checked: the action did not run */
        ERR("action %s did not run: the %d-bit custom action server ended (write to its pipe: %lu), the action fails\n",
            debugstr_w(info->action), info->arch == SCS_32BIT_BINARY ? 32 : 64, GetLastError());
        LeaveCriticalSection(&custom_action_cs);
        return ERROR_INSTALL_FAILURE;
    }
    if (!ReadFile(pipe, &thread64, sizeof(thread64), &size, NULL) || size != sizeof(thread64))
    {
        ERR("action %s did not run: the %d-bit custom action server ended (read from its pipe: %lu), the action fails\n",
            debugstr_w(info->action), info->arch == SCS_32BIT_BINARY ? 32 : 64, GetLastError());
        LeaveCriticalSection(&custom_action_cs);
        return ERROR_INSTALL_FAILURE;
    }

    if (!DuplicateHandle(process, (HANDLE)(DWORD_PTR)thread64, GetCurrentProcess(),
        &thread, 0, FALSE, DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE))
    {
        rc = GetLastError();
        ERR("action %s: the thread of the action could not be taken from the custom action server: %lu, the action fails\n",
            debugstr_w(info->action), rc);
        LeaveCriticalSection(&custom_action_cs);
        return ERROR_INSTALL_FAILURE;
    }
    /* a handle of the server of our own: it is waited on below after the server was replaced or freed */
    if (!DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &server, SYNCHRONIZE, FALSE, 0))
        server = NULL;
    LeaveCriticalSection(&custom_action_cs);

    WaitForSingleObject(thread, INFINITE);
    if (!GetExitCodeThread(thread, &rc))
        rc = 0;
    CloseHandle(thread);

    if ((rc & CUSTOM_ACTION_DONE_MASK) != CUSTOM_ACTION_DONE &&
        !(server && WaitForSingleObject(server, 5000) == WAIT_OBJECT_0))
    {
        /* No result of the action in the exit code of the thread, and the server's process has not ended: the
         * thread ended on its own (a server of another build, which returns the plain result of the action, or
         * an action that ends its own thread). The exit code is the result, as it was before the server's
         * process was looked at */
        TRACE("action %s: the thread ended without the result of the action while the %d-bit custom action server runs (exit code %lu)\n",
              debugstr_w(info->action), info->arch == SCS_32BIT_BINARY ? 32 : 64, rc);
    }
    else if ((rc & CUSTOM_ACTION_DONE_MASK) != CUSTOM_ACTION_DONE)
    {
        MSIHANDLE hinst;

        /* The thread did not return from the action: the process was ended under it (it has ended: waited for
         * above, so that the next action finds it so and gets a new server). The package handle the
         * action held in the server is never closed by it (closed below).
         * Measured on Windows 10: an action that ends its server by a process exit (ExitProcess(0),
         * TerminateProcess with code 3; 32-bit and 64-bit packages, immediate and deferred) is reported as
         * success (MsiDoAction 0, MsiInstallProduct 0, no rollback), the next action runs in a new server.
         * An exit by an exception (the exit code of the thread is then an NTSTATUS of the error class) is NOT
         * measured: it fails here (ERROR_INSTALL_FAILURE); that case is ours. */
        BOOL exception = (rc & 0xC0000000) == 0xC0000000;

        ERR("action %s: the %d-bit custom action server ended while the action ran (exit code of its thread %lu), the action %s\n",
            debugstr_w(info->action), info->arch == SCS_32BIT_BINARY ? 32 : 64, rc,
            exception ? "fails" : "is reported as done");
        EnterCriticalSection(&custom_action_cs);
        hinst = info->hinst;
        info->hinst = 0;
        LeaveCriticalSection(&custom_action_cs);
        if (hinst) MsiCloseHandle(hinst);
        rc = exception ? ERROR_INSTALL_FAILURE : ERROR_SUCCESS;
    }
    else
        rc &= ~CUSTOM_ACTION_DONE_MASK;
    if (server) CloseHandle(server);
#else
    if (!WriteFile(pipe, &info->guid, sizeof(info->guid), &size, NULL) ||
        size != sizeof(info->guid))
    {
        ERR("failed to write to custom action client pipe: %lu\n", GetLastError());
        LeaveCriticalSection(&custom_action_cs);
        return GetLastError();
    }
    if (!ReadFile(pipe, &thread64, sizeof(thread64), &size, NULL) || size != sizeof(thread64))
    {
        ERR("failed to read from custom action client pipe: %lu\n", GetLastError());
        LeaveCriticalSection(&custom_action_cs);
        return GetLastError();
    }

    LeaveCriticalSection(&custom_action_cs);

    if (DuplicateHandle(process, (HANDLE)(DWORD_PTR)thread64, GetCurrentProcess(),
        &thread, 0, FALSE, DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE))
    {
        WaitForSingleObject(thread, INFINITE);
        GetExitCodeThread(thread, &rc);
        CloseHandle(thread);
    }
    else
        rc = GetLastError();
#endif

    CoUninitialize();
    return rc;
}

/* based on kernel32.GetBinaryTypeW() */
static BOOL get_binary_type( const WCHAR *name, DWORD *type )
{
    HANDLE hfile, mapping;
    NTSTATUS status;

    hfile = CreateFileW( name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, 0 );
    if (hfile == INVALID_HANDLE_VALUE)
        return FALSE;

    status = NtCreateSection( &mapping, STANDARD_RIGHTS_REQUIRED | SECTION_QUERY, NULL, NULL, PAGE_READONLY,
                              SEC_IMAGE, hfile );
    CloseHandle( hfile );

    switch (status)
    {
    case STATUS_SUCCESS:
        {
            SECTION_IMAGE_INFORMATION info;

            status = NtQuerySection( mapping, SectionImageInformation, &info, sizeof(info), NULL );
            CloseHandle( mapping );
            if (status) return FALSE;
            switch (info.Machine)
            {
            case IMAGE_FILE_MACHINE_I386:
            case IMAGE_FILE_MACHINE_ARMNT:
                *type = SCS_32BIT_BINARY;
                return TRUE;
            case IMAGE_FILE_MACHINE_AMD64:
            case IMAGE_FILE_MACHINE_ARM64:
                *type = SCS_64BIT_BINARY;
                return TRUE;
            default:
                return FALSE;
            }
        }
    case STATUS_INVALID_IMAGE_WIN_64:
        *type = SCS_64BIT_BINARY;
        return TRUE;
    default:
        return FALSE;
    }
}

static custom_action_info *do_msidbCustomActionTypeDll(
    MSIPACKAGE *package, INT type, LPCWSTR source, LPCWSTR target, LPCWSTR action )
{
    custom_action_info *info;
    RPC_STATUS status;
    BOOL ret;

    info = malloc( sizeof *info );
    if (!info)
        return NULL;

    msiobj_addref( &package->hdr );
    info->package = package;
    info->type = type;
    info->target = wcsdup( target );
    info->source = wcsdup( source );
    info->action = wcsdup( action );
    info->system = FALSE;
    info->hinst = 0;
    CoCreateGuid( &info->guid );

    EnterCriticalSection( &custom_action_cs );
    list_add_tail( &pending_custom_actions, &info->entry );
    LeaveCriticalSection( &custom_action_cs );

    if (!package->rpc_server_started)
    {
        WCHAR endpoint[12];

        swprintf(endpoint, ARRAY_SIZE(endpoint), L"msi%x", GetCurrentProcessId());
        status = RpcServerUseProtseqEpW((WCHAR *)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
            endpoint, NULL);
        if (status != RPC_S_OK)
        {
            ERR("RpcServerUseProtseqEp failed: %#lx\n", status);
            return NULL;
        }

#ifdef __REACTOS__
        /* only the custom action servers of this process may call it (custom_remote_callback) */
        status = RpcServerRegisterIfEx(s_IWineMsiRemote_v0_0_s_ifspec, NULL, NULL,
            RPC_IF_AUTOLISTEN, RPC_C_LISTEN_MAX_CALLS_DEFAULT, custom_remote_callback);
#else
        status = RpcServerRegisterIfEx(s_IWineMsiRemote_v0_0_s_ifspec, NULL, NULL,
            RPC_IF_AUTOLISTEN, RPC_C_LISTEN_MAX_CALLS_DEFAULT, NULL);
#endif
        if (status != RPC_S_OK)
        {
            ERR("RpcServerRegisterIfEx failed: %#lx\n", status);
            return NULL;
        }

        info->package->rpc_server_started = 1;
    }

    ret = get_binary_type(source, &info->arch);
    if (!ret)
        info->arch = (sizeof(void *) == 8 ? SCS_64BIT_BINARY : SCS_32BIT_BINARY);

    if (info->arch == SCS_64BIT_BINARY && sizeof(void *) == 4 && !is_wow64)
    {
        ERR("Attempt to run a 64-bit custom action inside a 32-bit WINEPREFIX.\n");
        free_custom_action_data( info );
        return NULL;
    }

#ifdef __REACTOS__
    /* an elevated administrator's "no impersonation" action runs in the LocalSystem server or not at all; LocalSystem
     * and everyone else use the server of their own token */
    info->system = custom_action_runs_as_system( type ) && get_system_caller() == SYSTEM_CALLER_ADMIN;
    if (info->system && custom_start_server(package, info->arch, TRUE) != ERROR_SUCCESS)
    {
        ERR("action %s: no LocalSystem custom action server, the action fails\n", debugstr_w(action));
        free_custom_action_data( info );
        return NULL;
    }
    if (!info->system && custom_start_server(package, info->arch, FALSE) != ERROR_SUCCESS)
    {
        ERR("action %s: no %d-bit custom action server, the action fails\n", debugstr_w(action),
            info->arch == SCS_32BIT_BINARY ? 32 : 64);
        free_custom_action_data( info );
        return NULL;
    }
#else
    custom_start_server(package, info->arch, FALSE);
#endif

    info->handle = CreateThread(NULL, 0, custom_client_thread, info, 0, NULL);
    if (!info->handle)
    {
        free_custom_action_data( info );
        return NULL;
    }

    return info;
}

#if defined(__REACTOS__) && defined(_M_AMD64)
struct disabled_windows
{
    HWND *hwnd;
    UINT count;
    UINT size;
    BOOL failed;
};

static BOOL CALLBACK disable_thread_window( HWND hwnd, LPARAM lparam )
{
    struct disabled_windows *list = (struct disabled_windows *)lparam;
    HWND *grown;

    if (!IsWindowVisible( hwnd ) || !IsWindowEnabled( hwnd ))
        return TRUE;

    /* A window is disabled only once it is recorded, so it is enabled again */
    if (list->count == list->size)
    {
        if (!(grown = realloc( list->hwnd, (list->size ? list->size * 2 : 16) * sizeof(*grown) )))
        {
            list->failed = TRUE;
            return FALSE;
        }
        list->hwnd = grown;
        list->size = list->size ? list->size * 2 : 16;
    }
    list->hwnd[list->count++] = hwnd;
    EnableWindow( hwnd, FALSE );
    return TRUE;
}

/* A 32-bit DLL custom action runs in the 32-bit custom action server (SysWOW64/msiexec.exe -Embedding),
 * as on Wine. Only when that server is not installed (no WOW64 subsystem) is the action skipped:
 * log each one, warn once per package */
static BOOL wow64_custom_action_server_exists(void)
{
    WCHAR path[MAX_PATH];

    if (!GetSystemWow64DirectoryW( path, MAX_PATH - ARRAY_SIZE(L"\\msiexec.exe") )) return FALSE;
    lstrcatW( path, L"\\msiexec.exe" );
    return GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES;
}

static void warn_skipped_32bit_custom_action( MSIPACKAGE *package, const WCHAR *action, const WCHAR *source )
{
    struct disabled_windows disabled = { NULL, 0, 0, FALSE };
    DWORD threads[2];
    WCHAR template[512];
    MSIRECORD *record;
    UINT i;

    ERR("%s is a 32 bit custom action. Returning as ERROR_SUCCESS\n", debugstr_w(source));

    if (!LoadStringW( msi_hInstance, IDS_WOW64_CUSTOM_ACTION, template, ARRAY_SIZE(template) )) return;
    if (!(record = MSI_CreateRecord( 2 ))) return;
    MSI_RecordSetStringW( record, 0, template );
    MSI_RecordSetStringW( record, 1, action );
    MSI_RecordSetStringW( record, 2, source );
    MSI_ProcessMessage( package, INSTALLMESSAGE_INFO, record );

    if (!package->warned_32bit_custom_action)
    {
        package->warned_32bit_custom_action = 1;
        /* The message box has no owner and MB_TASKMODAL is not implemented, so keep the
         * installer dialogs from handling another event while the warning is shown. They
         * belong to the dialog thread, which pumps messages while an action runs, also when
         * a custom action's MsiDoAction gets here on another thread. */
        threads[0] = GetCurrentThreadId();
        threads[1] = msi_dialog_get_ui_thread();
        /* A message box is only shown when the internal UI is neither off nor progress only */
        if ((package->ui_level & INSTALLUILEVEL_MASK) == INSTALLUILEVEL_NONE || (package->ui_level & INSTALLUILEVEL_PROGRESSONLY))
            threads[0] = threads[1] = 0;
        for (i = 0; i < ARRAY_SIZE(threads) && !disabled.failed; i++)
        {
            /* A thread without windows gives TRUE here, so FALSE is a failure */
            if (threads[i] && (i == 0 || threads[i] != threads[0]) &&
                !EnumThreadWindows( threads[i], disable_thread_window, (LPARAM)&disabled ))
            {
                disabled.failed = TRUE;
            }
        }
        /* Without a complete list the warning could not keep the dialogs inactive: the log has it */
        if (!disabled.failed)
        {
            MSI_RecordSetStringW( record, 0, template );
            MSI_ProcessMessage( package, INSTALLMESSAGE_WARNING, record );
        }
        for (i = 0; i < disabled.count; i++)
            EnableWindow( disabled.hwnd[i], TRUE );
        free( disabled.hwnd );
    }
    msiobj_release( &record->hdr );
}

/* TRUE if the 32-bit DLL custom action cannot run here and was skipped */
static BOOL skip_32bit_custom_action( MSIPACKAGE *package, const WCHAR *path, const WCHAR *action, const WCHAR *source )
{
    DWORD arch = SCS_64BIT_BINARY;

    get_binary_type( path, &arch );
    if (arch != SCS_32BIT_BINARY || wow64_custom_action_server_exists()) return FALSE;
    warn_skipped_32bit_custom_action( package, action, source );
    return TRUE;
}
#endif

static UINT HANDLE_CustomType1( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                INT type, const WCHAR *action )
{
    custom_action_info *info;
    MSIBINARY *binary;

    if (!(binary = get_temp_binary(package, source)))
        return ERROR_FUNCTION_FAILED;

#if defined(__REACTOS__) && defined(_M_AMD64)
    if (skip_32bit_custom_action( package, binary->tmpfile, action, source ))
        return ERROR_SUCCESS; // no WOW64 server installed: not executed, reported as executed
#endif

    TRACE("Calling function %s from %s\n", debugstr_w(target), debugstr_w(binary->tmpfile));

    if (!(info = do_msidbCustomActionTypeDll( package, type, binary->tmpfile, target, action )))
        return ERROR_FUNCTION_FAILED;
    return wait_thread_handle( info );
}

static HANDLE execute_command( const WCHAR *app, WCHAR *arg, const WCHAR *dir, INT type )
{
    STARTUPINFOW si;
    PROCESS_INFORMATION info;
    WCHAR *exe = NULL, *cmd = NULL, *p;
    BOOL ret;
#ifdef __REACTOS__
    HANDLE system_process;
#endif

    if (app)
    {
        int len_arg = 0;
        DWORD len_exe;

        if (!(exe = malloc( MAX_PATH * sizeof(WCHAR) ))) return INVALID_HANDLE_VALUE;
        len_exe = SearchPathW( NULL, app, L".exe", MAX_PATH, exe, NULL );
        if (len_exe >= MAX_PATH)
        {
            free( exe );
            if (!(exe = malloc( len_exe * sizeof(WCHAR) ))) return INVALID_HANDLE_VALUE;
            len_exe = SearchPathW( NULL, app, L".exe", len_exe, exe, NULL );
        }
        if (!len_exe)
        {
            ERR("can't find executable %lu\n", GetLastError());
            free( exe );
            return INVALID_HANDLE_VALUE;
        }

        if (arg) len_arg = lstrlenW( arg );
        if (!(cmd = malloc( (len_exe + len_arg + 4) * sizeof(WCHAR) )))
        {
            free( exe );
            return INVALID_HANDLE_VALUE;
        }
        p = cmd;
        if (wcschr( exe, ' ' ))
        {
            *p++ = '\"';
            memcpy( p, exe, len_exe * sizeof(WCHAR) );
            p += len_exe;
            *p++ = '\"';
            *p = 0;
        }
        else
        {
            lstrcpyW( p, exe );
            p += len_exe;
        }
        if (arg)
        {
            *p++ = ' ';
            memcpy( p, arg, len_arg * sizeof(WCHAR) );
            p[len_arg] = 0;
        }
    }
#ifdef __REACTOS__
    /* deferred and "no impersonation": the program runs as LocalSystem, as the Installer service does it on Windows.
     * An elevated administrator's goes through the Installer service or does not run; LocalSystem starts it itself;
     * anyone else (the service would refuse them) runs it under their own token, as before. */
    if (custom_action_runs_as_system( type ) && get_system_caller() == SYSTEM_CALLER_ADMIN)
    {
        DWORD err;

        /* The service starts a program by its full path only. A command line without one (a type 34 action) is
         * resolved here, as the administrator, the way CreateProcessW would have resolved it in this process. */
        if (!exe && !(exe = resolve_command_application( arg )))
        {
            ERR("no program found for %s\n", debugstr_w( arg ));
            return INVALID_HANDLE_VALUE;
        }
        err = launch_through_installer_service( MSI_LAUNCH_PROGRAM, 0, exe, cmd ? cmd : arg, dir,
                                                &system_process, NULL );
        free( cmd );
        free( exe );
        if (err)
        {
            ERR("the Installer service did not start the program of the action: %lu\n", err);
            return INVALID_HANDLE_VALUE;
        }
        return system_process;
    }
#endif
    memset( &si, 0, sizeof(STARTUPINFOW) );
    ret = CreateProcessW( exe, exe ? cmd : arg, NULL, NULL, FALSE, 0, NULL, dir, &si, &info );
    free( cmd );
    free( exe );
    if (!ret)
    {
        ERR("unable to execute command %lu\n", GetLastError());
        return INVALID_HANDLE_VALUE;
    }
    CloseHandle( info.hThread );
    return info.hProcess;
}

/* An exe custom action whose process cannot be started (missing file, bad image, property not set): on Windows the
 * action fails with 1721 and the install with 1603, unless the action is marked to ignore its return
 * (msidbCustomActionTypeContinue) or runs asynchronously (verified on Windows 10 22H2, DoAction and ACTION=ADMIN). */
static UINT exe_launch_failed( UINT type, const WCHAR *action )
{
    if (type & (msidbCustomActionTypeContinue | msidbCustomActionTypeAsync))
    {
        WARN("custom action %s: program could not be run, ignored (type %#x)\n", debugstr_w(action), type);
        return ERROR_SUCCESS;
    }
    ERR("custom action %s: program could not be run\n", debugstr_w(action));
    return ERROR_INSTALL_FAILURE;
}

static UINT HANDLE_CustomType2( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                INT type, const WCHAR *action )
{
    MSIBINARY *binary;
    HANDLE handle;
    WCHAR *arg;

    if (!(binary = get_temp_binary(package, source)))
        return ERROR_FUNCTION_FAILED;

    deformat_string( package, target, &arg );
    TRACE("exe %s arg %s\n", debugstr_w(binary->tmpfile), debugstr_w(arg));

    handle = execute_command( binary->tmpfile, arg, L"C:\\", type );
    free( arg );
    if (handle == INVALID_HANDLE_VALUE) return exe_launch_failed( type, action );
    return wait_process_handle( package, type, handle, action );
}

static UINT HANDLE_CustomType17( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                 INT type, const WCHAR *action )
{
    custom_action_info *info;
    MSIFILE *file;

    TRACE("%s %s\n", debugstr_w(source), debugstr_w(target));

    file = msi_get_loaded_file( package, source );
    if (!file)
    {
        ERR("invalid file key %s\n", debugstr_w( source ));
        return ERROR_FUNCTION_FAILED;
    }

#if defined(__REACTOS__) && defined(_M_AMD64)
    if (skip_32bit_custom_action( package, file->TargetPath, action, source ))
        return ERROR_SUCCESS; // no WOW64 server installed: not executed, reported as executed
#endif

    if (!(info = do_msidbCustomActionTypeDll( package, type, file->TargetPath, target, action )))
        return ERROR_FUNCTION_FAILED;
    return wait_thread_handle( info );
}

static UINT HANDLE_CustomType18( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                 INT type, const WCHAR *action )
{
    MSIFILE *file;
    HANDLE handle;
    WCHAR *arg;

    if (!(file = msi_get_loaded_file( package, source ))) return ERROR_FUNCTION_FAILED;

    deformat_string( package, target, &arg );
    TRACE("exe %s arg %s\n", debugstr_w(file->TargetPath), debugstr_w(arg));

    handle = execute_command( file->TargetPath, arg, L"C:\\", type );
    free( arg );
    if (handle == INVALID_HANDLE_VALUE) return exe_launch_failed( type, action );
    return wait_process_handle( package, type, handle, action );
}

static UINT HANDLE_CustomType19( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                 INT type, const WCHAR *action )
{
    MSIRECORD *row = 0;
    LPWSTR deformated = NULL;

    deformat_string( package, target, &deformated );

    /* first try treat the error as a number */
    row = MSI_QueryGetRecord( package->db, L"SELECT `Message` FROM `Error` WHERE `Error` = '%s'", deformated );
    if( row )
    {
        LPCWSTR error = MSI_RecordGetString( row, 1 );
        if ((package->ui_level & INSTALLUILEVEL_MASK) != INSTALLUILEVEL_NONE)
            MessageBoxW( NULL, error, NULL, MB_OK );
        msiobj_release( &row->hdr );
    }
    else if ((package->ui_level & INSTALLUILEVEL_MASK) != INSTALLUILEVEL_NONE)
        MessageBoxW( NULL, deformated, NULL, MB_OK );

    free( deformated );

    return ERROR_INSTALL_FAILURE;
}

static WCHAR *build_msiexec_args( const WCHAR *filename, const WCHAR *params )
{
    UINT len_filename = lstrlenW( filename ), len_params = lstrlenW( params );
    UINT len = ARRAY_SIZE(L"/qb /i ") - 1;
    WCHAR *ret;

    if (!(ret = malloc( (len + len_filename + len_params + 4) * sizeof(WCHAR) ))) return NULL;
    memcpy( ret, L"/qb /i ", sizeof(L"/qb /i ") );
    ret[len++] = '"';
    memcpy( ret + len, filename, len_filename * sizeof(WCHAR) );
    len += len_filename;
    ret[len++] = '"';
    ret[len++] = ' ';
    lstrcpyW( ret + len, params );
    return ret;
}

static UINT HANDLE_CustomType23( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                 INT type, const WCHAR *action )
{
    WCHAR *dir, *filename, *args, *p;
    UINT len_dir, len_source = lstrlenW( source );
    HANDLE handle;

    if (!(dir = msi_dup_property( package->db, L"OriginalDatabase" ))) return ERROR_OUTOFMEMORY;
    if (!(p = wcsrchr( dir, '\\' )) && !(p = wcsrchr( dir, '/' )))
    {
        free( dir );
        return ERROR_FUNCTION_FAILED;
    }
    *p = 0;
    len_dir = p - dir;
    if (!(filename = malloc( (len_dir + len_source + 2) * sizeof(WCHAR) )))
    {
        free( dir );
        return ERROR_OUTOFMEMORY;
    }
    memcpy( filename, dir, len_dir * sizeof(WCHAR) );
    filename[len_dir++] = '\\';
    memcpy( filename + len_dir, source, len_source * sizeof(WCHAR) );
    filename[len_dir + len_source] = 0;

    if (!(args = build_msiexec_args( filename, target )))
    {
        free( dir );
        free( filename );
        return ERROR_OUTOFMEMORY;
    }

    TRACE("installing %s concurrently\n", debugstr_w(source));

    handle = execute_command( L"msiexec", args, dir, type );
    free( dir );
    free( filename );
    free( args );
    if (handle == INVALID_HANDLE_VALUE) return ERROR_SUCCESS;
    return wait_process_handle( package, type, handle, action );
}

static UINT write_substorage_to_file( MSIPACKAGE *package, const WCHAR *source, const WCHAR *filename )
{
    IStorage *src = NULL, *dst = NULL;
    UINT r = ERROR_FUNCTION_FAILED;
    HRESULT hr;

    hr = StgCreateDocfile( filename, STGM_CREATE|STGM_TRANSACTED|STGM_WRITE|STGM_SHARE_EXCLUSIVE, 0, &dst );
    if (FAILED( hr ))
    {
        WARN( "can't open destination storage %s (%#lx)\n", debugstr_w(filename), hr );
        goto done;
    }

    hr = IStorage_OpenStorage( package->db->storage, source, NULL, STGM_SHARE_EXCLUSIVE, NULL, 0, &src );
    if (FAILED( hr ))
    {
        WARN( "can't open source storage %s (%#lx)\n", debugstr_w(source), hr );
        goto done;
    }

    hr = IStorage_CopyTo( src, 0, NULL, NULL, dst );
    if (FAILED( hr ))
    {
        ERR( "failed to copy storage %s (%#lx)\n", debugstr_w(source), hr );
        goto done;
    }

    hr = IStorage_Commit( dst, 0 );
    if (FAILED( hr ))
        ERR( "failed to commit storage (%#lx)\n", hr );
    else
        r = ERROR_SUCCESS;

done:
    if (src) IStorage_Release( src );
    if (dst) IStorage_Release( dst );
    return r;
}

static UINT HANDLE_CustomType7( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                INT type, const WCHAR *action )
{
    WCHAR *tmpfile, *args;
    MSIBINARY *binary = NULL;
    HANDLE handle;
    UINT r;

    if (!(tmpfile = msi_create_temp_file( package->db ))) return ERROR_FUNCTION_FAILED;

    r = write_substorage_to_file( package, source, tmpfile );
    if (r != ERROR_SUCCESS)
        goto error;

    if (!(binary = malloc( sizeof(*binary) ))) goto error;
    binary->source  = NULL;
    binary->tmpfile = tmpfile;
    list_add_tail( &package->binaries, &binary->entry );

    if (!(args = build_msiexec_args( tmpfile, target ))) return ERROR_OUTOFMEMORY;

    TRACE("installing %s concurrently\n", debugstr_w(source));

    handle = execute_command( L"msiexec", args, L"C:\\", type );
    free( args );
    if (handle == INVALID_HANDLE_VALUE) return ERROR_SUCCESS;
    return wait_process_handle( package, type, handle, action );

error:
    DeleteFileW( tmpfile );
    free( tmpfile );
    return ERROR_FUNCTION_FAILED;
}

static UINT HANDLE_CustomType50( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                 INT type, const WCHAR *action )
{
    WCHAR *exe, *arg;
    HANDLE handle;

    if (!(exe = msi_dup_property( package->db, source ))) return exe_launch_failed( type, action );

    deformat_string( package, target, &arg );
    TRACE("exe %s arg %s\n", debugstr_w(exe), debugstr_w(arg));

    handle = execute_command( exe, arg, L"C:\\", type );
    free( exe );
    free( arg );
    if (handle == INVALID_HANDLE_VALUE) return exe_launch_failed( type, action );
    return wait_process_handle( package, type, handle, action );
}

static UINT HANDLE_CustomType34( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                 INT type, const WCHAR *action )
{
    const WCHAR *workingdir = NULL;
    HANDLE handle;
    WCHAR *cmd;

    if (source)
    {
        workingdir = msi_get_target_folder( package, source );
        if (!workingdir) return ERROR_FUNCTION_FAILED;
    }
    deformat_string( package, target, &cmd );
    if (!cmd) return ERROR_FUNCTION_FAILED;

    TRACE("cmd %s dir %s\n", debugstr_w(cmd), debugstr_w(workingdir));

    handle = execute_command( NULL, cmd, workingdir, type );
    free( cmd );
    if (handle == INVALID_HANDLE_VALUE) return exe_launch_failed( type, action );
    return wait_process_handle( package, type, handle, action );
}

static DWORD ACTION_CallScript( const GUID *guid )
{
    custom_action_info *info;
    MSIHANDLE hPackage;
    UINT r = ERROR_FUNCTION_FAILED;

    info = find_action_by_guid( guid );
    if (!info)
    {
        ERR("failed to find action %s\n", debugstr_guid( guid) );
        return ERROR_FUNCTION_FAILED;
    }

    TRACE("function %s, script %s\n", debugstr_w( info->target ), debugstr_w( info->source ) );

    hPackage = alloc_msihandle( &info->package->hdr );
    if (hPackage)
    {
        r = call_script( hPackage, info->type, info->source, info->target, info->action );
        TRACE("script returned %u\n", r);
        MsiCloseHandle( hPackage );
    }
    else
        ERR("failed to create handle for %p\n", info->package );

    return r;
}

static DWORD WINAPI ScriptThread( LPVOID arg )
{
    LPGUID guid = arg;
    DWORD rc;

    TRACE("custom action (%#lx) started\n", GetCurrentThreadId() );

    rc = ACTION_CallScript( guid );

    TRACE("custom action (%#lx) returned %lu\n", GetCurrentThreadId(), rc );

    MsiCloseAllHandles();
    return rc;
}

static custom_action_info *do_msidbCustomActionTypeScript(
    MSIPACKAGE *package, INT type, LPCWSTR script, LPCWSTR function, LPCWSTR action )
{
    custom_action_info *info;

    info = malloc( sizeof *info );
    if (!info)
        return NULL;

    msiobj_addref( &package->hdr );
    info->package = package;
    info->type = type;
    info->target = wcsdup( function );
    info->source = wcsdup( script );
    info->action = wcsdup( action );
    CoCreateGuid( &info->guid );

    EnterCriticalSection( &custom_action_cs );
    list_add_tail( &pending_custom_actions, &info->entry );
    LeaveCriticalSection( &custom_action_cs );

    info->handle = CreateThread( NULL, 0, ScriptThread, &info->guid, 0, NULL );
    if (!info->handle)
    {
        free_custom_action_data( info );
        return NULL;
    }

    return info;
}

static UINT HANDLE_CustomType37_38( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                    INT type, const WCHAR *action )
{
    custom_action_info *info;

    TRACE("%s %s\n", debugstr_w(source), debugstr_w(target));

    info = do_msidbCustomActionTypeScript( package, type, target, NULL, action );
    return wait_thread_handle( info );
}

static UINT HANDLE_CustomType5_6( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                  INT type, const WCHAR *action )
{
    MSIRECORD *row = NULL;
    custom_action_info *info;
    CHAR *buffer = NULL;
    WCHAR *bufferw = NULL;
    DWORD sz = 0;
    UINT r;

    TRACE("%s %s\n", debugstr_w(source), debugstr_w(target));

    row = MSI_QueryGetRecord(package->db, L"SELECT * FROM `Binary` WHERE `Name` = '%s'", source);
    if (!row)
        return ERROR_FUNCTION_FAILED;

    r = MSI_RecordReadStream(row, 2, NULL, &sz);
    if (r != ERROR_SUCCESS) goto done;

    buffer = malloc( sz + 1 );
    if (!buffer)
    {
       r = ERROR_FUNCTION_FAILED;
       goto done;
    }

    r = MSI_RecordReadStream(row, 2, buffer, &sz);
    if (r != ERROR_SUCCESS)
        goto done;

    buffer[sz] = 0;
    bufferw = strdupAtoW(buffer);
    if (!bufferw)
    {
        r = ERROR_FUNCTION_FAILED;
        goto done;
    }

    info = do_msidbCustomActionTypeScript( package, type, bufferw, target, action );
    r = wait_thread_handle( info );

done:
    free(bufferw);
    free(buffer);
    msiobj_release(&row->hdr);
    return r;
}

static UINT HANDLE_CustomType21_22( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                    INT type, const WCHAR *action )
{
    custom_action_info *info;
    MSIFILE *file;
    HANDLE hFile;
    DWORD sz, szHighWord = 0, read;
    CHAR *buffer=NULL;
    WCHAR *bufferw=NULL;
    BOOL bRet;
    UINT r;

    TRACE("%s %s\n", debugstr_w(source), debugstr_w(target));

    file = msi_get_loaded_file(package, source);
    if (!file)
    {
        ERR("invalid file key %s\n", debugstr_w(source));
        return ERROR_FUNCTION_FAILED;
    }

    hFile = msi_create_file( package, file->TargetPath, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, 0 );
    if (hFile == INVALID_HANDLE_VALUE) return ERROR_FUNCTION_FAILED;

    sz = GetFileSize(hFile, &szHighWord);
    if (sz == INVALID_FILE_SIZE || szHighWord != 0)
    {
        CloseHandle(hFile);
        return ERROR_FUNCTION_FAILED;
    }
    buffer = malloc( sz + 1 );
    if (!buffer)
    {
        CloseHandle(hFile);
        return ERROR_FUNCTION_FAILED;
    }
    bRet = ReadFile(hFile, buffer, sz, &read, NULL);
    CloseHandle(hFile);
    if (!bRet)
    {
        r = ERROR_FUNCTION_FAILED;
        goto done;
    }
    buffer[read] = 0;
    bufferw = strdupAtoW(buffer);
    if (!bufferw)
    {
        r = ERROR_FUNCTION_FAILED;
        goto done;
    }
    info = do_msidbCustomActionTypeScript( package, type, bufferw, target, action );
    r = wait_thread_handle( info );

done:
    free(bufferw);
    free(buffer);
    return r;
}

static UINT HANDLE_CustomType53_54( MSIPACKAGE *package, const WCHAR *source, const WCHAR *target,
                                    INT type, const WCHAR *action )
{
    custom_action_info *info;
    WCHAR *prop;

    TRACE("%s %s\n", debugstr_w(source), debugstr_w(target));

    prop = msi_dup_property( package->db, source );
    if (!prop) return ERROR_SUCCESS;

    info = do_msidbCustomActionTypeScript( package, type, prop, NULL, action );
    free(prop);
    return wait_thread_handle( info );
}

static BOOL action_type_matches_script( UINT type, UINT script )
{
    switch (script)
    {
    case SCRIPT_NONE:
        return FALSE;
    case SCRIPT_INSTALL:
        return !(type & msidbCustomActionTypeCommit) && !(type & msidbCustomActionTypeRollback);
    case SCRIPT_COMMIT:
        return (type & msidbCustomActionTypeCommit);
    case SCRIPT_ROLLBACK:
        return (type & msidbCustomActionTypeRollback);
    default:
        ERR("unhandled script %u\n", script);
    }
    return FALSE;
}

static UINT defer_custom_action( MSIPACKAGE *package, const WCHAR *action, UINT type )
{
    WCHAR *actiondata = msi_dup_property( package->db, action );
    WCHAR *usersid = msi_dup_property( package->db, L"UserSID" );
    WCHAR *prodcode = msi_dup_property( package->db, L"ProductCode" );
    WCHAR *deferred = get_deferred_action( action, actiondata, usersid, prodcode );

    if (!deferred)
    {
        free( actiondata );
        free( usersid );
        free( prodcode );
        return ERROR_OUTOFMEMORY;
    }
    if (type & msidbCustomActionTypeCommit)
    {
        TRACE("deferring commit action\n");
        msi_schedule_action( package, SCRIPT_COMMIT, deferred );
    }
    else if (type & msidbCustomActionTypeRollback)
    {
        TRACE("deferring rollback action\n");
        msi_schedule_action( package, SCRIPT_ROLLBACK, deferred );
    }
    else
    {
        TRACE("deferring install action\n");
        msi_schedule_action( package, SCRIPT_INSTALL, deferred );
    }

    free( actiondata );
    free( usersid );
    free( prodcode );
    free( deferred );
    return ERROR_SUCCESS;
}

UINT ACTION_CustomAction(MSIPACKAGE *package, const WCHAR *action)
{
    UINT rc = ERROR_SUCCESS;
    MSIRECORD *row;
    UINT type;
    const WCHAR *source, *target, *ptr, *deferred_data = NULL;
    WCHAR *deformated = NULL;
    int len;

    /* deferred action: [properties]Action */
    if ((ptr = wcsrchr(action, ']')))
    {
        deferred_data = action;
        action = ptr + 1;
    }

    row = MSI_QueryGetRecord( package->db, L"SELECT * FROM `CustomAction` WHERE `Action` = '%s'", action );
    if (!row)
        return ERROR_FUNCTION_NOT_CALLED;

    type = MSI_RecordGetInteger(row,2);
    source = MSI_RecordGetString(row,3);
    target = MSI_RecordGetString(row,4);

    TRACE("Handling custom action %s (%x %s %s)\n",debugstr_w(action),type,
          debugstr_w(source), debugstr_w(target));

    /* handle some of the deferred actions */
    if (type & msidbCustomActionTypeTSAware)
        FIXME("msidbCustomActionTypeTSAware not handled\n");

    if (type & msidbCustomActionTypeInScript)
    {
        if (type & msidbCustomActionTypeNoImpersonate)
            WARN("msidbCustomActionTypeNoImpersonate not handled\n");

        if (!action_type_matches_script(type, package->script))
        {
            rc = defer_custom_action( package, action, type );
            goto end;
        }
        else
        {
            LPWSTR actiondata = msi_dup_property( package->db, action );

            if (type & msidbCustomActionTypeInScript)
                package->scheduled_action_running = TRUE;

            if (type & msidbCustomActionTypeCommit)
                package->commit_action_running = TRUE;

            if (type & msidbCustomActionTypeRollback)
                package->rollback_action_running = TRUE;

            if (deferred_data)
                set_deferred_action_props(package, deferred_data);
            else if (actiondata)
                msi_set_property( package->db, L"CustomActionData", actiondata, -1 );
            else
                msi_set_property( package->db, L"CustomActionData", L"", -1 );

            free(actiondata);
        }
    }
    else if (!check_execution_scheduling_options(package,action,type))
    {
        rc = ERROR_SUCCESS;
        goto end;
    }

    switch (type & CUSTOM_ACTION_TYPE_MASK)
    {
    case 1: /* DLL file stored in a Binary table stream */
        rc = HANDLE_CustomType1( package, source, target, type, action );
        break;
    case 2: /* EXE file stored in a Binary table stream */
        rc = HANDLE_CustomType2( package, source, target, type, action );
        break;
    case 5:
    case 6: /* JScript/VBScript file stored in a Binary table stream */
        rc = HANDLE_CustomType5_6( package, source, target, type, action );
        break;
    case 7: /* Concurrent install from substorage */
        deformat_string( package, target, &deformated );
        rc = HANDLE_CustomType7( package, source, target, type, action );
        free( deformated );
        break;
    case 17:
        rc = HANDLE_CustomType17( package, source, target, type, action );
        break;
    case 18: /* EXE file installed with package */
        rc = HANDLE_CustomType18( package, source, target, type, action );
        break;
    case 19: /* Error that halts install */
        rc = HANDLE_CustomType19( package, source, target, type, action );
        break;
    case 21: /* JScript/VBScript file installed with the product */
    case 22:
        rc = HANDLE_CustomType21_22( package, source, target, type, action );
        break;
    case 23: /* Installs another package in the source tree */
        deformat_string( package, target, &deformated );
        rc = HANDLE_CustomType23( package, source, deformated, type, action );
        free( deformated );
        break;
    case 34: /* EXE to be run in specified directory */
        rc = HANDLE_CustomType34( package, source, target, type, action );
        break;
    case 35: /* Directory set with formatted text */
        deformat_string( package, target, &deformated );
        MSI_SetTargetPathW( package, source, deformated );
        free( deformated );
        break;
    case 37: /* JScript/VBScript text stored in target column */
    case 38:
        rc = HANDLE_CustomType37_38( package, source, target, type, action );
        break;
    case 50: /* EXE file specified by a property value */
        rc = HANDLE_CustomType50( package, source, target, type, action );
        break;
    case 51: /* Property set with formatted text */
        if (!source) break;
        len = deformat_string( package, target, &deformated );
        rc = msi_set_property( package->db, source, deformated, len );
        if (rc == ERROR_SUCCESS && !wcscmp( source, L"SourceDir" )) msi_reset_source_folders( package );
        free( deformated );
        break;
    case 53: /* JScript/VBScript text specified by a property value */
    case 54:
        rc = HANDLE_CustomType53_54( package, source, target, type, action );
        break;
    default:
        FIXME( "unhandled action type %u (%s %s)\n", type & CUSTOM_ACTION_TYPE_MASK, debugstr_w(source),
               debugstr_w(target) );
    }

end:
    package->scheduled_action_running = FALSE;
    package->commit_action_running = FALSE;
    package->rollback_action_running = FALSE;
    msiobj_release(&row->hdr);
    return rc;
}

void ACTION_FinishCustomActions(const MSIPACKAGE* package)
{
    struct list *item;
    HANDLE *wait_handles;
    unsigned int handle_count, i;
    custom_action_info *info, *cursor;

    while ((item = list_head( &package->RunningActions )))
    {
        struct running_action *action = LIST_ENTRY( item, struct running_action, entry );

        list_remove( &action->entry );

        TRACE("waiting for %s\n", debugstr_w( action->name ) );
        msi_dialog_check_messages( action->handle );

        CloseHandle( action->handle );
        free( action->name );
        free( action );
    }

    EnterCriticalSection( &custom_action_cs );

    handle_count = list_count( &pending_custom_actions );
    wait_handles = malloc( handle_count * sizeof(HANDLE) );

    handle_count = 0;
    LIST_FOR_EACH_ENTRY_SAFE( info, cursor, &pending_custom_actions, custom_action_info, entry )
    {
        if (info->package == package )
        {
            if (DuplicateHandle(GetCurrentProcess(), info->handle, GetCurrentProcess(), &wait_handles[handle_count], SYNCHRONIZE, FALSE, 0))
                handle_count++;
        }
    }

    LeaveCriticalSection( &custom_action_cs );

    for (i = 0; i < handle_count; i++)
    {
        msi_dialog_check_messages( wait_handles[i] );
        CloseHandle( wait_handles[i] );
    }
    free( wait_handles );

    EnterCriticalSection( &custom_action_cs );
    LIST_FOR_EACH_ENTRY_SAFE( info, cursor, &pending_custom_actions, custom_action_info, entry )
    {
        if (info->package == package)
            free_custom_action_data( info );
    }
    LeaveCriticalSection( &custom_action_cs );
}

#ifdef __REACTOS__
/* The server closed a handle: when it is the one it got for an action, the action ended its work in it */
void custom_action_handle_closed(MSIHANDLE handle)
{
    custom_action_info *info;

    EnterCriticalSection(&custom_action_cs);
    LIST_FOR_EACH_ENTRY( info, &pending_custom_actions, custom_action_info, entry )
    {
        if (info->hinst == handle)
            info->hinst = 0;
    }
    LeaveCriticalSection(&custom_action_cs);
}
#endif

UINT __cdecl s_remote_GetActionInfo(const GUID *guid, WCHAR **name, int *type, WCHAR **dll, char **func, MSIHANDLE *hinst)
{
    custom_action_info *info;

    info = find_action_by_guid(guid);
    if (!info)
        return ERROR_INVALID_DATA;

    *name = wcsdup(info->action);
    *type = info->type;
    *hinst = alloc_msihandle(&info->package->hdr);
#ifdef __REACTOS__
    EnterCriticalSection(&custom_action_cs);
    info->hinst = *hinst;
    LeaveCriticalSection(&custom_action_cs);
#endif
    *dll = wcsdup(info->source);
    *func = strdupWtoA(info->target);

    return ERROR_SUCCESS;
}
