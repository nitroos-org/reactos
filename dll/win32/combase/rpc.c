/*
 * Copyright 2001  Ove Kåven, TransGaming Technologies
 * Copyright 2002  Marcus Meissner
 * Copyright 2005  Mike Hearn, Rob Shearman for CodeWeavers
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

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "winsvc.h"
#include "servprov.h"

#include "wine/debug.h"
#include "wine/exception.h"

#include "combase_private.h"

#include "irpcss.h"

#ifdef __REACTOS__
#include <wine/irot.h>
#include <sddl.h>
#include <rpcdcep.h>
#ifdef __REACTOS__
#include <reactos/rosrpcendpoint.h>
#endif
#include "dcomlaunch_c.h"
#endif

WINE_DEFAULT_DEBUG_CHANNEL(ole);

static void __RPC_STUB dispatch_rpc(RPC_MESSAGE *msg);
#ifdef __REACTOS__
static BOOL rpc_caller_allowed(RPC_BINDING_HANDLE binding);

/* The COM access rights of a security descriptor given to CoInitializeSecurity */
#ifndef COM_RIGHTS_EXECUTE
#define COM_RIGHTS_EXECUTE          1
#define COM_RIGHTS_EXECUTE_LOCAL    2
#define COM_RIGHTS_EXECUTE_REMOTE   4
#define COM_RIGHTS_ACTIVATE_LOCAL   8
#define COM_RIGHTS_ACTIVATE_REMOTE  16
#endif
#endif

/* ORPCTHIS flag of a call that the caller made while it handled a message sent by another thread. It is set only
 * on calls to this machine: the DCOM protocol has no meaning for it on the network.
 *
 * COM makes the input-synchronized calls of OLE in-place activation through SendMessage, without a modal loop
 * (Microsoft Learn, COM, "Call Synchronization"). When such a call comes from a sent message of a local caller, the
 * server sends it to the window of a single-threaded apartment instead of posting it, so that it also runs while the
 * apartment thread waits in SendMessage, possibly for the caller itself: an in-place object that activates its
 * window sends WM_ACTIVATE to the container, which calls IOleInPlaceActiveObject::OnFrameWindowActivate on the
 * object. Every other call is posted. */
#define ORPCF_CALL_IN_SENT_MESSAGE  ORPCF_RESERVED1

/* The input-synchronized methods of that page, as (interface, method number) pairs, with the interfaces of this
 * header that inherit them; IOleWindow::GetWindow is method 3 of every interface derived from IOleWindow */
static const struct
{
    const IID *iid;
    unsigned int method;
} input_sync_methods[] =
{
    { &IID_IOleWindow, 3 },              /* GetWindow */
    { &IID_IOleInPlaceObject, 3 },       /* GetWindow */
    { &IID_IOleInPlaceObject, 7 },       /* SetObjectRects */
    { &IID_IOleInPlaceUIWindow, 3 },     /* GetWindow */
    { &IID_IOleInPlaceUIWindow, 5 },     /* GetBorder */
    { &IID_IOleInPlaceUIWindow, 6 },     /* RequestBorderSpace */
    { &IID_IOleInPlaceUIWindow, 7 },     /* SetBorderSpace */
    { &IID_IOleInPlaceFrame, 3 },        /* GetWindow */
    { &IID_IOleInPlaceFrame, 5 },        /* GetBorder */
    { &IID_IOleInPlaceFrame, 6 },        /* RequestBorderSpace */
    { &IID_IOleInPlaceFrame, 7 },        /* SetBorderSpace */
    { &IID_IOleInPlaceFrame, 10 },       /* SetMenu */
    { &IID_IOleInPlaceFrame, 12 },       /* SetStatusText */
    { &IID_IOleInPlaceActiveObject, 3 }, /* GetWindow */
    { &IID_IOleInPlaceActiveObject, 6 }, /* OnFrameWindowActivate */
    { &IID_IOleInPlaceActiveObject, 7 }, /* OnDocWindowActivate */
    { &IID_IOleInPlaceActiveObject, 8 }, /* ResizeBorder */
    { &IID_IOleInPlaceSite, 3 },         /* GetWindow */
};

static BOOL is_input_sync_method(const IID *iid, unsigned int method)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(input_sync_methods); i++)
        if (input_sync_methods[i].method == method && IsEqualIID(input_sync_methods[i].iid, iid))
            return TRUE;
    return FALSE;
}

/* we only use one function to dispatch calls for all methods - we use the
 * RPC_IF_OLE flag to tell the RPC runtime that this is the case */
static RPC_DISPATCH_FUNCTION rpc_dispatch_table[1] = { dispatch_rpc }; /* (RO) */
static RPC_DISPATCH_TABLE rpc_dispatch = { 1, rpc_dispatch_table }; /* (RO) */

static struct list registered_interfaces = LIST_INIT(registered_interfaces); /* (CS csRegIf) */
static CRITICAL_SECTION csRegIf;
static CRITICAL_SECTION_DEBUG csRegIf_debug =
{
    0, 0, &csRegIf,
    { &csRegIf_debug.ProcessLocksList, &csRegIf_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": dcom registered server interfaces") }
};
static CRITICAL_SECTION csRegIf = { &csRegIf_debug, -1, 0, 0, 0, 0 };

static struct list channel_hooks = LIST_INIT(channel_hooks); /* (CS csChannelHook) */
static CRITICAL_SECTION csChannelHook;
static CRITICAL_SECTION_DEBUG csChannelHook_debug =
{
    0, 0, &csChannelHook,
    { &csChannelHook_debug.ProcessLocksList, &csChannelHook_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": channel hooks") }
};
static CRITICAL_SECTION csChannelHook = { &csChannelHook_debug, -1, 0, 0, 0, 0 };

static WCHAR rpctransportW[] = L"ncalrpc";

struct registered_if
{
    struct list entry;
    DWORD refs; /* ref count */
    RPC_SERVER_INTERFACE If; /* interface registered with the RPC runtime */
};

/* get the pipe endpoint of the process that owns the specified apartment */
static inline void get_rpc_endpoint(LPWSTR endpoint, const OXID *oxid)
{
    /* FIXME: should get endpoint from rpcss */
#ifdef __REACTOS__
    /* One endpoint per process: calls are dispatched by IPID, not by endpoint, and the RPC runtime
     * never removes an endpoint, so one per apartment (oxid = pid << 32 | tid) left a pipe and an
     * event behind for every thread that had exported an object */
    wsprintfW(endpoint, L"\\pipe\\OLE_%08lx", (ULONG)(*oxid >> 32));
#else
    wsprintfW(endpoint, L"\\pipe\\OLE_%016I64x", *oxid);
#endif
}

typedef struct
{
    IRpcChannelBuffer IRpcChannelBuffer_iface;
    LONG refs;

    DWORD dest_context; /* returned from GetDestCtx */
    void *dest_context_data; /* returned from GetDestCtx */
} RpcChannelBuffer;

typedef struct
{
    RpcChannelBuffer       super; /* superclass */

    RPC_BINDING_HANDLE     bind; /* handle to the remote server */
    OXID                   oxid; /* apartment in which the channel is valid */
    DWORD                  server_pid; /* id of server process */
    HANDLE                 event; /* cached event handle */
    IID                    iid; /* IID of the proxy this belongs to */
} ClientRpcChannelBuffer;

struct dispatch_params
{
    RPCOLEMESSAGE     *msg; /* message */
    IRpcStubBuffer    *stub; /* stub buffer, if applicable */
    IRpcChannelBuffer *chan; /* server channel buffer, if applicable */
    IID                iid; /* ID of interface being called */
    IUnknown          *iface; /* interface being called */
    HANDLE             handle; /* handle that will become signaled when call finishes */
    BOOL               bypass_rpcrt; /* bypass RPC runtime? */
    BOOL               from_other_process; /* the caller is not known to be this process */
    RPC_STATUS         status; /* status (out) */
    HRESULT            hr; /* hresult (out) */
    LONG volatile      started; /* rpc_execute_call has begun to run the call */
    struct queued_msg  queued; /* the entry in the list of blocks queued for an apartment window */
};

struct message_state
{
    RPC_BINDING_HANDLE binding_handle;
    ULONG prefix_data_len;
    SChannelHookCallInfo channel_hook_info;
    BOOL bypass_rpcrt;

    /* client only */
    HWND target_hwnd;
    DWORD target_tid;
    struct dispatch_params params;
};

typedef struct
{
    ULONG conformance; /* NDR */
    GUID id;
    ULONG size;
    /* [size_is((size+7)&~7)] */ unsigned char data[1];
} WIRE_ORPC_EXTENT;

typedef struct
{
    ULONG size;
    ULONG reserved;
    unsigned char extent[1];
} WIRE_ORPC_EXTENT_ARRAY;

typedef struct
{
    ULONG version;
    ULONG flags;
    ULONG reserved1;
    GUID  cid;
    unsigned char extensions[1];
} WIRE_ORPCTHIS;

typedef struct
{
    ULONG flags;
    unsigned char extensions[1];
} WIRE_ORPCTHAT;

struct channel_hook_entry
{
    struct list entry;
    GUID id;
    IChannelHook *hook;
};

struct channel_hook_buffer_data
{
    GUID id;
    ULONG extension_size;
};
void * __RPC_USER MIDL_user_allocate(SIZE_T size)
{
    return malloc(size);
}

void __RPC_USER MIDL_user_free(void *p)
{
    free(p);
}

static LONG WINAPI rpc_filter(EXCEPTION_POINTERS *eptr)
{
    return I_RpcExceptionFilter(eptr->ExceptionRecord->ExceptionCode);
}

static BOOL start_rpcss(void)
{
    SERVICE_STATUS_PROCESS status;
    SC_HANDLE scm, service;
    BOOL ret = FALSE;

    TRACE("\n");

    if (!(scm = OpenSCManagerW(NULL, NULL, 0)))
    {
        ERR("Failed to open service manager\n");
        return FALSE;
    }

    if (!(service = OpenServiceW(scm, L"RpcSs", SERVICE_START | SERVICE_QUERY_STATUS)))
    {
        ERR("Failed to open RpcSs service\n");
        CloseServiceHandle( scm );
        return FALSE;
    }

    if (StartServiceW(service, 0, NULL) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING)
    {
        ULONGLONG start_time = GetTickCount64();
        do
        {
            DWORD dummy;

            if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &dummy))
                break;
            if (status.dwCurrentState == SERVICE_RUNNING)
            {
                ret = TRUE;
                break;
            }
            if (GetTickCount64() - start_time > 30000) break;
            Sleep( 100 );

        } while (status.dwCurrentState == SERVICE_START_PENDING);

        if (status.dwCurrentState != SERVICE_RUNNING)
            WARN("RpcSs failed to start %lu\n", status.dwCurrentState);
    }
    else
        ERR("Failed to start RpcSs service\n");

    CloseServiceHandle(service);
    CloseServiceHandle(scm);
    return ret;
}

static RPC_BINDING_HANDLE get_rpc_handle(unsigned short *protseq, unsigned short *endpoint)
{
    RPC_BINDING_HANDLE handle = NULL;
    RPC_STATUS status;
    RPC_WSTR binding;

    status = RpcStringBindingComposeW(NULL, protseq, NULL, endpoint, NULL, &binding);
    if (status == RPC_S_OK)
    {
        status = RpcBindingFromStringBindingW(binding, &handle);
        RpcStringFreeW(&binding);
    }

    return handle;
}

static RPC_BINDING_HANDLE get_irpcss_handle(void)
{
    static RPC_BINDING_HANDLE irpcss_handle;

    if (!irpcss_handle)
    {
        unsigned short protseq[] = IRPCSS_PROTSEQ;
        unsigned short endpoint[] = IRPCSS_ENDPOINT;

        RPC_BINDING_HANDLE new_handle = get_rpc_handle(protseq, endpoint);
        if (InterlockedCompareExchangePointer(&irpcss_handle, new_handle, NULL))
            /* another thread beat us to it */
            RpcBindingFree(&new_handle);
    }
    return irpcss_handle;
}

static RPC_BINDING_HANDLE get_irot_handle(void)
{
    static RPC_BINDING_HANDLE irot_handle;

    if (!irot_handle)
    {
        unsigned short protseq[] = IROT_PROTSEQ;
        unsigned short endpoint[] = IROT_ENDPOINT;

        RPC_BINDING_HANDLE new_handle = get_rpc_handle(protseq, endpoint);
        if (InterlockedCompareExchangePointer(&irot_handle, new_handle, NULL))
            /* another thread beat us to it */
            RpcBindingFree(&new_handle);
    }
    return irot_handle;
}

#define RPCSS_CALL_START \
    HRESULT hr; \
    for (;;) { \
        __TRY {

#define RPCSS_CALL_END \
        } __EXCEPT(rpc_filter) { \
            hr = HRESULT_FROM_WIN32(GetExceptionCode()); \
        } \
        __ENDTRY \
        if (hr == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE)) { \
            if (start_rpcss()) \
                continue; \
        } \
        break; \
    } \
    return hr;

HRESULT rpcss_get_next_seqid(DWORD *id)
{
    RPCSS_CALL_START
    hr = irpcss_get_thread_seq_id(get_irpcss_handle(), id);
    RPCSS_CALL_END
}

HRESULT WINAPI InternalIrotRegister(const MonikerComparisonData *moniker_data,
        const InterfaceData *object, const InterfaceData *moniker,
        const FILETIME *time, DWORD flags, IrotCookie *cookie, IrotContextHandle *ctxt_handle)
{
    RPCSS_CALL_START
    hr = IrotRegister(get_irot_handle(), moniker_data, object, moniker, time, flags, cookie, ctxt_handle);
    RPCSS_CALL_END
}

HRESULT WINAPI InternalIrotIsRunning(const MonikerComparisonData *moniker_data)
{
    RPCSS_CALL_START
    hr = IrotIsRunning(get_irot_handle(), moniker_data);
    RPCSS_CALL_END
}

HRESULT WINAPI InternalIrotGetObject(const MonikerComparisonData *moniker_data, PInterfaceData *obj,
        IrotCookie *cookie)
{
    RPCSS_CALL_START
    hr = IrotGetObject(get_irot_handle(), moniker_data, obj, cookie);
    RPCSS_CALL_END
}

HRESULT WINAPI InternalIrotNoteChangeTime(IrotCookie cookie, const FILETIME *time)
{
    RPCSS_CALL_START
    hr = IrotNoteChangeTime(get_irot_handle(), cookie, time);
    RPCSS_CALL_END
}

HRESULT WINAPI InternalIrotGetTimeOfLastChange(const MonikerComparisonData *moniker_data, FILETIME *time)
{
    RPCSS_CALL_START
    hr = IrotGetTimeOfLastChange(get_irot_handle(), moniker_data, time);
    RPCSS_CALL_END
}

HRESULT WINAPI InternalIrotEnumRunning(PInterfaceList *list)
{
    RPCSS_CALL_START
    hr = IrotEnumRunning(get_irot_handle(), list);
    RPCSS_CALL_END
}

HRESULT WINAPI InternalIrotRevoke(IrotCookie cookie, IrotContextHandle *ctxt_handle, PInterfaceData *object,
        PInterfaceData *moniker)
{
    RPCSS_CALL_START
    hr = IrotRevoke(get_irot_handle(), cookie, ctxt_handle, object, moniker);
    RPCSS_CALL_END
}

static HRESULT rpcss_server_register(REFCLSID clsid, DWORD flags, MInterfacePointer *obj, unsigned int *cookie,
        void **ctxt_handle)
{
    RPCSS_CALL_START
    hr = irpcss_server_register(get_irpcss_handle(), clsid, flags, obj, cookie, ctxt_handle);
    RPCSS_CALL_END
}

HRESULT rpc_revoke_local_server(unsigned int cookie, void **ctxt_handle)
{
    RPCSS_CALL_START
    hr = irpcss_server_revoke(get_irpcss_handle(), cookie, ctxt_handle);
    RPCSS_CALL_END
}

static HRESULT rpcss_get_class_object(REFCLSID rclsid, PMInterfacePointer *objref)
{
    RPCSS_CALL_START
    hr = irpcss_get_class_object(get_irpcss_handle(), rclsid, objref);
    RPCSS_CALL_END
}

#ifdef __REACTOS__
/* Whether the process runs in an AppContainer (its own token; a thread that impersonates one is not asked) */
static BOOL process_is_app_container(void)
{
    HANDLE token;
    DWORD flag = 0, len;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return FALSE;
    if (!GetTokenInformation(token, TokenIsAppContainer, &flag, sizeof(flag), &len))
        flag = 0;
    CloseHandle(token);
    return flag != 0;
}

/*
 * Whether the calling thread impersonates an AppContainer token. A token that cannot be opened, neither as the
 * process nor as the thread (its DACL does not grant TOKEN_QUERY, or it is at the anonymous level), or cannot be
 * read is taken as one: the launch would otherwise go on with the process token for whatever token it is.
 */
static BOOL thread_is_app_container(void)
{
    HANDLE token;
    DWORD flag = 1, len;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    {
        if (GetLastError() == ERROR_NO_TOKEN)
            return FALSE;
        if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, FALSE, &token))
            return TRUE;
    }
    if (!GetTokenInformation(token, TokenIsAppContainer, &flag, sizeof(flag), &len))
        flag = 1;
    CloseHandle(token);
    return flag != 0;
}

static handle_t launcher_binding(void)
{
    RPC_WSTR binding_str = NULL;
    handle_t binding = NULL;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)DCOMLAUNCH_START_PROTSEQ, NULL, (RPC_WSTR)DCOMLAUNCH_START_ENDPOINT,
                                 NULL, &binding_str) != RPC_S_OK)
        return NULL;
    if (RpcBindingFromStringBindingW(binding_str, &binding) != RPC_S_OK)
        binding = NULL;
    RpcStringFreeW(&binding_str);
    return binding;
}

/*
 * The caller may not start the service (a standard user and most services): as on Windows, the DCOM
 * launcher (LocalSystem) starts the service the machine's registration of the class names.
 */
static HRESULT launcher_start_local_service(REFCLSID rclsid)
{
    handle_t binding;
    HRESULT hr;

    if (!(binding = launcher_binding()))
        return E_FAIL;

    __TRY
    {
        hr = DcomLaunchStartLocalService(binding, rclsid);
    }
    __EXCEPT(rpc_filter)
    {
        hr = HRESULT_FROM_WIN32(GetExceptionCode());
    }
    __ENDTRY

    RpcBindingFree(&binding);
    TRACE("launcher: 0x%08lx\n", hr);
    return hr;
}

/* The launch question, shared by the asking thread and the thread that asks the launcher */
struct launch_check
{
    LONG refs;
    CLSID clsid;
    BOOL wow64;
    HMODULE module;     /* this library, held by the thread until it ends */
    HRESULT answer;
    BOOL answered;      /* the launcher returned answer itself */
    LONG *outstanding;  /* the count of questions this one belongs to */
};

/*
 * Threads asking the launcher. A launcher that never answers keeps each of them; past LAUNCH_CHECKS_MAX no new one
 * is made and the launch goes on as without an answer, so such a launcher costs a process at most that many threads.
 * The questions of threads that use the process's token and those of impersonating threads are counted apart, so
 * that questions of impersonating threads never leave one of the others unasked.
 */
static LONG launch_checks_outstanding, launch_checks_impersonating_outstanding;
#define LAUNCH_CHECKS_MAX 4

static void launch_check_release(struct launch_check *check)
{
    if (InterlockedDecrement(&check->refs))
        return;
    HeapFree(GetProcessHeap(), 0, check);
}

static DWORD WINAPI launch_check_thread(void *arg)
{
    struct launch_check *check = arg;
    HMODULE module = check->module;
    LONG *outstanding = check->outstanding;
    volatile BOOL answered = FALSE;
    volatile HRESULT answer = S_OK;
    handle_t binding;

    /* the asking thread does not impersonate: the launcher sees the process's token, as it would from that thread */
    if ((binding = launcher_binding()))
    {
        __TRY
        {
            answer = DcomLaunchCheckLaunch(binding, &check->clsid, check->wow64);
            answered = TRUE;
        }
        __EXCEPT(rpc_filter)
        {
        }
        __ENDTRY

        RpcBindingFree(&binding);
    }

    check->answer = answer;
    check->answered = answered;
    launch_check_release(check);
    InterlockedDecrement(outstanding);
    /* the asking thread may have stopped waiting: this library stays loaded until here */
    FreeLibraryAndExitThread(module, 0);
    return 0;
}

/*
 * Whether the current user registered the class for itself (in either registry view). The launcher reads only the
 * machine's registration, so for such a class it does not answer for the server that would be launched.
 */
static BOOL class_registered_for_user(REFCLSID rclsid)
{
    static const WCHAR *const paths[] = { L"Software\\Classes\\CLSID\\", L"Software\\Classes\\Wow6432Node\\CLSID\\" };
    WCHAR path[ARRAY_SIZE(L"Software\\Classes\\Wow6432Node\\CLSID\\") + CHARS_IN_GUID];
    HKEY key;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(paths); i++)
    {
        lstrcpyW(path, paths[i]);
        StringFromGUID2(rclsid, path + lstrlenW(path), CHARS_IN_GUID);
        if (!RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key))
        {
            RegCloseKey(key);
            return TRUE;
        }
    }
    return FALSE;
}

/* How long the caller waits for the launcher's answer before it launches as without one */
#define LAUNCH_CHECK_TIMEOUT 10000

/* Whether the first call of CoInitializeSecurity that succeeded asked for cloaking, static or dynamic; later calls
   do not change it */
static LONG com_cloaking, com_cloaking_set;

void rpc_set_cloaking(DWORD capabilities)
{
    if (InterlockedCompareExchange(&com_cloaking_set, 1, 0))
        return;
    InterlockedExchange(&com_cloaking, (capabilities & (EOAC_STATIC_CLOAKING | EOAC_DYNAMIC_CLOAKING)) != 0);
}

/*
 * Whether the DCOM launcher refuses the caller the launch of the class's server (an AppID that denies it). The
 * launcher is asked as the process: the asking thread does not impersonate. A thread that impersonates asks too
 * when the process did not ask for cloaking, since the process is then the one that launches (a NetworkService
 * service impersonating an administrator is refused as NetworkService is); with cloaking it does not ask. The
 * launch itself goes on as before when the launcher does not refuse. Not asked while the thread holds the loader
 * lock (the asking thread could not start). Only an E_ACCESSDENIED that the launcher returns refuses: no answer
 * within LAUNCH_CHECK_TIMEOUT, a call that fails (the launcher not running, or refusing the caller the connection),
 * too many questions still outstanding and a class the user registered for itself all leave the launch to go on. A
 * thread in a single-threaded apartment keeps its messages flowing while it waits, as in its other calls out.
 */
static BOOL launcher_refuses_launch(REFCLSID rclsid)
{
    struct launch_check *check;
    struct apartment *apt;
    HANDLE thread, token;
    DWORD index;
    LONG *outstanding;
    BOOL wow64 = FALSE, refused = FALSE, ended, impersonating = TRUE;

    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
        CloseHandle(token);
    else if (GetLastError() == ERROR_NO_TOKEN)
        impersonating = FALSE;
    if (impersonating && com_cloaking)
        return FALSE;
    if (RtlIsCriticalSectionLockedByThread(NtCurrentTeb()->Peb->LoaderLock))
        return FALSE;
    if (class_registered_for_user(rclsid))
        return FALSE;

    outstanding = impersonating ? &launch_checks_impersonating_outstanding : &launch_checks_outstanding;
    if (InterlockedIncrement(outstanding) > LAUNCH_CHECKS_MAX)
    {
        InterlockedDecrement(outstanding);
        WARN("too many launcher questions outstanding\n");
        return FALSE;
    }
    if (!(check = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*check))))
    {
        InterlockedDecrement(outstanding);
        return FALSE;
    }
    check->refs = 2;
    check->clsid = *rclsid;
    check->outstanding = outstanding;
    IsWow64Process(GetCurrentProcess(), &wow64);
    check->wow64 = wow64;

    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)launch_check_thread, &check->module))
    {
        HeapFree(GetProcessHeap(), 0, check);
        InterlockedDecrement(outstanding);
        return FALSE;
    }
    if (!(thread = CreateThread(NULL, 0, launch_check_thread, check, 0, NULL)))
    {
        FreeLibrary(check->module);
        HeapFree(GetProcessHeap(), 0, check);
        InterlockedDecrement(outstanding);
        return FALSE;
    }

    apt = com_get_current_apt();
    if (apt && !apt->multi_threaded)
        ended = CoWaitForMultipleHandles(0, LAUNCH_CHECK_TIMEOUT, 1, &thread, &index) == S_OK && index == 0;
    else
        ended = WaitForSingleObject(thread, LAUNCH_CHECK_TIMEOUT) == WAIT_OBJECT_0;
    if (ended)
        refused = check->answered && check->answer == E_ACCESSDENIED;
    else
        WARN("no answer from the launcher\n");
    CloseHandle(thread);
    launch_check_release(check);
    TRACE("launch refused: %d\n", refused);
    return refused;
}
#endif

static DWORD start_local_service(const WCHAR *name, DWORD num, LPCWSTR *params)
{
    SC_HANDLE handle, hsvc;
    DWORD r = ERROR_FUNCTION_FAILED;

    TRACE("Starting service %s %ld params\n", debugstr_w(name), num);

    handle = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!handle)
        return r;
    hsvc = OpenServiceW(handle, name, SERVICE_START);
    if (hsvc)
    {
        if(StartServiceW(hsvc, num, params))
            r = ERROR_SUCCESS;
        else
            r = GetLastError();
        if (r == ERROR_SERVICE_ALREADY_RUNNING)
            r = ERROR_SUCCESS;
        CloseServiceHandle(hsvc);
    }
    else
        r = GetLastError();
    CloseServiceHandle(handle);

    TRACE("StartService returned error %lu (%s)\n", r, (r == ERROR_SUCCESS) ? "ok":"failed");

    return r;
}

/*
 * create_local_service()  - start a COM server in a service
 *
 *   To start a Local Service, we read the AppID value under
 * the class's CLSID key, then open the HKCR\\AppId key specified
 * there and check for a LocalService value.
 *
 * Note:  Local Services are not supported under Windows 9x
 */
static HRESULT create_local_service(REFCLSID rclsid)
{
    HRESULT hr;
    WCHAR *name = NULL, *params = NULL, *p;
    LPCWSTR args[16];
    DWORD num_args = 0;
    HKEY hkey;
    LONG r;
    DWORD type, sz;

    TRACE("Attempting to start Local service for %s\n", debugstr_guid(rclsid));

    hr = open_appidkey_from_clsid(rclsid, KEY_READ, &hkey);
    if (FAILED(hr))
        return hr;

    /* Read the LocalService value from the AppID key. Service names are not
     * limited to GUID length (e.g. "GoogleUpdaterInternalService157.0.8089.0"),
     * so size the buffer from the registry. */
    sz = 0;
    r = RegQueryValueExW(hkey, L"LocalService", NULL, &type, NULL, &sz);
    if (r == ERROR_SUCCESS && type == REG_SZ && sz)
    {
        name = calloc(1, sz + sizeof(WCHAR));
        if (name)
            r = RegQueryValueExW(hkey, L"LocalService", NULL, &type, (LPBYTE)name, &sz);
        else
            r = ERROR_OUTOFMEMORY;
    }
    else if (r == ERROR_SUCCESS)
        r = ERROR_FILE_NOT_FOUND;

    if (r == ERROR_SUCCESS && type == REG_SZ)
    {
        /* Windows documents "ServiceParameters"; Wine used "ServiceParams".
         * The string is split on spaces into service arguments. */
        static const WCHAR *param_names[] = { L"ServiceParameters", L"ServiceParams" };
        unsigned int i;

        for (i = 0; i < ARRAY_SIZE(param_names) && !params; i++)
        {
            sz = 0;
            r = RegQueryValueExW(hkey, param_names[i], NULL, &type, NULL, &sz);
            if (r == ERROR_SUCCESS && type == REG_SZ && sz > sizeof(WCHAR))
            {
                params = calloc(1, sz + sizeof(WCHAR));
                if (params && RegQueryValueExW(hkey, param_names[i], NULL, &type, (LPBYTE)params, &sz))
                {
                    free(params);
                    params = NULL;
                }
            }
        }

        for (p = params; p && *p && num_args < ARRAY_SIZE(args); )
        {
            while (*p == ' ') *p++ = 0;
            if (!*p) break;
            args[num_args++] = p;
            while (*p && *p != ' ') p++;
        }

        TRACE("LocalService %s, %lu argument(s)\n", debugstr_w(name), num_args);
        r = start_local_service(name, num_args, num_args ? args : NULL);
#ifdef __REACTOS__
        if (r == ERROR_ACCESS_DENIED)
        {
            /* the launcher answers E_ACCESSDENIED when the caller may not launch the service */
            HRESULT launch_hr = launcher_start_local_service(rclsid);

            if (SUCCEEDED(launch_hr))
                r = ERROR_SUCCESS;
            else if (launch_hr == E_ACCESSDENIED)
                hr = E_ACCESSDENIED;
        }
#endif
        if (r != ERROR_SUCCESS && hr != E_ACCESSDENIED)
            hr = REGDB_E_CLASSNOTREG; /* FIXME: check retval */
    }
    else
    {
        WARN("No LocalService value\n");
        hr = REGDB_E_CLASSNOTREG; /* FIXME: check retval */
    }
    free(name);
    free(params);
    RegCloseKey(hkey);

    return hr;
}

static HRESULT create_server(REFCLSID rclsid, HANDLE *process)
{
    static const WCHAR  embeddingW[] = L" -Embedding";
    HKEY                key;
    int                 arch = (sizeof(void *) > sizeof(int)) ? 64 : 32;
    REGSAM              opposite = (arch == 64) ? KEY_WOW64_32KEY : KEY_WOW64_64KEY;
    BOOL                is_wow64 = FALSE, is_opposite = FALSE;
    HRESULT             hr;
    WCHAR               command[MAX_PATH + ARRAY_SIZE(embeddingW)];
    DWORD               size = (MAX_PATH+1) * sizeof(WCHAR);
    STARTUPINFOW        sinfo;
    PROCESS_INFORMATION pinfo;
    LONG ret;

    TRACE("Attempting to start server for %s\n", debugstr_guid(rclsid));

    hr = open_key_for_clsid(rclsid, L"LocalServer32", KEY_READ, &key);
    if (FAILED(hr) && (arch == 64 || (IsWow64Process(GetCurrentProcess(), &is_wow64) && is_wow64)))
    {
        hr = open_key_for_clsid(rclsid, L"LocalServer32", opposite | KEY_READ, &key);
        is_opposite = TRUE;
    }
    if (FAILED(hr))
    {
        ERR("class %s not registered\n", debugstr_guid(rclsid));
        return hr;
    }

    ret = RegQueryValueExW(key, NULL, NULL, NULL, (LPBYTE)command, &size);
    RegCloseKey(key);
    if (ret)
    {
        WARN("No default value for LocalServer32 key\n");
        return REGDB_E_CLASSNOTREG; /* FIXME: check retval */
    }

    memset(&sinfo, 0, sizeof(sinfo));
    sinfo.cb = sizeof(sinfo);

    /* EXE servers are started with the -Embedding switch. */

    lstrcatW(command, embeddingW);

    TRACE("activating local server %s for %s\n", debugstr_w(command), debugstr_guid(rclsid));

    /* FIXME: Win2003 supports a ServerExecutable value that is passed into
     * CreateProcess */
    if (is_opposite)
    {
        void *cookie;
        Wow64DisableWow64FsRedirection(&cookie);
        if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &sinfo, &pinfo))
        {
            WARN("failed to run local server %s\n", debugstr_w(command));
            hr = HRESULT_FROM_WIN32(GetLastError());
        }
        Wow64RevertWow64FsRedirection(cookie);
        if (FAILED(hr)) return hr;
    }
    else if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &sinfo, &pinfo))
    {
        WARN("failed to run local server %s\n", debugstr_w(command));
        return HRESULT_FROM_WIN32(GetLastError());
    }
    *process = pinfo.hProcess;
    CloseHandle(pinfo.hThread);

    return S_OK;
}

static HRESULT create_surrogate_server(REFCLSID rclsid, HANDLE *process)
{
    static const WCHAR processidW[] = L" /PROCESSID:";
    HKEY key;
    int arch = (sizeof(void *) > sizeof(int)) ? 64 : 32;
    REGSAM opposite = (arch == 64) ? KEY_WOW64_32KEY : KEY_WOW64_64KEY;
    BOOL is_wow64 = FALSE, is_opposite = FALSE;
    HRESULT hr;
    WCHAR command[MAX_PATH + ARRAY_SIZE(processidW) + CHARS_IN_GUID];
    DWORD size;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    LONG ret;

    TRACE("Attempting to start surrogate server for %s\n", debugstr_guid(rclsid));

    hr = open_key_for_clsid(rclsid, NULL, KEY_READ, &key);
    if (FAILED(hr) && (arch == 64 || (IsWow64Process(GetCurrentProcess(), &is_wow64) && is_wow64)))
        hr = open_key_for_clsid(rclsid, NULL, opposite | KEY_READ, &key);
    if (FAILED(hr)) return hr;
    RegCloseKey(key);

    hr = open_appidkey_from_clsid(rclsid, KEY_READ, &key);
    if (FAILED(hr) && (arch == 64 || (IsWow64Process(GetCurrentProcess(), &is_wow64) && is_wow64)))
    {
        hr = open_appidkey_from_clsid(rclsid, opposite | KEY_READ, &key);
        if (FAILED(hr)) return hr;
        is_opposite = TRUE;
    }

    size = (MAX_PATH + 1) * sizeof(WCHAR);
    ret = RegQueryValueExW(key, L"DllSurrogate", NULL, NULL, (LPBYTE)command, &size);
    RegCloseKey(key);
    if (ret || !size || !command[0])
    {
        TRACE("No value for DllSurrogate key\n");

        /* The surrogate matches the bitness of the registry view the class was found in. */
        if (is_opposite && arch == 64)
        {
            GetSystemWow64DirectoryW(command, MAX_PATH - ARRAY_SIZE(L"\\dllhost.exe"));
        }
        else if (is_opposite)
        {
            /* 32-bit client, 64-bit class: the native System32 (not redirected, see below) */
            GetWindowsDirectoryW(command, MAX_PATH - ARRAY_SIZE(L"\\system32\\dllhost.exe"));
            wcscat(command, L"\\system32");
        }
        else
        {
            GetSystemDirectoryW(command, MAX_PATH - ARRAY_SIZE(L"\\dllhost.exe"));
        }

        wcscat(command, L"\\dllhost.exe");
    }

    /* Surrogate EXE servers are started with the /PROCESSID:{GUID} switch. */
    wcscat(command, processidW);
    StringFromGUID2(rclsid, command + wcslen(command), CHARS_IN_GUID);

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);

    TRACE("Activating surrogate local server %s\n", debugstr_w(command));

    if (is_opposite)
    {
        void *cookie;
        Wow64DisableWow64FsRedirection(&cookie);
        if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &si, &pi))
        {
            WARN("failed to run surrogate local server %s\n", debugstr_w(command));
            hr = HRESULT_FROM_WIN32(GetLastError());
        }
        Wow64RevertWow64FsRedirection(cookie);
    }
    else if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &si, &pi))
    {
        WARN("failed to run surrogate local server %s\n", debugstr_w(command));
        hr = HRESULT_FROM_WIN32(GetLastError());
    }

    if (FAILED(hr)) return hr;

    *process = pi.hProcess;
    CloseHandle(pi.hThread);

    return S_OK;
}

#ifdef __REACTOS__
/* whether the class has an InprocServer32 key in either registry view */
static BOOL has_inproc_server(REFCLSID rclsid)
{
    static const REGSAM views[] = { KEY_WOW64_64KEY, KEY_WOW64_32KEY };
    unsigned int i;
    HKEY key;

    for (i = 0; i < ARRAY_SIZE(views); i++)
    {
        if (SUCCEEDED(open_key_for_clsid(rclsid, L"InprocServer32", views[i] | KEY_READ, &key)))
        {
            RegCloseKey(key);
            return TRUE;
        }
    }
    return FALSE;
}

/* whether the class's AppID names a surrogate of its own (a DllSurrogate value that is not empty), found as
   create_surrogate_server finds it */
static BOOL has_custom_surrogate(REFCLSID rclsid)
{
    REGSAM opposite = (sizeof(void *) > sizeof(int)) ? KEY_WOW64_32KEY : KEY_WOW64_64KEY;
    BOOL is_wow64 = FALSE;
    WCHAR surrogate[MAX_PATH + 1];
    DWORD size = sizeof(surrogate), type;
    HKEY key;
    LONG ret;

    if (FAILED(open_appidkey_from_clsid(rclsid, KEY_READ, &key)))
    {
        if (!(sizeof(void *) > sizeof(int)) && !(IsWow64Process(GetCurrentProcess(), &is_wow64) && is_wow64))
            return FALSE;
        if (FAILED(open_appidkey_from_clsid(rclsid, opposite | KEY_READ, &key)))
            return FALSE;
    }
    ret = RegQueryValueExW(key, L"DllSurrogate", NULL, &type, (LPBYTE)surrogate, &size);
    RegCloseKey(key);
    return !ret && size >= sizeof(WCHAR) && surrogate[0];
}
#endif

static HRESULT rpc_get_local_class_object_once(REFCLSID rclsid, REFIID riid, void **obj)
{
    PMInterfacePointer objref = NULL;
    IServiceProvider *local_server;
    IStream *stream = NULL;
    ULARGE_INTEGER newpos;
    LARGE_INTEGER seekto;
    HANDLE process = 0;
    DWORD begin = GetTickCount(), interval = 10, launch_ticks = 0;
    BOOL launched = FALSE, timed_out = FALSE;
    ULONG length;
    HRESULT hr;
    static const DWORD MAXWAIT = 30000; /* 30 seconds */

    TRACE("clsid %s, riid %s\n", debugstr_guid(rclsid), debugstr_guid(riid));

    for (;;)
    {
        DWORD index, start_ticks;

        if (SUCCEEDED(hr = rpcss_get_class_object(rclsid, &objref)))
            break;

#ifdef __REACTOS__
        /* rpcss's endpoint refuses an AppContainer process, so no class object can ever reach it: the activation
         * ends with the refusal, and no service, local server or surrogate is started for it */
        if (!launched && hr == E_ACCESSDENIED && process_is_app_container())
            return E_ACCESSDENIED;

        /* A thread that impersonates an AppContainer token starts no server for a class that is not running:
         * no service, local server or surrogate, and the activation ends with E_OUTOFMEMORY, as on Windows */
        if (!launched && thread_is_app_container())
            return E_OUTOFMEMORY;
#endif

        if (!launched)
        {
            HRESULT service_hr;

#ifdef __REACTOS__
            /* the class's AppID refuses this caller the launch of its server: nothing is started */
            if (launcher_refuses_launch(rclsid))
                return E_ACCESSDENIED;
#endif

            if ((service_hr = hr = create_local_service(rclsid)) && (hr = create_server(rclsid, &process)))
            {
#ifdef __REACTOS__
                /* The launch of the class's LocalService was refused and the class has no local server. The
                 * default surrogate loads the class's in-process server; without one it would only start and end,
                 * and the caller would get E_NOINTERFACE instead of the refusal. A surrogate the AppID names is
                 * still started, as before */
                if (service_hr == E_ACCESSDENIED && !has_inproc_server(rclsid) && !has_custom_surrogate(rclsid))
                    return E_ACCESSDENIED;
#endif
                if ((hr = create_surrogate_server(rclsid, &process)))
                    return hr;
            }
            launched = TRUE;
            launch_ticks = GetTickCount();
        }

        if (GetTickCount() - begin >= MAXWAIT)
        {
            timed_out = TRUE;
            break;
        }

        /* A server that was just started registers its class within a few hundred milliseconds, and a client
         * that has asked for it must not sit out a fixed second after that (the handoff of Edge Update waited
         * for its update service this way, and lost the install lock to the update worker that the service
         * started in the meantime). Ask rpcss again after a short pause, pumping messages, that grows to
         * 100 ms. A server process that ends within the first second of the wait has failed to start. */
        start_ticks = GetTickCount();
        do
        {
            if (SUCCEEDED(CoWaitForMultipleHandles(0, interval, (process != 0), &process, &index)) && process && !index)
            {
                WARN("Server for %s failed to start.\n", debugstr_guid(rclsid));
                CloseHandle(process);
                return E_NOINTERFACE;
            }
            if (GetTickCount() - start_ticks < interval)
                Sleep(1);
        } while (GetTickCount() - start_ticks < interval);

        if (process && GetTickCount() - launch_ticks >= 1000)
        {
            CloseHandle(process);
            process = 0;
        }
        if (interval < 100)
            interval = min(interval * 2, 100);
    }

    if (process) CloseHandle(process);

    if (!objref || timed_out)
        return E_NOINTERFACE;

    if (SUCCEEDED(hr = CreateStreamOnHGlobal(0, TRUE, &stream)))
        hr = IStream_Write(stream, objref->abData, objref->ulCntData, &length);

    MIDL_user_free(objref);

    if (SUCCEEDED(hr))
    {
        seekto.QuadPart = 0;
        IStream_Seek(stream, seekto, STREAM_SEEK_SET, &newpos);

        TRACE("Unmarshalling local server.\n");
        hr = CoUnmarshalInterface(stream, &IID_IServiceProvider, (void **)&local_server);
        if (SUCCEEDED(hr))
        {
            hr = IServiceProvider_QueryService(local_server, rclsid, riid, obj);
            IServiceProvider_Release(local_server);
        }
    }

    if (stream)
        IStream_Release(stream);

    return hr;
}

/* The server of a registration that rpcss has not purged yet is dead: its endpoint is gone. */
static BOOL is_dead_server_error(HRESULT hr)
{
    return hr == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) || hr == HRESULT_FROM_WIN32(RPC_S_CALL_FAILED) ||
           hr == HRESULT_FROM_WIN32(RPC_S_CALL_FAILED_DNE) || hr == RPC_E_DISCONNECTED;
}

HRESULT rpc_get_local_class_object(REFCLSID rclsid, REFIID riid, void **obj)
{
    int retries = 0;
    HRESULT hr;

    /* rpcss drops the registrations of a process when it dies, which can take a moment
     * after the process is gone; the next try then finds nothing and starts a new server.
     * The retries are bounded: a server that keeps dying in QueryService (a crash, rather than
     * a stale registration) is relaunched at most 51 times before the error is returned.
     * The pause pumps messages, so an STA caller stays responsive. */
    while (is_dead_server_error(hr = rpc_get_local_class_object_once(rclsid, riid, obj)) && retries++ < 50)
    {
        DWORD start_ticks = GetTickCount(), index;

        TRACE("server of %s is gone (%#lx), trying again\n", debugstr_guid(rclsid), hr);
        do
        {
            CoWaitForMultipleHandles(0, 100, 0, NULL, &index);
        } while (GetTickCount() - start_ticks < 100);
    }
    return hr;
}

HRESULT rpc_register_local_server(REFCLSID clsid, IStream *stream, DWORD flags, unsigned int *cookie,
        void **ctxt_handle)
{
    MInterfacePointer *obj;
    const void *ptr;
    HGLOBAL hmem;
    SIZE_T size;
    HRESULT hr;

    TRACE("%s, %#lx\n", debugstr_guid(clsid), flags);

    hr = GetHGlobalFromStream(stream, &hmem);
    if (FAILED(hr)) return hr;

    size = GlobalSize(hmem);
    if (!(obj = malloc(FIELD_OFFSET(MInterfacePointer, abData[size]))))
        return E_OUTOFMEMORY;
    obj->ulCntData = size;
    ptr = GlobalLock(hmem);
    memcpy(obj->abData, ptr, size);
    GlobalUnlock(hmem);

    hr = rpcss_server_register(clsid, flags, obj, cookie, ctxt_handle);

    free(obj);

    return hr;
}

static HRESULT unmarshal_ORPCTHAT(RPC_MESSAGE *msg, ORPCTHAT *orpcthat, ORPC_EXTENT_ARRAY *orpc_ext_array,
        WIRE_ORPC_EXTENT **first_wire_orpc_extent);

/* Channel Hook Functions */

static ULONG ChannelHooks_ClientGetSize(SChannelHookCallInfo *info, struct channel_hook_buffer_data **data,
        unsigned int *hook_count, ULONG *extension_count)
{
    struct channel_hook_entry *entry;
    ULONG total_size = 0;
    unsigned int hook_index = 0;

    *hook_count = 0;
    *extension_count = 0;

    EnterCriticalSection(&csChannelHook);

    LIST_FOR_EACH_ENTRY(entry, &channel_hooks, struct channel_hook_entry, entry)
        (*hook_count)++;

    if (*hook_count)
        *data = malloc(*hook_count * sizeof(struct channel_hook_buffer_data));
    else
        *data = NULL;

    LIST_FOR_EACH_ENTRY(entry, &channel_hooks, struct channel_hook_entry, entry)
    {
        ULONG extension_size = 0;

        IChannelHook_ClientGetSize(entry->hook, &entry->id, &info->iid, &extension_size);

        TRACE("%s: extension_size = %lu\n", debugstr_guid(&entry->id), extension_size);

        extension_size = (extension_size+7)&~7;
        (*data)[hook_index].id = entry->id;
        (*data)[hook_index].extension_size = extension_size;

        /* an extension is only put onto the wire if it has data to write */
        if (extension_size)
        {
            total_size += FIELD_OFFSET(WIRE_ORPC_EXTENT, data[extension_size]);
            (*extension_count)++;
        }

        hook_index++;
    }

    LeaveCriticalSection(&csChannelHook);

    return total_size;
}

static unsigned char * ChannelHooks_ClientFillBuffer(SChannelHookCallInfo *info,
    unsigned char *buffer, struct channel_hook_buffer_data *data,
    unsigned int hook_count)
{
    struct channel_hook_entry *entry;

    EnterCriticalSection(&csChannelHook);

    LIST_FOR_EACH_ENTRY(entry, &channel_hooks, struct channel_hook_entry, entry)
    {
        unsigned int i;
        ULONG extension_size = 0;
        WIRE_ORPC_EXTENT *wire_orpc_extent = (WIRE_ORPC_EXTENT *)buffer;

        for (i = 0; i < hook_count; i++)
            if (IsEqualGUID(&entry->id, &data[i].id))
                extension_size = data[i].extension_size;

        /* an extension is only put onto the wire if it has data to write */
        if (!extension_size)
            continue;

        IChannelHook_ClientFillBuffer(entry->hook, &entry->id, &info->iid,
            &extension_size, buffer + FIELD_OFFSET(WIRE_ORPC_EXTENT, data[0]));

        TRACE("%s: extension_size = %lu\n", debugstr_guid(&entry->id), extension_size);

        /* FIXME: set unused portion of wire_orpc_extent->data to 0? */

        wire_orpc_extent->conformance = (extension_size+7)&~7;
        wire_orpc_extent->size = extension_size;
        wire_orpc_extent->id = entry->id;
        buffer += FIELD_OFFSET(WIRE_ORPC_EXTENT, data[wire_orpc_extent->conformance]);
    }

    LeaveCriticalSection(&csChannelHook);

    return buffer;
}

static void ChannelHooks_ServerNotify(SChannelHookCallInfo *info,
    DWORD lDataRep, WIRE_ORPC_EXTENT *first_wire_orpc_extent,
    ULONG extension_count)
{
    struct channel_hook_entry *entry;
    ULONG i;

    EnterCriticalSection(&csChannelHook);

    LIST_FOR_EACH_ENTRY(entry, &channel_hooks, struct channel_hook_entry, entry)
    {
        WIRE_ORPC_EXTENT *wire_orpc_extent;
        for (i = 0, wire_orpc_extent = first_wire_orpc_extent;
             i < extension_count;
             i++, wire_orpc_extent = (WIRE_ORPC_EXTENT *)&wire_orpc_extent->data[wire_orpc_extent->conformance])
        {
            if (IsEqualGUID(&entry->id, &wire_orpc_extent->id))
                break;
        }
        if (i == extension_count) wire_orpc_extent = NULL;

        IChannelHook_ServerNotify(entry->hook, &entry->id, &info->iid,
            wire_orpc_extent ? wire_orpc_extent->size : 0,
            wire_orpc_extent ? wire_orpc_extent->data : NULL,
            lDataRep);
    }

    LeaveCriticalSection(&csChannelHook);
}

static ULONG ChannelHooks_ServerGetSize(SChannelHookCallInfo *info,
                                        struct channel_hook_buffer_data **data, unsigned int *hook_count,
                                        ULONG *extension_count)
{
    struct channel_hook_entry *entry;
    ULONG total_size = 0;
    unsigned int hook_index = 0;

    *hook_count = 0;
    *extension_count = 0;

    EnterCriticalSection(&csChannelHook);

    LIST_FOR_EACH_ENTRY(entry, &channel_hooks, struct channel_hook_entry, entry)
        (*hook_count)++;

    if (*hook_count)
        *data = malloc(*hook_count * sizeof(struct channel_hook_buffer_data));
    else
        *data = NULL;

    LIST_FOR_EACH_ENTRY(entry, &channel_hooks, struct channel_hook_entry, entry)
    {
        ULONG extension_size = 0;

        IChannelHook_ServerGetSize(entry->hook, &entry->id, &info->iid, S_OK,
                                   &extension_size);

        TRACE("%s: extension_size = %lu\n", debugstr_guid(&entry->id), extension_size);

        extension_size = (extension_size+7)&~7;
        (*data)[hook_index].id = entry->id;
        (*data)[hook_index].extension_size = extension_size;

        /* an extension is only put onto the wire if it has data to write */
        if (extension_size)
        {
            total_size += FIELD_OFFSET(WIRE_ORPC_EXTENT, data[extension_size]);
            (*extension_count)++;
        }

        hook_index++;
    }

    LeaveCriticalSection(&csChannelHook);

    return total_size;
}

static unsigned char * ChannelHooks_ServerFillBuffer(SChannelHookCallInfo *info,
                                                     unsigned char *buffer, struct channel_hook_buffer_data *data,
                                                     unsigned int hook_count)
{
    struct channel_hook_entry *entry;

    EnterCriticalSection(&csChannelHook);

    LIST_FOR_EACH_ENTRY(entry, &channel_hooks, struct channel_hook_entry, entry)
    {
        unsigned int i;
        ULONG extension_size = 0;
        WIRE_ORPC_EXTENT *wire_orpc_extent = (WIRE_ORPC_EXTENT *)buffer;

        for (i = 0; i < hook_count; i++)
            if (IsEqualGUID(&entry->id, &data[i].id))
                extension_size = data[i].extension_size;

        /* an extension is only put onto the wire if it has data to write */
        if (!extension_size)
            continue;

        IChannelHook_ServerFillBuffer(entry->hook, &entry->id, &info->iid,
                                      &extension_size, buffer + FIELD_OFFSET(WIRE_ORPC_EXTENT, data[0]),
                                      S_OK);

        TRACE("%s: extension_size = %lu\n", debugstr_guid(&entry->id), extension_size);

        /* FIXME: set unused portion of wire_orpc_extent->data to 0? */

        wire_orpc_extent->conformance = (extension_size+7)&~7;
        wire_orpc_extent->size = extension_size;
        wire_orpc_extent->id = entry->id;
        buffer += FIELD_OFFSET(WIRE_ORPC_EXTENT, data[wire_orpc_extent->conformance]);
    }

    LeaveCriticalSection(&csChannelHook);

    return buffer;
}

static void ChannelHooks_ClientNotify(SChannelHookCallInfo *info,
                                      DWORD lDataRep, WIRE_ORPC_EXTENT *first_wire_orpc_extent,
                                      ULONG extension_count, HRESULT hrFault)
{
    struct channel_hook_entry *entry;
    ULONG i;

    EnterCriticalSection(&csChannelHook);

    LIST_FOR_EACH_ENTRY(entry, &channel_hooks, struct channel_hook_entry, entry)
    {
        WIRE_ORPC_EXTENT *wire_orpc_extent;
        for (i = 0, wire_orpc_extent = first_wire_orpc_extent;
             i < extension_count;
             i++, wire_orpc_extent = (WIRE_ORPC_EXTENT *)&wire_orpc_extent->data[wire_orpc_extent->conformance])
        {
            if (IsEqualGUID(&entry->id, &wire_orpc_extent->id))
                break;
        }
        if (i == extension_count) wire_orpc_extent = NULL;

        IChannelHook_ClientNotify(entry->hook, &entry->id, &info->iid,
                                  wire_orpc_extent ? wire_orpc_extent->size : 0,
                                  wire_orpc_extent ? wire_orpc_extent->data : NULL,
                                  lDataRep, hrFault);
    }

    LeaveCriticalSection(&csChannelHook);
}

HRESULT rpc_register_channel_hook(REFGUID rguid, IChannelHook *hook)
{
    struct channel_hook_entry *entry;

    entry = malloc(sizeof(*entry));
    if (!entry)
        return E_OUTOFMEMORY;

    entry->id = *rguid;
    entry->hook = hook;
    IChannelHook_AddRef(hook);

    EnterCriticalSection(&csChannelHook);
    list_add_tail(&channel_hooks, &entry->entry);
    LeaveCriticalSection(&csChannelHook);

    return S_OK;
}

void rpc_unregister_channel_hooks(void)
{
    struct channel_hook_entry *cursor;
    struct channel_hook_entry *cursor2;

    EnterCriticalSection(&csChannelHook);
    LIST_FOR_EACH_ENTRY_SAFE(cursor, cursor2, &channel_hooks, struct channel_hook_entry, entry)
        free(cursor);
    LeaveCriticalSection(&csChannelHook);
    DeleteCriticalSection(&csChannelHook);
    DeleteCriticalSection(&csRegIf);
}

/* RPC Channel Buffer Functions */

static HRESULT WINAPI RpcChannelBuffer_QueryInterface(IRpcChannelBuffer *iface, REFIID riid, LPVOID *ppv)
{
    *ppv = NULL;
    if (IsEqualIID(riid,&IID_IRpcChannelBuffer) || IsEqualIID(riid,&IID_IUnknown))
    {
        *ppv = iface;
        IRpcChannelBuffer_AddRef(iface);
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI RpcChannelBuffer_AddRef(LPRPCCHANNELBUFFER iface)
{
    RpcChannelBuffer *This = (RpcChannelBuffer *)iface;
    return InterlockedIncrement(&This->refs);
}

static ULONG WINAPI ServerRpcChannelBuffer_Release(LPRPCCHANNELBUFFER iface)
{
    RpcChannelBuffer *This = (RpcChannelBuffer *)iface;
    ULONG ref;

    ref = InterlockedDecrement(&This->refs);
    if (ref)
        return ref;

    free(This);
    return 0;
}

static ULONG WINAPI ClientRpcChannelBuffer_Release(LPRPCCHANNELBUFFER iface)
{
    ClientRpcChannelBuffer *This = (ClientRpcChannelBuffer *)iface;
    ULONG ref;

    ref = InterlockedDecrement(&This->super.refs);
    if (ref)
        return ref;

    if (This->event) CloseHandle(This->event);
    RpcBindingFree(&This->bind);
    free(This);
    return 0;
}

static HRESULT WINAPI ServerRpcChannelBuffer_GetBuffer(LPRPCCHANNELBUFFER iface, RPCOLEMESSAGE* olemsg, REFIID riid)
{
    RpcChannelBuffer *This = (RpcChannelBuffer *)iface;
    RPC_MESSAGE *msg = (RPC_MESSAGE *)olemsg;
    RPC_STATUS status;
    ORPCTHAT *orpcthat;
    struct message_state *message_state;
    ULONG extensions_size;
    struct channel_hook_buffer_data *channel_hook_data;
    unsigned int channel_hook_count;
    ULONG extension_count;

    TRACE("(%p)->(%p,%s)\n", This, olemsg, debugstr_guid(riid));

    message_state = msg->Handle;
    /* restore the binding handle and the real start of data */
    msg->Handle = message_state->binding_handle;
    msg->Buffer = (char *)msg->Buffer - message_state->prefix_data_len;

    extensions_size = ChannelHooks_ServerGetSize(&message_state->channel_hook_info,
                                                 &channel_hook_data, &channel_hook_count, &extension_count);

    msg->BufferLength += FIELD_OFFSET(WIRE_ORPCTHAT, extensions) + sizeof(DWORD);
    if (extensions_size)
    {
        msg->BufferLength += FIELD_OFFSET(WIRE_ORPC_EXTENT_ARRAY, extent[2*sizeof(DWORD) + extensions_size]);
        if (extension_count & 1)
            msg->BufferLength += FIELD_OFFSET(WIRE_ORPC_EXTENT, data[0]);
    }

    if (message_state->bypass_rpcrt)
    {
        msg->Buffer = malloc(msg->BufferLength);
        if (msg->Buffer)
            status = RPC_S_OK;
        else
        {
            free(channel_hook_data);
            return E_OUTOFMEMORY;
        }
    }
    else
        status = I_RpcGetBuffer(msg);

    orpcthat = msg->Buffer;
    msg->Buffer = (char *)msg->Buffer + FIELD_OFFSET(WIRE_ORPCTHAT, extensions);

    orpcthat->flags = ORPCF_NULL /* FIXME? */;

    /* NDR representation of orpcthat->extensions */
    *(DWORD *)msg->Buffer = extensions_size ? 1 : 0;
    msg->Buffer = (char *)msg->Buffer + sizeof(DWORD);

    if (extensions_size)
    {
        WIRE_ORPC_EXTENT_ARRAY *orpc_extent_array = msg->Buffer;
        orpc_extent_array->size = extension_count;
        orpc_extent_array->reserved = 0;
        msg->Buffer = (char *)msg->Buffer + FIELD_OFFSET(WIRE_ORPC_EXTENT_ARRAY, extent);
        /* NDR representation of orpc_extent_array->extent */
        *(DWORD *)msg->Buffer = 1;
        msg->Buffer = (char *)msg->Buffer + sizeof(DWORD);
        /* NDR representation of [size_is] attribute of orpc_extent_array->extent */
        *(DWORD *)msg->Buffer = (extension_count + 1) & ~1;
        msg->Buffer = (char *)msg->Buffer + sizeof(DWORD);

        msg->Buffer = ChannelHooks_ServerFillBuffer(&message_state->channel_hook_info,
                                                    msg->Buffer, channel_hook_data, channel_hook_count);

        /* we must add a dummy extension if there is an odd extension
         * count to meet the contract specified by the size_is attribute */
        if (extension_count & 1)
        {
            WIRE_ORPC_EXTENT *wire_orpc_extent = msg->Buffer;
            wire_orpc_extent->conformance = 0;
            wire_orpc_extent->id = GUID_NULL;
            wire_orpc_extent->size = 0;
            msg->Buffer = (char *)msg->Buffer + FIELD_OFFSET(WIRE_ORPC_EXTENT, data[0]);
        }
    }

    free(channel_hook_data);

    /* store the prefixed data length so that we can restore the real buffer
     * later */
    message_state->prefix_data_len = (char *)msg->Buffer - (char *)orpcthat;
    msg->BufferLength -= message_state->prefix_data_len;
    /* save away the message state again */
    msg->Handle = message_state;

    TRACE("-- %ld\n", status);

    return HRESULT_FROM_WIN32(status);
}

static HANDLE ClientRpcChannelBuffer_GetEventHandle(ClientRpcChannelBuffer *This)
{
    HANDLE event = InterlockedExchangePointer(&This->event, NULL);

    /* Note: must be auto-reset event so we can reuse it without a call
    * to ResetEvent */
    if (!event) event = CreateEventW(NULL, FALSE, FALSE, NULL);

    return event;
}

static void ClientRpcChannelBuffer_ReleaseEventHandle(ClientRpcChannelBuffer *This, HANDLE event)
{
    if (InterlockedCompareExchangePointer(&This->event, event, NULL))
        /* already a handle cached in This */
        CloseHandle(event);
}

static HRESULT WINAPI ClientRpcChannelBuffer_GetBuffer(LPRPCCHANNELBUFFER iface, RPCOLEMESSAGE* olemsg, REFIID riid)
{
    ClientRpcChannelBuffer *This = (ClientRpcChannelBuffer *)iface;
    RPC_MESSAGE *msg = (RPC_MESSAGE *)olemsg;
    RPC_CLIENT_INTERFACE *cif;
    RPC_STATUS status;
    ORPCTHIS *orpcthis;
    struct message_state *message_state;
    ULONG extensions_size;
    struct channel_hook_buffer_data *channel_hook_data;
    unsigned int channel_hook_count;
    ULONG extension_count;
    IPID ipid;
    HRESULT hr;
    struct apartment *apt = NULL;

    TRACE("(%p)->(%p,%s)\n", This, olemsg, debugstr_guid(riid));

    cif = calloc(1, sizeof(RPC_CLIENT_INTERFACE));
    if (!cif)
        return E_OUTOFMEMORY;

    message_state = malloc(sizeof(*message_state));
    if (!message_state)
    {
        free(cif);
        return E_OUTOFMEMORY;
    }

    cif->Length = sizeof(RPC_CLIENT_INTERFACE);
    /* RPC interface ID = COM interface ID */
    cif->InterfaceId.SyntaxGUID = This->iid;
    /* COM objects always have a version of 0.0 */
    cif->InterfaceId.SyntaxVersion.MajorVersion = 0;
    cif->InterfaceId.SyntaxVersion.MinorVersion = 0;
    msg->Handle = This->bind;
    msg->RpcInterfaceInformation = cif;

    message_state->prefix_data_len = 0;
    message_state->binding_handle = This->bind;

    message_state->channel_hook_info.iid = *riid;
    message_state->channel_hook_info.cbSize = sizeof(message_state->channel_hook_info);
    CoGetCurrentLogicalThreadId(&message_state->channel_hook_info.uCausality);
    message_state->channel_hook_info.dwServerPid = This->server_pid;
    message_state->channel_hook_info.iMethod = msg->ProcNum & ~RPC_FLAGS_VALID_BIT;
    message_state->channel_hook_info.pObject = NULL; /* only present on server-side */
    message_state->target_hwnd = NULL;
    message_state->target_tid = 0;
    memset(&message_state->params, 0, sizeof(message_state->params));

    extensions_size = ChannelHooks_ClientGetSize(&message_state->channel_hook_info,
        &channel_hook_data, &channel_hook_count, &extension_count);

    msg->BufferLength += FIELD_OFFSET(WIRE_ORPCTHIS, extensions) + sizeof(DWORD);
    if (extensions_size)
    {
        msg->BufferLength += FIELD_OFFSET(WIRE_ORPC_EXTENT_ARRAY, extent[2*sizeof(DWORD) + extensions_size]);
        if (extension_count & 1)
            msg->BufferLength += FIELD_OFFSET(WIRE_ORPC_EXTENT, data[0]);
    }

    RpcBindingInqObject(message_state->binding_handle, &ipid);
    hr = ipid_get_dispatch_params(&ipid, &apt, NULL, &message_state->params.stub,
                                  &message_state->params.chan,
                                  &message_state->params.iid,
                                  &message_state->params.iface);
    if (hr == S_OK)
    {
        /* stub, chan, iface and iid are unneeded in multi-threaded case as we go
         * via the RPC runtime */
        if (apt->multi_threaded)
        {
            IRpcStubBuffer_Release(message_state->params.stub);
            message_state->params.stub = NULL;
            IRpcChannelBuffer_Release(message_state->params.chan);
            message_state->params.chan = NULL;
            message_state->params.iface = NULL;
        }
        else
        {
            message_state->params.bypass_rpcrt = TRUE;
            message_state->target_hwnd = apartment_getwindow(apt);
            message_state->target_tid = apt->tid;
            /* we assume later on that this being non-NULL is the indicator that
             * means call directly instead of going through RPC runtime */
            if (!message_state->target_hwnd)
                ERR("window for apartment %s is NULL\n", wine_dbgstr_longlong(apt->oxid));
        }
    }
    if (apt) apartment_release(apt);
    message_state->params.handle = ClientRpcChannelBuffer_GetEventHandle(This);
    /* Note: message_state->params.msg is initialised in
     * ClientRpcChannelBuffer_SendReceive */

    /* shortcut the RPC runtime */
    if (message_state->target_hwnd)
    {
        msg->Buffer = malloc(msg->BufferLength);
        if (msg->Buffer)
            status = RPC_S_OK;
        else
            status = ERROR_OUTOFMEMORY;
    }
    else
        status = I_RpcGetBuffer(msg);

    msg->Handle = message_state;

    if (status == RPC_S_OK)
    {
        orpcthis = msg->Buffer;
        msg->Buffer = (char *)msg->Buffer + FIELD_OFFSET(WIRE_ORPCTHIS, extensions);

        orpcthis->version.MajorVersion = COM_MAJOR_VERSION;
        orpcthis->version.MinorVersion = COM_MINOR_VERSION;
        orpcthis->flags = message_state->channel_hook_info.dwServerPid ? ORPCF_LOCAL : ORPCF_NULL;
        if (This->super.dest_context != MSHCTX_DIFFERENTMACHINE && InSendMessage())
            orpcthis->flags |= ORPCF_CALL_IN_SENT_MESSAGE;
        orpcthis->reserved1 = 0;
        orpcthis->cid = message_state->channel_hook_info.uCausality;

        /* NDR representation of orpcthis->extensions */
        *(DWORD *)msg->Buffer = extensions_size ? 1 : 0;
        msg->Buffer = (char *)msg->Buffer + sizeof(DWORD);

        if (extensions_size)
        {
            ORPC_EXTENT_ARRAY *orpc_extent_array = msg->Buffer;
            orpc_extent_array->size = extension_count;
            orpc_extent_array->reserved = 0;
            msg->Buffer = (char *)msg->Buffer + FIELD_OFFSET(WIRE_ORPC_EXTENT_ARRAY, extent);
            /* NDR representation of orpc_extent_array->extent */
            *(DWORD *)msg->Buffer = 1;
            msg->Buffer = (char *)msg->Buffer + sizeof(DWORD);
            /* NDR representation of [size_is] attribute of orpc_extent_array->extent */
            *(DWORD *)msg->Buffer = (extension_count + 1) & ~1;
            msg->Buffer = (char *)msg->Buffer + sizeof(DWORD);

            msg->Buffer = ChannelHooks_ClientFillBuffer(&message_state->channel_hook_info,
                msg->Buffer, channel_hook_data, channel_hook_count);

            /* we must add a dummy extension if there is an odd extension
             * count to meet the contract specified by the size_is attribute */
            if (extension_count & 1)
            {
                WIRE_ORPC_EXTENT *wire_orpc_extent = msg->Buffer;
                wire_orpc_extent->conformance = 0;
                wire_orpc_extent->id = GUID_NULL;
                wire_orpc_extent->size = 0;
                msg->Buffer = (char *)msg->Buffer + FIELD_OFFSET(WIRE_ORPC_EXTENT, data[0]);
            }
        }

        /* store the prefixed data length so that we can restore the real buffer
         * pointer in ClientRpcChannelBuffer_SendReceive. */
        message_state->prefix_data_len = (char *)msg->Buffer - (char *)orpcthis;
        msg->BufferLength -= message_state->prefix_data_len;
    }

    free(channel_hook_data);

    TRACE("-- %ld\n", status);

    return HRESULT_FROM_WIN32(status);
}

static HRESULT WINAPI ServerRpcChannelBuffer_SendReceive(LPRPCCHANNELBUFFER iface, RPCOLEMESSAGE *olemsg, ULONG *pstatus)
{
    FIXME("stub\n");
    return E_NOTIMPL;
}

/* this thread runs an outgoing RPC */
static DWORD WINAPI rpc_sendreceive_thread(LPVOID param)
{
    struct dispatch_params *data = param;

    /* Note: I_RpcSendReceive doesn't raise exceptions like the higher-level
     * RPC functions do */
    data->status = I_RpcSendReceive((RPC_MESSAGE *)data->msg);

    TRACE("completed with status %#lx\n", data->status);

    SetEvent(data->handle);

    return 0;
}

static inline HRESULT ClientRpcChannelBuffer_IsCorrectApartment(ClientRpcChannelBuffer *This, const struct apartment *apt)
{
    if (!apt)
        return S_FALSE;
    if (This->oxid != apartment_getoxid(apt))
        return S_FALSE;
    return S_OK;
}

static HRESULT WINAPI ClientRpcChannelBuffer_SendReceive(LPRPCCHANNELBUFFER iface, RPCOLEMESSAGE *olemsg, ULONG *pstatus)
{
    ClientRpcChannelBuffer *This = (ClientRpcChannelBuffer *)iface;
    HRESULT hr;
    RPC_MESSAGE *msg = (RPC_MESSAGE *)olemsg;
    RPC_STATUS status;
    DWORD index;
    struct message_state *message_state;
    ORPCTHAT orpcthat;
    ORPC_EXTENT_ARRAY orpc_ext_array;
    WIRE_ORPC_EXTENT *first_wire_orpc_extent = NULL;
    HRESULT hrFault = S_OK;
    struct apartment *apt = apartment_get_current_or_mta();
    struct tlsdata *tlsdata;

    TRACE("%p, iMethod %ld\n", olemsg, olemsg->iMethod);

    hr = ClientRpcChannelBuffer_IsCorrectApartment(This, apt);
    if (hr != S_OK)
    {
        ERR("called from wrong apartment, should have been 0x%s\n",
            wine_dbgstr_longlong(This->oxid));
        if (apt) apartment_release(apt);
        return RPC_E_WRONG_THREAD;
    }

    if (FAILED(hr = com_get_tlsdata(&tlsdata)))
        return hr;

    /* This situation should be impossible in multi-threaded apartments,
     * because the calling thread isn't re-enterable.
     * Note: doing a COM call during the processing of a sent message is
     * only disallowed if a client call is already being waited for
     * completion */
    if (!apt->multi_threaded &&
        tlsdata->pending_call_count_client &&
        InSendMessage())
    {
        ERR("can't make an outgoing COM call in response to a sent message\n");
        apartment_release(apt);
        return RPC_E_CANTCALLOUT_ININPUTSYNCCALL;
    }

    message_state = msg->Handle;
    /* restore the binding handle and the real start of data */
    msg->Handle = message_state->binding_handle;
    msg->Buffer = (char *)msg->Buffer - message_state->prefix_data_len;
    msg->BufferLength += message_state->prefix_data_len;

    /* Note: this is an optimization in the Microsoft OLE runtime that we need
     * to copy, as shown by the test_no_couninitialize_client test. without
     * short-circuiting the RPC runtime in the case below, the test will
     * deadlock on the loader lock due to the RPC runtime needing to create
     * a thread to process the RPC when this function is called indirectly
     * from DllMain */

    message_state->params.msg = olemsg;
    if (message_state->params.bypass_rpcrt)
    {
        TRACE("Calling apartment thread %#lx...\n", message_state->target_tid);

        msg->ProcNum &= ~RPC_FLAGS_VALID_BIT;

        queued_msg_add(&message_state->params.queued, &message_state->params,
                       GetWindowThreadProcessId(message_state->target_hwnd, NULL), DM_EXECUTERPC);
        if (!PostMessageW(message_state->target_hwnd, DM_EXECUTERPC, 0,
                          (LPARAM)&message_state->params))
        {
            ERR("PostMessage failed with error %lu\n", GetLastError());
            queued_msg_remove(&message_state->params.queued);

            /* Note: message_state->params.iface doesn't have a reference and
             * so doesn't need to be released */

            hr = HRESULT_FROM_WIN32(GetLastError());
        }
    }
    else
    {
        /* we use a separate thread here because we need to be able to
         * pump the message loop in the application thread: if we do not,
         * any windows created by this thread will hang and RPCs that try
         * and re-enter this STA from an incoming server thread will
         * deadlock. InstallShield is an example of that.
         */
        if (!QueueUserWorkItem(rpc_sendreceive_thread, &message_state->params, WT_EXECUTEDEFAULT))
        {
            ERR("QueueUserWorkItem failed with error %lu\n", GetLastError());
            hr = E_UNEXPECTED;
        }
        else
            hr = S_OK;
    }

    if (hr == S_OK)
    {
        if (WaitForSingleObject(message_state->params.handle, 0))
        {
            tlsdata->pending_call_count_client++;
            hr = CoWaitForMultipleHandles(0, INFINITE, 1, &message_state->params.handle, &index);
            tlsdata->pending_call_count_client--;
        }
    }
    /* a call that was queued and never taken must not stay on the list of a block that is freed below */
    queued_msg_remove(&message_state->params.queued);
    ClientRpcChannelBuffer_ReleaseEventHandle(This, message_state->params.handle);

    /* for WM shortcut, faults are returned in params->hr */
    if (hr == S_OK)
        hrFault = message_state->params.hr;

    status = message_state->params.status;

    orpcthat.flags = ORPCF_NULL;
    orpcthat.extensions = NULL;

    TRACE("RPC call status: %#lx\n", status);
    if (status != RPC_S_OK)
        hr = HRESULT_FROM_WIN32(status);

    TRACE("hrFault = %#lx\n", hrFault);

    /* FIXME: this condition should be
     * "hr == S_OK && (!hrFault || msg->BufferLength > FIELD_OFFSET(ORPCTHAT, extensions) + 4)"
     * but we don't currently reset the message length for PostMessage
     * dispatched calls */
    if (hr == S_OK && hrFault == S_OK)
    {
        HRESULT hr2;
        char *original_buffer = msg->Buffer;

        /* handle ORPCTHAT and client extensions */

        hr2 = unmarshal_ORPCTHAT(msg, &orpcthat, &orpc_ext_array, &first_wire_orpc_extent);
        if (FAILED(hr2))
            hr = hr2;

        message_state->prefix_data_len = (char *)msg->Buffer - original_buffer;
        msg->BufferLength -= message_state->prefix_data_len;
    }
    else
        message_state->prefix_data_len = 0;

    if (hr == S_OK)
    {
        ChannelHooks_ClientNotify(&message_state->channel_hook_info,
                                  msg->DataRepresentation,
                                  first_wire_orpc_extent,
                                  orpcthat.extensions && first_wire_orpc_extent ? orpcthat.extensions->size : 0,
                                  hrFault);
    }

    /* save away the message state again */
    msg->Handle = message_state;

    if (pstatus) *pstatus = status;

    if (hr == S_OK)
        hr = hrFault;

    TRACE("-- %#lx\n", hr);

    apartment_release(apt);
    return hr;
}

static HRESULT WINAPI ServerRpcChannelBuffer_FreeBuffer(LPRPCCHANNELBUFFER iface, RPCOLEMESSAGE* olemsg)
{
    RPC_MESSAGE *msg = (RPC_MESSAGE *)olemsg;
    RPC_STATUS status;
    struct message_state *message_state;

    TRACE("(%p)\n", msg);

    message_state = msg->Handle;
    /* restore the binding handle and the real start of data */
    msg->Handle = message_state->binding_handle;
    msg->Buffer = (char *)msg->Buffer - message_state->prefix_data_len;
    msg->BufferLength += message_state->prefix_data_len;
    message_state->prefix_data_len = 0;

    if (message_state->bypass_rpcrt)
    {
        free(msg->Buffer);
        status = RPC_S_OK;
    }
    else
        status = I_RpcFreeBuffer(msg);

    msg->Handle = message_state;

    TRACE("-- %ld\n", status);

    return HRESULT_FROM_WIN32(status);
}

static HRESULT WINAPI ClientRpcChannelBuffer_FreeBuffer(LPRPCCHANNELBUFFER iface, RPCOLEMESSAGE* olemsg)
{
    RPC_MESSAGE *msg = (RPC_MESSAGE *)olemsg;
    RPC_STATUS status;
    struct message_state *message_state;

    TRACE("(%p)\n", msg);

    message_state = msg->Handle;
    /* restore the binding handle and the real start of data */
    msg->Handle = message_state->binding_handle;
    msg->Buffer = (char *)msg->Buffer - message_state->prefix_data_len;
    msg->BufferLength += message_state->prefix_data_len;

    if (message_state->params.bypass_rpcrt)
    {
        free(msg->Buffer);
        status = RPC_S_OK;
    }
    else
        status = I_RpcFreeBuffer(msg);

    free(msg->RpcInterfaceInformation);
    msg->RpcInterfaceInformation = NULL;

    if (message_state->params.stub)
        IRpcStubBuffer_Release(message_state->params.stub);
    if (message_state->params.chan)
        IRpcChannelBuffer_Release(message_state->params.chan);
    free(message_state);

    TRACE("-- %ld\n", status);

    return HRESULT_FROM_WIN32(status);
}

static HRESULT WINAPI ClientRpcChannelBuffer_GetDestCtx(LPRPCCHANNELBUFFER iface, DWORD* pdwDestContext, void** ppvDestContext)
{
    ClientRpcChannelBuffer *This = (ClientRpcChannelBuffer *)iface;

    TRACE("(%p,%p)\n", pdwDestContext, ppvDestContext);

    *pdwDestContext = This->super.dest_context;
    *ppvDestContext = This->super.dest_context_data;

    return S_OK;
}

static HRESULT WINAPI ServerRpcChannelBuffer_GetDestCtx(LPRPCCHANNELBUFFER iface, DWORD* dest_context, void** dest_context_data)
{
    RpcChannelBuffer *This = (RpcChannelBuffer *)iface;
    struct tlsdata *tlsdata = NtCurrentTeb()->ReservedForOle;

    TRACE("(%p,%p)\n", dest_context, dest_context_data);

    /* A call from another process through a stub made for an in-process marshal is served, but for that call (not
     * for the stub) the context is not in-process: the user marshal routines then write and accept only the forms
     * that are valid between processes. The same stub still serves callers of this process as in-process. */
    if (tlsdata && tlsdata->call_from_other_process && tlsdata->call_chan == iface &&
        (This->dest_context == MSHCTX_INPROC || This->dest_context == MSHCTX_CROSSCTX))
    {
        *dest_context = MSHCTX_LOCAL;
        *dest_context_data = NULL;
        return S_OK;
    }
    /* A caller of this process (by the transport's process id) through a local marshal makes an in-process call */
    if (tlsdata && !tlsdata->call_from_other_process && tlsdata->call_chan == iface &&
        This->dest_context == MSHCTX_LOCAL)
    {
        *dest_context = MSHCTX_INPROC;
        *dest_context_data = NULL;
        return S_OK;
    }

    *dest_context = This->dest_context;
    *dest_context_data = This->dest_context_data;
    return S_OK;
}

static HRESULT WINAPI RpcChannelBuffer_IsConnected(LPRPCCHANNELBUFFER iface)
{
    TRACE("()\n");
    /* native does nothing too */
    return S_OK;
}

static const IRpcChannelBufferVtbl ClientRpcChannelBufferVtbl =
{
    RpcChannelBuffer_QueryInterface,
    RpcChannelBuffer_AddRef,
    ClientRpcChannelBuffer_Release,
    ClientRpcChannelBuffer_GetBuffer,
    ClientRpcChannelBuffer_SendReceive,
    ClientRpcChannelBuffer_FreeBuffer,
    ClientRpcChannelBuffer_GetDestCtx,
    RpcChannelBuffer_IsConnected
};

static const IRpcChannelBufferVtbl ServerRpcChannelBufferVtbl =
{
    RpcChannelBuffer_QueryInterface,
    RpcChannelBuffer_AddRef,
    ServerRpcChannelBuffer_Release,
    ServerRpcChannelBuffer_GetBuffer,
    ServerRpcChannelBuffer_SendReceive,
    ServerRpcChannelBuffer_FreeBuffer,
    ServerRpcChannelBuffer_GetDestCtx,
    RpcChannelBuffer_IsConnected
};

/* returns a channel buffer for proxies */
HRESULT rpc_create_clientchannel(const OXID *oxid, const IPID *ipid,
                                const OXID_INFO *oxid_info, const IID *iid,
                                DWORD dest_context, void *dest_context_data,
                                IRpcChannelBuffer **chan, struct apartment *apt)
{
    ClientRpcChannelBuffer *This;
    WCHAR                   endpoint[200];
    RPC_BINDING_HANDLE      bind;
    RPC_STATUS              status;
    LPWSTR                  string_binding;

    /* FIXME: get the endpoint from oxid_info->psa instead */
    get_rpc_endpoint(endpoint, oxid);

    TRACE("proxy pipe: connecting to endpoint: %s\n", debugstr_w(endpoint));

    status = RpcStringBindingComposeW(
        NULL,
        rpctransportW,
        NULL,
        endpoint,
        NULL,
        &string_binding);

    if (status == RPC_S_OK)
    {
        status = RpcBindingFromStringBindingW(string_binding, &bind);

        if (status == RPC_S_OK)
        {
            IPID ipid2 = *ipid; /* why can't RpcBindingSetObject take a const? */
            status = RpcBindingSetObject(bind, &ipid2);
            if (status != RPC_S_OK)
                RpcBindingFree(&bind);
        }

        RpcStringFreeW(&string_binding);
    }

    if (status != RPC_S_OK)
    {
        ERR("Couldn't get binding for endpoint %s, status = %ld\n", debugstr_w(endpoint), status);
        return HRESULT_FROM_WIN32(status);
    }

    This = malloc(sizeof(*This));
    if (!This)
    {
        RpcBindingFree(&bind);
        return E_OUTOFMEMORY;
    }

    This->super.IRpcChannelBuffer_iface.lpVtbl = &ClientRpcChannelBufferVtbl;
    This->super.refs = 1;
    This->super.dest_context = dest_context;
    This->super.dest_context_data = dest_context_data;
    This->bind = bind;
    This->oxid = apartment_getoxid(apt);
    This->server_pid = oxid_info->dwPid;
    This->event = NULL;
    This->iid = *iid;

    *chan = &This->super.IRpcChannelBuffer_iface;

    return S_OK;
}

HRESULT rpc_create_serverchannel(DWORD dest_context, void *dest_context_data, IRpcChannelBuffer **chan)
{
    RpcChannelBuffer *This = malloc(sizeof(*This));
    if (!This)
        return E_OUTOFMEMORY;

    This->IRpcChannelBuffer_iface.lpVtbl = &ServerRpcChannelBufferVtbl;
    This->refs = 1;
    This->dest_context = dest_context;
    This->dest_context_data = dest_context_data;

    *chan = &This->IRpcChannelBuffer_iface;

    return S_OK;
}

/* unmarshals ORPC_EXTENT_ARRAY according to NDR rules, but doesn't allocate
 * any memory */
static HRESULT unmarshal_ORPC_EXTENT_ARRAY(RPC_MESSAGE *msg, const char *end,
                                           ORPC_EXTENT_ARRAY *extensions,
                                           WIRE_ORPC_EXTENT **first_wire_orpc_extent)
{
    DWORD pointer_id;
    DWORD i;

    memcpy(extensions, msg->Buffer, FIELD_OFFSET(WIRE_ORPC_EXTENT_ARRAY, extent));
    msg->Buffer = (char *)msg->Buffer + FIELD_OFFSET(WIRE_ORPC_EXTENT_ARRAY, extent);

    if ((const char *)msg->Buffer + 2 * sizeof(DWORD) > end)
        return RPC_E_INVALID_HEADER;

    pointer_id = *(DWORD *)msg->Buffer;
    msg->Buffer = (char *)msg->Buffer + sizeof(DWORD);
    extensions->extent = NULL;

    if (pointer_id)
    {
        WIRE_ORPC_EXTENT *wire_orpc_extent;

        /* conformance */
        if (*(DWORD *)msg->Buffer != ((extensions->size+1)&~1))
            return RPC_S_INVALID_BOUND;

        msg->Buffer = (char *)msg->Buffer + sizeof(DWORD);

        /* arbitrary limit for security (don't know what native does) */
        if (extensions->size > 256)
        {
            ERR("too many extensions: %ld\n", extensions->size);
            return RPC_S_INVALID_BOUND;
        }

        *first_wire_orpc_extent = wire_orpc_extent = msg->Buffer;
        for (i = 0; i < ((extensions->size+1)&~1); i++)
        {
            if ((const char *)&wire_orpc_extent->data[0] > end)
                return RPC_S_INVALID_BOUND;
            if (wire_orpc_extent->conformance != ((wire_orpc_extent->size+7)&~7))
                return RPC_S_INVALID_BOUND;
            if ((const char *)&wire_orpc_extent->data[wire_orpc_extent->conformance] > end)
                return RPC_S_INVALID_BOUND;
            TRACE("size %lu, guid %s\n", wire_orpc_extent->size, debugstr_guid(&wire_orpc_extent->id));
            wire_orpc_extent = (WIRE_ORPC_EXTENT *)&wire_orpc_extent->data[wire_orpc_extent->conformance];
        }
        msg->Buffer = wire_orpc_extent;
    }

    return S_OK;
}

/* unmarshals ORPCTHIS according to NDR rules, but doesn't allocate any memory */
static HRESULT unmarshal_ORPCTHIS(RPC_MESSAGE *msg, ORPCTHIS *orpcthis,
    ORPC_EXTENT_ARRAY *orpc_ext_array, WIRE_ORPC_EXTENT **first_wire_orpc_extent)
{
    const char *end = (char *)msg->Buffer + msg->BufferLength;

    *first_wire_orpc_extent = NULL;

    if (msg->BufferLength < FIELD_OFFSET(WIRE_ORPCTHIS, extensions) + sizeof(DWORD))
    {
        ERR("invalid buffer length\n");
        return RPC_E_INVALID_HEADER;
    }

    memcpy(orpcthis, msg->Buffer, FIELD_OFFSET(WIRE_ORPCTHIS, extensions));
    msg->Buffer = (char *)msg->Buffer + FIELD_OFFSET(WIRE_ORPCTHIS, extensions);

    if ((const char *)msg->Buffer + sizeof(DWORD) > end)
        return RPC_E_INVALID_HEADER;

    if (*(DWORD *)msg->Buffer)
        orpcthis->extensions = orpc_ext_array;
    else
        orpcthis->extensions = NULL;

    msg->Buffer = (char *)msg->Buffer + sizeof(DWORD);

    if (orpcthis->extensions)
    {
        HRESULT hr = unmarshal_ORPC_EXTENT_ARRAY(msg, end, orpc_ext_array,
                                                 first_wire_orpc_extent);
        if (FAILED(hr))
            return hr;
    }

    if ((orpcthis->version.MajorVersion != COM_MAJOR_VERSION) ||
        (orpcthis->version.MinorVersion > COM_MINOR_VERSION))
    {
        ERR("COM version {%d, %d} not supported\n",
            orpcthis->version.MajorVersion, orpcthis->version.MinorVersion);
        return RPC_E_VERSION_MISMATCH;
    }

    if (orpcthis->flags & ~(ORPCF_LOCAL|ORPCF_RESERVED1|ORPCF_RESERVED2|ORPCF_RESERVED3|ORPCF_RESERVED4))
    {
        ERR("invalid flags %#lx\n", orpcthis->flags & ~(ORPCF_LOCAL|ORPCF_RESERVED1|ORPCF_RESERVED2|ORPCF_RESERVED3|ORPCF_RESERVED4));
        return RPC_E_INVALID_HEADER;
    }

    return S_OK;
}

static HRESULT unmarshal_ORPCTHAT(RPC_MESSAGE *msg, ORPCTHAT *orpcthat,
                                  ORPC_EXTENT_ARRAY *orpc_ext_array, WIRE_ORPC_EXTENT **first_wire_orpc_extent)
{
    const char *end = (char *)msg->Buffer + msg->BufferLength;

    *first_wire_orpc_extent = NULL;

    if (msg->BufferLength < FIELD_OFFSET(WIRE_ORPCTHAT, extensions) + sizeof(DWORD))
    {
        ERR("invalid buffer length\n");
        return RPC_E_INVALID_HEADER;
    }

    memcpy(orpcthat, msg->Buffer, FIELD_OFFSET(WIRE_ORPCTHAT, extensions));
    msg->Buffer = (char *)msg->Buffer + FIELD_OFFSET(WIRE_ORPCTHAT, extensions);

    if ((const char *)msg->Buffer + sizeof(DWORD) > end)
        return RPC_E_INVALID_HEADER;

    if (*(DWORD *)msg->Buffer)
        orpcthat->extensions = orpc_ext_array;
    else
        orpcthat->extensions = NULL;

    msg->Buffer = (char *)msg->Buffer + sizeof(DWORD);

    if (orpcthat->extensions)
    {
        HRESULT hr = unmarshal_ORPC_EXTENT_ARRAY(msg, end, orpc_ext_array,
                                                 first_wire_orpc_extent);
        if (FAILED(hr))
            return hr;
    }

    if (orpcthat->flags & ~(ORPCF_LOCAL|ORPCF_RESERVED1|ORPCF_RESERVED2|ORPCF_RESERVED3|ORPCF_RESERVED4))
    {
        ERR("invalid flags %#lx\n", orpcthat->flags & ~(ORPCF_LOCAL|ORPCF_RESERVED1|ORPCF_RESERVED2|ORPCF_RESERVED3|ORPCF_RESERVED4));
        return RPC_E_INVALID_HEADER;
    }

    return S_OK;
}

/* whether the call this thread is executing came through the RPC runtime from a caller not known to be this process */
BOOL rpc_call_from_other_process(void)
{
    struct tlsdata *tlsdata = NtCurrentTeb()->ReservedForOle;

    return tlsdata && tlsdata->call_from_other_process;
}

/* the thread's state of the calls it executes, saved around a stub's Invoke */
struct call_state
{
    struct tlsdata *tlsdata;
    GUID causality_id;
    IRpcChannelBuffer *call_chan;
    BOOL from_other_process;
};

static void restore_call_state(BOOL normal, void *arg)
{
    struct call_state *saved = arg;

    saved->tlsdata->pending_call_count_server--;
    saved->tlsdata->call_from_other_process = saved->from_other_process;
    saved->tlsdata->call_chan = saved->call_chan;
    saved->tlsdata->causality_id = saved->causality_id;
}

void rpc_execute_call(struct dispatch_params *params)
{
    struct message_state *message_state = NULL;
    RPC_MESSAGE *msg = (RPC_MESSAGE *)params->msg;
    char *original_buffer = msg->Buffer;
    ORPCTHIS orpcthis;
    ORPC_EXTENT_ARRAY orpc_ext_array;
    WIRE_ORPC_EXTENT *first_wire_orpc_extent;
    struct call_state saved;
    struct tlsdata *tlsdata;
    struct apartment *apt;

    /* From here on the caller waits for the end of the call: a send to the apartment window can return before it */
    InterlockedExchange(&params->started, TRUE);

    if (FAILED(params->hr = com_get_tlsdata(&tlsdata)))
    {
        /* the call does not run: the caller gets the failure and is woken */
        if (params->handle) SetEvent(params->handle);
        return;
    }

    apt = com_get_current_apt();
    if (!apt)
    {
        /* The thread left its apartment while the call was in its message queue: the objects of the apartment are
         * not called any more, and the caller gets a failure. */
        WARN("the apartment of the call is gone\n");
        params->hr = RPC_E_DISCONNECTED;
        goto exit;
    }

    /* handle ORPCTHIS and server extensions */

    params->hr = unmarshal_ORPCTHIS(msg, &orpcthis, &orpc_ext_array, &first_wire_orpc_extent);
    if (params->hr != S_OK)
    {
        msg->Buffer = original_buffer;
        goto exit;
    }

    message_state = malloc(sizeof(*message_state));
    if (!message_state)
    {
        params->hr = E_OUTOFMEMORY;
        msg->Buffer = original_buffer;
        goto exit;
    }

    message_state->prefix_data_len = (char *)msg->Buffer - original_buffer;
    message_state->binding_handle = msg->Handle;
    message_state->bypass_rpcrt = params->bypass_rpcrt;

    message_state->channel_hook_info.iid = params->iid;
    message_state->channel_hook_info.cbSize = sizeof(message_state->channel_hook_info);
    message_state->channel_hook_info.uCausality = orpcthis.cid;
    message_state->channel_hook_info.dwServerPid = GetCurrentProcessId();
    message_state->channel_hook_info.iMethod = msg->ProcNum;
    message_state->channel_hook_info.pObject = params->iface;

    if (orpcthis.extensions && first_wire_orpc_extent &&
        orpcthis.extensions->size)
        ChannelHooks_ServerNotify(&message_state->channel_hook_info, msg->DataRepresentation, first_wire_orpc_extent, orpcthis.extensions->size);

    msg->Handle = message_state;
    msg->BufferLength -= message_state->prefix_data_len;

    /* call message filter */

    if (apt->filter)
    {
        DWORD handlecall;
        INTERFACEINFO interface_info;
        CALLTYPE calltype;

        interface_info.pUnk = params->iface;
        interface_info.iid = params->iid;
        interface_info.wMethod = msg->ProcNum;

        if (IsEqualGUID(&orpcthis.cid, &tlsdata->causality_id))
            calltype = CALLTYPE_NESTED;
        else if (tlsdata->pending_call_count_server == 0)
            calltype = CALLTYPE_TOPLEVEL;
        else
            calltype = CALLTYPE_TOPLEVEL_CALLPENDING;

        handlecall = IMessageFilter_HandleInComingCall(apt->filter,
                                                       calltype,
                                                       UlongToHandle(GetCurrentProcessId()),
                                                       0 /* FIXME */,
                                                       &interface_info);
        TRACE("IMessageFilter_HandleInComingCall returned %ld\n", handlecall);
        switch (handlecall)
        {
        case SERVERCALL_REJECTED:
            params->hr = RPC_E_CALL_REJECTED;
            goto exit_reset_state;
        case SERVERCALL_RETRYLATER:
#if 0 /* FIXME: handle retries on the client side before enabling this code */
            params->hr = RPC_E_RETRY;
            goto exit_reset_state;
#else
            FIXME("retry call later not implemented\n");
            break;
#endif
        case SERVERCALL_ISHANDLED:
        default:
            break;
        }
    }

    /* invoke the method */

    /* save the old causality ID - note: any calls executed while processing
     * messages received during the SendReceive will appear to originate from
     * this call - this should be checked with what Windows does */
    saved.tlsdata = tlsdata;
    saved.causality_id = tlsdata->causality_id;
    saved.call_chan = tlsdata->call_chan;
    saved.from_other_process = tlsdata->call_from_other_process;
    tlsdata->causality_id = orpcthis.cid;
    tlsdata->call_chan = params->chan;
    tlsdata->call_from_other_process = params->from_other_process;
    tlsdata->pending_call_count_server++;
    /* the thread's call state is put back also when a stub lets an exception through */
    __TRY
    {
        params->hr = IRpcStubBuffer_Invoke(params->stub, params->msg, params->chan);
    }
    __FINALLY_CTX(restore_call_state, &saved)

    /* the invoke allocated a new buffer, so free the old one */
    if (message_state->bypass_rpcrt && original_buffer != msg->Buffer)
        free(original_buffer);

exit_reset_state:
    message_state = msg->Handle;
    msg->Handle = message_state->binding_handle;
    msg->Buffer = (char *)msg->Buffer - message_state->prefix_data_len;
    msg->BufferLength += message_state->prefix_data_len;

exit:
    free(message_state);
    if (params->handle) SetEvent(params->handle);
}

static void __RPC_STUB dispatch_rpc(RPC_MESSAGE *msg)
{
    struct dispatch_params *params;
    struct stub_manager *stub_manager;
    struct apartment *apt;
    ULONG pid = 0;
    IPID ipid;
    HRESULT hr;

    RpcBindingInqObject(msg->Handle, &ipid);

    TRACE("ipid = %s, iMethod = %d\n", debugstr_guid(&ipid), msg->ProcNum);

#ifdef __REACTOS__
    if (!rpc_caller_allowed(msg->Handle))
    {
        WARN("caller refused by the access permission of the process\n");
        RpcRaiseException(E_ACCESSDENIED);
        return;
    }
#endif

    params = malloc(sizeof(*params));
    if (!params)
    {
        RpcRaiseException(E_OUTOFMEMORY);
        return;
    }

    hr = ipid_get_dispatch_params(&ipid, &apt, &stub_manager, &params->stub, &params->chan,
                                  &params->iid, &params->iface);
    if (hr != S_OK)
    {
        ERR("no apartment found for ipid %s\n", debugstr_guid(&ipid));
        free(params);
        RpcRaiseException(hr);
        return;
    }

    params->msg = (RPCOLEMESSAGE *)msg;
    params->status = RPC_S_OK;
    params->hr = S_OK;
    params->handle = NULL;
    params->bypass_rpcrt = FALSE;
    params->queued.queued = FALSE;
    /* The process of the caller comes from the transport (the kernel records the process that opened the pipe), not
     * from the request; a transport that does not know it counts as another process. */
    params->from_other_process = !(I_RpcBindingInqLocalClientPID(msg->Handle, &pid) == RPC_S_OK &&
                                   pid == GetCurrentProcessId());

    /* Note: this is the important difference between STAs and MTAs - we
     * always execute RPCs to STAs in the thread that originally created the
     * apartment (i.e. the one that pumps messages to the window) */
    if (!apt->multi_threaded)
    {
        const WIRE_ORPCTHIS *orpcthis = msg->Buffer;
        /* Only a local caller (the transport knows its process) of an input-synchronized method */
        BOOL send = msg->BufferLength >= FIELD_OFFSET(WIRE_ORPCTHIS, extensions) &&
            (orpcthis->flags & ORPCF_CALL_IN_SENT_MESSAGE) &&
            I_RpcBindingInqLocalClientPID(msg->Handle, &pid) == RPC_S_OK &&
            is_input_sync_method(&params->iid, msg->ProcNum & ~RPC_FLAGS_VALID_BIT);

        params->handle = CreateEventW(NULL, FALSE, FALSE, NULL);
        params->started = FALSE;

        if (!params->handle)
        {
            /* Nothing was queued: the call fails, the channel and the stub are released once, below. */
            ERR("CreateEvent failed with error %lu\n", GetLastError());
            params->hr = E_OUTOFMEMORY;
        }
        else
        {
            TRACE("Calling apartment thread %#lx...\n", apt->tid);

            /* The block is on the list of queued calls before the message goes: the apartment window acts only on
             * such a block, and takes it off. The list is not locked while the message is posted or sent. */
            queued_msg_add(&params->queued, params, GetWindowThreadProcessId(apartment_getwindow(apt), NULL), DM_EXECUTERPC);

            if (send)
            {
                /* The send can return before the call ends (code in the method calls ReplyMessage, or the apartment
                 * thread ends inside it): once the call has started, wait for its end as for a posted call. A call
                 * that never started (the window or its thread is gone) fails. */
                SendMessageW(apartment_getwindow(apt), DM_EXECUTERPC, 0, (LPARAM)params);
                if (InterlockedCompareExchange(&params->started, TRUE, TRUE))
                    WaitForSingleObject(params->handle, INFINITE);
                else
                {
                    ERR("SendMessage failed with error %lu\n", GetLastError());
                    params->hr = E_UNEXPECTED;
                }
            }
            else if (PostMessageW(apartment_getwindow(apt), DM_EXECUTERPC, 0, (LPARAM)params))
                WaitForSingleObject(params->handle, INFINITE);
            else
            {
                /* The call did not run: fail it. The channel and the stub are released once, below. */
                ERR("PostMessage failed with error %lu\n", GetLastError());
                params->hr = E_UNEXPECTED;
            }
            /* a call that was queued and never taken (the window or its thread is gone) is off the list before the block
             * is freed */
            queued_msg_remove(&params->queued);
            CloseHandle(params->handle);
        }
    }
    else
    {
        BOOL joined = FALSE;
        struct tlsdata *tlsdata;

        com_get_tlsdata(&tlsdata);

        if (!tlsdata->apt)
        {
            enter_apartment(tlsdata, COINIT_MULTITHREADED);
            joined = TRUE;
        }
        rpc_execute_call(params);
        if (joined)
        {
            leave_apartment(tlsdata);
        }
    }

    hr = params->hr;
    if (params->chan)
        IRpcChannelBuffer_Release(params->chan);
    if (params->stub)
        IRpcStubBuffer_Release(params->stub);
    free(params);

    stub_manager_int_release(stub_manager);
    apartment_release(apt);

    /* if IRpcStubBuffer_Invoke fails, we should raise an exception to tell
     * the RPC runtime that the call failed */
    if (hr != S_OK) RpcRaiseException(hr);
}

/* stub registration */
HRESULT rpc_register_interface(REFIID riid)
{
    struct registered_if *rif;
    BOOL found = FALSE;
    HRESULT hr = S_OK;

    TRACE("(%s)\n", debugstr_guid(riid));

    EnterCriticalSection(&csRegIf);
    LIST_FOR_EACH_ENTRY(rif, &registered_interfaces, struct registered_if, entry)
    {
        if (IsEqualGUID(&rif->If.InterfaceId.SyntaxGUID, riid))
        {
            rif->refs++;
            found = TRUE;
            break;
        }
    }
    if (!found)
    {
        TRACE("Creating new interface\n");

        rif = calloc(1, sizeof(*rif));
        if (rif)
        {
            RPC_STATUS status;

            rif->refs = 1;
            rif->If.Length = sizeof(RPC_SERVER_INTERFACE);
            /* RPC interface ID = COM interface ID */
            rif->If.InterfaceId.SyntaxGUID = *riid;
            rif->If.DispatchTable = &rpc_dispatch;
            /* all other fields are 0, including the version asCOM objects
             * always have a version of 0.0 */
            status = RpcServerRegisterIfEx(
                (RPC_IF_HANDLE)&rif->If,
                NULL, NULL,
                RPC_IF_OLE | RPC_IF_AUTOLISTEN,
                RPC_C_LISTEN_MAX_CALLS_DEFAULT,
                NULL);
            if (status == RPC_S_OK)
                list_add_tail(&registered_interfaces, &rif->entry);
            else
            {
                ERR("RpcServerRegisterIfEx failed with error %ld\n", status);
                free(rif);
                hr = HRESULT_FROM_WIN32(status);
            }
        }
        else
            hr = E_OUTOFMEMORY;
    }
    LeaveCriticalSection(&csRegIf);
    return hr;
}

/* stub unregistration */
void rpc_unregister_interface(REFIID riid, BOOL wait)
{
    struct registered_if *rif;
    EnterCriticalSection(&csRegIf);
    LIST_FOR_EACH_ENTRY(rif, &registered_interfaces, struct registered_if, entry)
    {
        if (IsEqualGUID(&rif->If.InterfaceId.SyntaxGUID, riid))
        {
            if (!--rif->refs)
            {
                RpcServerUnregisterIf((RPC_IF_HANDLE)&rif->If, NULL, wait);
                list_remove(&rif->entry);
                free(rif);
            }
            break;
        }
    }
    LeaveCriticalSection(&csRegIf);
}

/* get the info for an OXID, including the IPID for the rem unknown interface
 * and the string binding */
HRESULT rpc_resolve_oxid(OXID oxid, OXID_INFO *oxid_info)
{
    TRACE("%s\n", wine_dbgstr_longlong(oxid));

    oxid_info->dwTid = 0;
    oxid_info->dwPid = 0;
    oxid_info->dwAuthnHint = RPC_C_AUTHN_LEVEL_NONE;
    /* FIXME: this is a hack around not having an OXID resolver yet -
     * this function should contact the machine's OXID resolver and then it
     * should give us the IPID of the IRemUnknown interface */
    oxid_info->ipidRemUnknown.Data1 = 0xffffffff;
    oxid_info->ipidRemUnknown.Data2 = 0xffff;
    oxid_info->ipidRemUnknown.Data3 = 0xffff;
    memcpy(oxid_info->ipidRemUnknown.Data4, &oxid, sizeof(OXID));
    oxid_info->psa = NULL /* FIXME */;

    return S_OK;
}

#ifdef __REACTOS__
/*
 * The access permission that the process gave CoInitializeSecurity (a security descriptor of COM rights), or NULL.
 * With one, the endpoint of each apartment admits exactly the principals the descriptor allows and its integrity
 * label, and every call from another process is checked against it; without one the endpoint is the default one.
 */
static PSECURITY_DESCRIPTOR com_access_descriptor;
/* Whether a caller below the integrity label of the descriptor is refused: when it has a label. Without one the entries
   of its DACL alone decide (its endpoint then has the label of Low); a NULL DACL gets the default endpoint, which admits
   every level */
static BOOL com_access_label_applies;

/* A descriptor was kept, or is being kept: CoInitializeSecurity decides once per process */
static LONG com_access_gate;
/* An apartment of the process has its endpoint (the first marshal): a call of CoInitializeSecurity with no descriptor is
   too late then */
static LONG com_remoting_started;
/* A call of CoInitializeSecurity with no descriptor was made: a later call is too late (measured with a descriptor) */
static LONG com_null_descriptor_given;

/* What the per-call check and the endpoint need to know about the descriptor beyond the descriptor itself */
/* The level of its mandatory label (SECURITY_MANDATORY_*_RID), 0 without one */
static ULONG com_access_label_rid;
/* An allow entry for a package SID (not ALL APPLICATION PACKAGES) and none for ALL APPLICATION PACKAGES */
static BOOL com_access_package_only;
/* An allow entry for ALL APPLICATION PACKAGES or a package SID */
static BOOL com_access_ac_grant;
/* The descriptor without its label, for an AppContainer caller when the label is Medium (see rpc_caller_allowed) */
static PSECURITY_DESCRIPTOR com_access_descriptor_nolabel;

/* A self-relative copy of the descriptor, with the user of the process as owner and group where it has none (an access
   check needs both), and whether a caller below its label is refused; NULL when it cannot be made. Without the label
   when keep_label is FALSE. */
static PSECURITY_DESCRIPTOR rpc_copy_access_descriptor(PSECURITY_DESCRIPTOR sd, BOOL keep_label, BOOL *label_applies)
{
    SECURITY_DESCRIPTOR absolute;
    PSID owner = NULL, group = NULL;
    PACL dacl = NULL, sacl = NULL;
    BOOL present, defaulted;
    union { TOKEN_USER user; BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]; } user;
    PSECURITY_DESCRIPTOR copy;
    HANDLE token;
    DWORD len = 0, i;
    BOOL label;
    void *ace;

    if (!IsValidSecurityDescriptor(sd))
        return NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return NULL;
    present = GetTokenInformation(token, TokenUser, &user, sizeof(user), &len);
    CloseHandle(token);
    if (!present)
        return NULL;

    GetSecurityDescriptorOwner(sd, &owner, &defaulted);
    GetSecurityDescriptorGroup(sd, &group, &defaulted);
    if (!GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) || !present)
        dacl = NULL;
    if (!GetSecurityDescriptorSacl(sd, &present, &sacl, &defaulted) || !present)
        sacl = NULL;

    InitializeSecurityDescriptor(&absolute, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorOwner(&absolute, owner ? owner : user.user.User.Sid, FALSE);
    SetSecurityDescriptorGroup(&absolute, group ? group : user.user.User.Sid, FALSE);
    SetSecurityDescriptorDacl(&absolute, TRUE, dacl, FALSE);
    if (sacl && keep_label)
        SetSecurityDescriptorSacl(&absolute, TRUE, sacl, FALSE);

    len = 0;
    MakeSelfRelativeSD(&absolute, NULL, &len);
    if (!len || !(copy = malloc(len)))
        return NULL;
    if (!MakeSelfRelativeSD(&absolute, copy, &len))
    {
        free(copy);
        return NULL;
    }

    /* An entry of the SACL that cannot be read counts as a label. A descriptor without one has no label check, whatever
       its DACL (measured: its entries alone decide, a Low caller and an AppContainer one that an entry admits get in) */
    label = FALSE;
    for (i = 0; sacl && !label && i < sacl->AceCount; i++)
        label = !GetAce(sacl, i, &ace) || ((ACE_HEADER *)ace)->AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE;
    *label_applies = label;
    return copy;
}

/* Whether the SID is a package SID or ALL APPLICATION PACKAGES (S-1-15-2-...); all_packages tells which */
static BOOL rpc_sid_is_package(PSID sid, BOOL *all_packages)
{
    static const SID_IDENTIFIER_AUTHORITY app_package_authority = { { 0, 0, 0, 0, 0, 15 } };

    if (!IsValidSid(sid) || memcmp(GetSidIdentifierAuthority(sid), &app_package_authority, sizeof(app_package_authority)) ||
        *GetSidSubAuthorityCount(sid) < 2 || *GetSidSubAuthority(sid, 0) != 2)
        return FALSE;
    *all_packages = *GetSidSubAuthorityCount(sid) == 2 && *GetSidSubAuthority(sid, 1) == 1;
    return TRUE;
}

/*
 * The mandatory label of a descriptor as the access check reads it: the first label entry of its SACL that is not
 * inherit-only and holds a label SID (S-1-16-x); an entry of another SID is passed over. 1 with the level in *rid, 0
 * without a label, -1 when the first label entry does not hold a whole SID (the access check then takes the object
 * as labelled System). The ACL was validated (every entry lies within it); the size of a label entry was not.
 */
static int rpc_descriptor_label(PSECURITY_DESCRIPTOR sd, ULONG *rid)
{
    static const SID_IDENTIFIER_AUTHORITY label_authority = { SECURITY_MANDATORY_LABEL_AUTHORITY };
    BOOL present, defaulted;
    PACL sacl = NULL;
    DWORD i;
    void *ace;

    *rid = 0;
    if (!GetSecurityDescriptorSacl(sd, &present, &sacl, &defaulted) || !present || !sacl)
        return 0;
    for (i = 0; i < sacl->AceCount; i++)
    {
        SYSTEM_MANDATORY_LABEL_ACE *label;
        SID *sid;

        if (!GetAce(sacl, i, &ace))
            return -1;
        label = ace;
        if (label->Header.AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE || (label->Header.AceFlags & INHERIT_ONLY_ACE))
            continue;
        sid = (SID *)&label->SidStart;
        if (label->Header.AceSize < FIELD_OFFSET(SYSTEM_MANDATORY_LABEL_ACE, SidStart) + FIELD_OFFSET(SID, SubAuthority) ||
            label->Header.AceSize < FIELD_OFFSET(SYSTEM_MANDATORY_LABEL_ACE, SidStart) +
                                    GetSidLengthRequired(sid->SubAuthorityCount))
            return -1;
        if (sid->Revision != SID_REVISION || sid->SubAuthorityCount != 1 ||
            memcmp(&sid->IdentifierAuthority, &label_authority, sizeof(label_authority)))
            continue;
        *rid = sid->SubAuthority[0];
        return 1;
    }
    return 0;
}

/* The facts about a descriptor that the per-call check and the endpoint need */
static void rpc_access_facts(PSECURITY_DESCRIPTOR sd, ULONG *label_rid, BOOL *package_only, BOOL *ac_grant)
{
    BOOL present, defaulted, package = FALSE, all = FALSE, all_packages;
    PACL dacl = NULL;
    DWORD i;
    void *ace;

    *label_rid = 0;
    if (GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present && dacl)
    {
        for (i = 0; i < dacl->AceCount; i++)
        {
            ACCESS_ALLOWED_ACE *allowed;

            if (!GetAce(dacl, i, &ace))
                continue;
            allowed = ace;
            /* an inherit-only entry is not looked at by the access check */
            if (allowed->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || (allowed->Header.AceFlags & INHERIT_ONLY_ACE) ||
                !(allowed->Mask & COM_RIGHTS_EXECUTE) || !rpc_sid_is_package((PSID)&allowed->SidStart, &all_packages))
                continue;
            if (all_packages)
                all = TRUE;
            else
                package = TRUE;
        }
    }
    /* The label the access check applies; one it cannot read counts as System (no exemption for an AppContainer) */
    if (rpc_descriptor_label(sd, label_rid) < 0)
        *label_rid = SECURITY_MANDATORY_SYSTEM_RID;
    *package_only = package && !all;
    *ac_grant = package || all;
}

/*
 * The masks of the allow and deny entries of a descriptor given to CoInitializeSecurity (measured): each holds
 * COM_RIGHTS_EXECUTE, and an entry whose COM rights (the low 7 bits) are COM_RIGHTS_EXECUTE alone is not mixed with
 * entries of other COM rights. A mask of generic rights alone fails the first rule.
 */
static BOOL rpc_access_masks_valid(PACL dacl)
{
    BOOL execute_only = FALSE, other = FALSE;
    ACCESS_ALLOWED_ACE *entry;
    DWORD i;
    void *ace;

    for (i = 0; i < dacl->AceCount; i++)
    {
        if (!GetAce(dacl, i, &ace))
            return FALSE;
        entry = ace;
        if (entry->Header.AceType != ACCESS_ALLOWED_ACE_TYPE && entry->Header.AceType != ACCESS_DENIED_ACE_TYPE)
            continue;
        if (!(entry->Mask & COM_RIGHTS_EXECUTE))
            return FALSE;
        if ((entry->Mask & 0x7f) == COM_RIGHTS_EXECUTE)
            execute_only = TRUE;
        else
            other = TRUE;
    }
    return !(execute_only && other);
}

/* After a descriptor that fails the rule of the masks the process is locked (measured): a later call is too late and
   every other process is refused. Kept as a descriptor with an empty DACL. */
static void rpc_lock_access(void)
{
    SECURITY_DESCRIPTOR absolute;
    ACL empty;
    PSECURITY_DESCRIPTOR copy;
    BOOL label;

    if (!InitializeSecurityDescriptor(&absolute, SECURITY_DESCRIPTOR_REVISION) ||
        !InitializeAcl(&empty, sizeof(empty), ACL_REVISION) ||
        !SetSecurityDescriptorDacl(&absolute, TRUE, &empty, FALSE) ||
        !(copy = rpc_copy_access_descriptor(&absolute, FALSE, &label)))
        return;
    if (InterlockedCompareExchange(&com_access_gate, 1, 0))
    {
        free(copy);
        return;
    }
    com_access_label_applies = TRUE;
    InterlockedExchangePointer(&com_access_descriptor, copy);
}

/*
 * CoInitializeSecurity: what the call does to the access permission of the process. One call decides: once a descriptor
 * was kept, or an apartment has its endpoint and the call gives no descriptor, a call is RPC_E_TOO_LATE and changes
 * nothing. A descriptor must be in the absolute form (the self-relative one is ERROR_BAD_DESCRIPTOR_FORMAT) and have an
 * owner or a group (E_INVALIDARG); then nothing is kept and a later call may still succeed. A descriptor whose masks
 * fail rpc_access_masks_valid is E_INVALIDARG and locks the process (rpc_lock_access). A descriptor that is not valid,
 * or that cannot be kept, is ignored as before. A descriptor given after the first marshal is RPC_E_TOO_LATE and is not
 * applied (measured: the default stays): the process keeps the access permission of the default endpoint instead
 * (rpc_default_access_descriptor), which also refuses an Untrusted caller.
 */
/* The access permission that a process keeps when its call of CoInitializeSecurity came too late (a COM object was
   marshaled already): the one of the default endpoint for the user of the process, SYSTEM and the administrators, and
   the label of Low (an Untrusted caller is refused, an AppContainer caller has no entry). LocalFree the result. */
static PSECURITY_DESCRIPTOR rpc_default_access_descriptor(void)
{
    union { TOKEN_USER user; BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]; } user;
    PSECURITY_DESCRIPTOR result = NULL;
    WCHAR sddl[160], *sid;
    HANDLE token;
    DWORD len;
    BOOL ok;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return NULL;
    ok = GetTokenInformation(token, TokenUser, &user, sizeof(user), &len);
    CloseHandle(token);
    if (!ok || !ConvertSidToStringSidW(user.user.User.Sid, &sid))
        return NULL;
    swprintf(sddl, ARRAY_SIZE(sddl), L"D:(A;;CCDC;;;SY)(A;;CCDC;;;BA)(A;;CCDC;;;%s)S:(ML;;NX;;;LW)", sid);
    LocalFree(sid);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &result, NULL))
        return NULL;
    return result;
}

/* The access permission of a process whose first call of CoInitializeSecurity gave no descriptor: ALL APPLICATION
   PACKAGES and Everyone, with the label of Low. LocalFree the result. */
static PSECURITY_DESCRIPTOR rpc_null_access_descriptor(void)
{
    PSECURITY_DESCRIPTOR result = NULL;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;CCDC;;;WD)(A;;CCDC;;;AC)S:(ML;;NX;;;LW)",
                                                              SDDL_REVISION_1, &result, NULL))
        return NULL;
    return result;
}

HRESULT rpc_initialize_access(PSECURITY_DESCRIPTOR sd, DWORD capabilities)
{
    SECURITY_DESCRIPTOR_CONTROL control;
    PSECURITY_DESCRIPTOR default_sd = NULL;
    PSID owner = NULL, group = NULL;
    PSECURITY_DESCRIPTOR copy, nolabel = NULL;
    BOOL defaulted, present, label, unused, package_only, ac_grant;
    ULONG label_rid;
    PACL dacl = NULL;
    DWORD revision;

    if (com_access_descriptor || com_null_descriptor_given)
        return RPC_E_TOO_LATE;
    if (!sd || (capabilities & (EOAC_APPID | EOAC_ACCESS_CONTROL)))
    {
        if (sd)
            return S_OK;
        if (com_remoting_started)
            return RPC_E_TOO_LATE;
        /* A first call with no descriptor and no capabilities admits every kind of client (measured: the same token, a
           Low one and both AppContainer ones), so the process keeps an access permission that does that; an Untrusted
           client stays refused (not measured) */
        if (capabilities == EOAC_NONE && (default_sd = rpc_null_access_descriptor()))
        {
            sd = default_sd;
            goto keep;
        }
        InterlockedExchange(&com_null_descriptor_given, TRUE);
        return S_OK;
    }

    if (!IsValidSecurityDescriptor(sd))
        return S_OK;
    if (!GetSecurityDescriptorControl(sd, &control, &revision))
        return S_OK;
    if (control & SE_SELF_RELATIVE)
        return HRESULT_FROM_WIN32(ERROR_BAD_DESCRIPTOR_FORMAT);
    GetSecurityDescriptorOwner(sd, &owner, &defaulted);
    GetSecurityDescriptorGroup(sd, &group, &defaulted);
    if (!owner && !group)
        return E_INVALIDARG;
    if (GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present && dacl && !rpc_access_masks_valid(dacl))
    {
        rpc_lock_access();
        return E_INVALIDARG;
    }

    /* After the first marshal the call is too late and the process keeps the default (measured: with a descriptor of
       Medium or of Low, clients are judged as by the default endpoint: the same token and a Low caller admitted,
       AppContainer callers refused); an Untrusted caller stays refused */
    if (com_remoting_started)
    {
        if (!(default_sd = rpc_default_access_descriptor()))
            return RPC_E_TOO_LATE;
        sd = default_sd;
    }
keep:
    if (!(copy = rpc_copy_access_descriptor(sd, TRUE, &label)))
    {
        LocalFree(default_sd);
        return S_OK;
    }
    rpc_access_facts(copy, &label_rid, &package_only, &ac_grant);
    /* A label of Medium does not keep an AppContainer caller out (measured); a caller of another kind below it is refused */
    if (label_rid == SECURITY_MANDATORY_MEDIUM_RID)
        nolabel = rpc_copy_access_descriptor(sd, FALSE, &unused);
    LocalFree(default_sd);
    if (InterlockedCompareExchange(&com_access_gate, 1, 0))
    {
        free(copy);
        free(nolabel);
        return RPC_E_TOO_LATE;
    }
    com_access_label_applies = label;
    com_access_label_rid = label_rid;
    com_access_package_only = package_only;
    com_access_ac_grant = ac_grant;
    com_access_descriptor_nolabel = nolabel;
    InterlockedExchangePointer(&com_access_descriptor, copy);
    return com_remoting_started ? RPC_E_TOO_LATE : S_OK;
}

/* The descriptor of an endpoint for com_access_descriptor: the principals the descriptor grants a COM right to and the
   user of this process (its own apartments call it too) get the client rights of a pipe; its mandatory label, if it has
   one, becomes the label of the endpoint (no write up). LocalFree the result. */
static PSECURITY_DESCRIPTOR rpc_endpoint_descriptor(void)
{
    union { TOKEN_USER user; BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]; } user;
    PSECURITY_DESCRIPTOR result = NULL;
    PACL dacl = NULL;
    BOOL present, defaulted;
    WCHAR *sddl, *sid;
    HANDLE token;
    DWORD len, i;
    ULONG label_rid;
    int label_found;
    void *ace;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return NULL;
    present = GetTokenInformation(token, TokenUser, &user, sizeof(user), &len);
    CloseHandle(token);
    if (!present || !GetSecurityDescriptorDacl(com_access_descriptor, &present, &dacl, &defaulted) || !present || !dacl)
        return NULL;
    /* A label the access check cannot read (it takes the object as System): the default endpoint, and the check of
       each call refuses the other processes */
    label_found = rpc_descriptor_label(com_access_descriptor, &label_rid);
    if (label_found < 0)
        return NULL;

    /* "(A;;0x12019b;;;" SID ")" per entry, "S:(ML;;NW;;;" SID ")", "D:" */
    len = 8 + (dacl->AceCount + 2) * (32 + 2 * SECURITY_MAX_SID_SIZE * 2);
    if (!(sddl = malloc(len * sizeof(WCHAR))))
        return NULL;
    wcscpy(sddl, L"D:");

    if (ConvertSidToStringSidW(user.user.User.Sid, &sid))
    {
        swprintf(sddl + wcslen(sddl), len - wcslen(sddl), L"(A;;0x12019b;;;%s)", sid);
        LocalFree(sid);
    }
    for (i = 0; i < dacl->AceCount; i++)
    {
        ACCESS_ALLOWED_ACE *allowed;

        if (!GetAce(dacl, i, &ace))
            continue;
        allowed = ace;
        /* COM_RIGHTS_EXECUTE itself: the check of each call does not map generic rights in an entry either; nor does
           it look at an inherit-only entry */
        if (allowed->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || (allowed->Header.AceFlags & INHERIT_ONLY_ACE) ||
            !(allowed->Mask & COM_RIGHTS_EXECUTE))
            continue;
        if (!ConvertSidToStringSidW((PSID)&allowed->SidStart, &sid))
            continue;
        swprintf(sddl + wcslen(sddl), len - wcslen(sddl), L"(A;;0x12019b;;;%s)", sid);
        LocalFree(sid);
    }
    /* The label that the access check of each call applies (rpc_descriptor_label), not just the first label entry.
       Without one there is no label check (measured: a Low caller and an AppContainer one that an entry admits get in):
       the pipe has the label of Low then, so that its own check lets them through and the DACL decides */
    if (!label_found)
        swprintf(sddl + wcslen(sddl), len - wcslen(sddl), L"S:(ML;;NW;;;LW)");
    else
    {
        /* A label of Medium does not keep an AppContainer caller out (measured), but the label of the pipe would (an
           AppContainer token is Low): the pipe has the label of Low then, and the check of each call refuses a caller
           below Medium that is not an AppContainer (a Low caller the pipe now lets through) */
        if (label_rid == SECURITY_MANDATORY_MEDIUM_RID && com_access_ac_grant)
            swprintf(sddl + wcslen(sddl), len - wcslen(sddl), L"S:(ML;;NW;;;LW)");
        else
            swprintf(sddl + wcslen(sddl), len - wcslen(sddl), L"S:(ML;;NW;;;S-1-16-%lu)", label_rid);
    }

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &result, NULL))
        result = NULL;
    free(sddl);
    return result;
}

/* Whether the token is an AppContainer's, and its integrity level (SECURITY_MANDATORY_*_RID); FALSE when it cannot be
   told */
static BOOL rpc_token_info(HANDLE token, BOOL *appcontainer, ULONG *level)
{
    union { TOKEN_MANDATORY_LABEL label; BYTE buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE]; } label;
    DWORD flag = 0, len;
    PSID sid;

    *appcontainer = FALSE;
    *level = 0;
    if (!GetTokenInformation(token, TokenIsAppContainer, &flag, sizeof(flag), &len))
        return FALSE;
    if (!GetTokenInformation(token, TokenIntegrityLevel, &label, sizeof(label), &len))
        return FALSE;
    sid = label.label.Label.Sid;
    if (!sid || !IsValidSid(sid) || !*GetSidSubAuthorityCount(sid))
        return FALSE;
    *appcontainer = flag != 0;
    *level = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
    return TRUE;
}

/* Whether the caller of a call may call the objects of this process: always without a descriptor and for a caller in
   this process; otherwise the access check of the caller's token against the descriptor for COM_RIGHTS_EXECUTE.
   A token below the integrity label of a descriptor keeps at most the read and execute rights of the mapping (the
   policy of the label decides which); where the label applies, the mapping puts COM_RIGHTS_EXECUTE in neither, so
   such a caller is refused whatever the policy, as the endpoint (no write up) refuses it. */
static BOOL rpc_caller_allowed(RPC_BINDING_HANDLE binding)
{
    static const GENERIC_MAPPING label_mapping =
    {
        STANDARD_RIGHTS_READ, COM_RIGHTS_EXECUTE, STANDARD_RIGHTS_EXECUTE,
        COM_RIGHTS_EXECUTE | COM_RIGHTS_EXECUTE_LOCAL | COM_RIGHTS_EXECUTE_REMOTE | COM_RIGHTS_ACTIVATE_LOCAL |
        COM_RIGHTS_ACTIVATE_REMOTE
    };
    static const GENERIC_MAPPING no_label_mapping =
    {
        COM_RIGHTS_EXECUTE, COM_RIGHTS_EXECUTE, COM_RIGHTS_EXECUTE,
        COM_RIGHTS_EXECUTE | COM_RIGHTS_EXECUTE_LOCAL | COM_RIGHTS_EXECUTE_REMOTE | COM_RIGHTS_ACTIVATE_LOCAL |
        COM_RIGHTS_ACTIVATE_REMOTE
    };
    const GENERIC_MAPPING *mapping;
    /* The descriptor first: the facts below were stored before it was published */
    PSECURITY_DESCRIPTOR descriptor = InterlockedCompareExchangePointer((void **)&com_access_descriptor, NULL, NULL);
    PRIVILEGE_SET privileges;
    DWORD privileges_len = sizeof(privileges), granted = 0;
    BOOL status = FALSE, appcontainer;
    HANDLE token;
    ULONG pid = 0, level;

    if (!descriptor)
        return TRUE;
    mapping = com_access_label_applies ? &label_mapping : &no_label_mapping;
    if (I_RpcBindingInqLocalClientPID(binding, &pid) == RPC_S_OK && pid == GetCurrentProcessId())
        return TRUE;

    /* Only the token of this call: a token the thread still holds would be read if the impersonation failed without
       saying so */
    if (!SetThreadToken(NULL, NULL) || RpcImpersonateClient(binding) != RPC_S_OK)
        return FALSE;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
        token = NULL;
    RpcRevertToSelf();
    if (!token)
        return FALSE;

    /* Two measured rules about who the caller is: a caller that is not an AppContainer and is below Medium is refused by a
       descriptor that names a package and not ALL APPLICATION PACKAGES; an AppContainer caller is not held back by a
       label of Medium. Both are only asked when the descriptor is of that kind. */
    if (com_access_package_only || com_access_descriptor_nolabel)
    {
        if (!rpc_token_info(token, &appcontainer, &level))
        {
            CloseHandle(token);
            return FALSE;
        }
        if (com_access_package_only && !appcontainer && level < SECURITY_MANDATORY_MEDIUM_RID)
        {
            CloseHandle(token);
            return FALSE;
        }
        if (com_access_descriptor_nolabel && appcontainer)
        {
            descriptor = com_access_descriptor_nolabel;
            mapping = &no_label_mapping;
        }
    }

    if (!AccessCheck(descriptor, token, COM_RIGHTS_EXECUTE, (PGENERIC_MAPPING)mapping, &privileges,
                     &privileges_len, &granted, &status))
        status = FALSE;
    CloseHandle(token);
    return status;
}
#endif

/* make the apartment reachable by other threads and processes and create the
 * IRemUnknown object */
void rpc_start_remoting(struct apartment *apt)
{
    if (!InterlockedExchange(&apt->remoting_started, TRUE))
    {
        WCHAR endpoint[200];
        RPC_STATUS status;
#ifdef __REACTOS__
        PSECURITY_DESCRIPTOR endpoint_sd = com_access_descriptor ? rpc_endpoint_descriptor() : NULL;
        RPC_POLICY policy = { sizeof(policy), endpoint_sd ? ROS_RPC_C_COM_ENDPOINT : 0, 0 };

        InterlockedExchange(&com_remoting_started, TRUE);
#endif

        get_rpc_endpoint(endpoint, &apt->oxid);

#ifdef __REACTOS__
        /* An endpoint made from the access permission of the process can admit callers that the default one does not:
           the interfaces of the process that are not COM's are not for those (see rosrpcendpoint.h) */
        status = RpcServerUseProtseqEpExW(
            rpctransportW,
            RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
            endpoint,
            endpoint_sd,
            &policy);
        if (endpoint_sd)
            LocalFree(endpoint_sd);
#else
        status = RpcServerUseProtseqEpW(
            rpctransportW,
            RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
            endpoint,
            NULL);
#endif
        if (status != RPC_S_OK)
            ERR("Couldn't register endpoint %s, status %ld\n", debugstr_w(endpoint), status);

        /* FIXME: move remote unknown exporting into this function */
    }
    start_apartment_remote_unknown(apt);
}

/******************************************************************************
 *            DllDebugObjectRPCHook    (combase.@)
 */
BOOL WINAPI DllDebugObjectRPCHook(BOOL trace, /* ORPC_INIT_ARGS * */ void *args)
{
    FIXME("%d, %p: stub\n", trace, args);

    return TRUE;
}

/******************************************************************************
 *            CoDecodeProxy    (combase.@)
 */
HRESULT WINAPI CoDecodeProxy(DWORD client_pid, UINT64 proxy_addr, ServerInformation *server_info)
{
    FIXME("%lx, %s, %p.\n", client_pid, wine_dbgstr_longlong(proxy_addr), server_info);
    return E_NOTIMPL;
}
