/*
 *	Running Object Table
 *
 *      Copyright 2007  Robert Shearman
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
#include <string.h>

#include "winerror.h"
#include "windef.h"
#include "winbase.h"

#include "irot.h"

#include "wine/list.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(rpcss);

/* define the structure of the running object table elements */
struct rot_entry
{
    struct list        entry;
    InterfaceData *object; /* marshaled running object*/
    InterfaceData *moniker; /* marshaled moniker that identifies this object */
    MonikerComparisonData *moniker_data; /* moniker comparison data that identifies this object */
    DWORD              cookie; /* cookie identifying this object */
    FILETIME           last_modified;
    LONG               refs;
    PSID               owner; /* user of the registering caller (from its token) */
    ULONG              pid; /* process of the registering caller, 0 if not known */
    DWORD              flags; /* ROTFLAGS_* of the registration */
};

static struct list RunningObjectTable = LIST_INIT(RunningObjectTable);

static CRITICAL_SECTION csRunningObjectTable;
static CRITICAL_SECTION_DEBUG critsect_debug =
{
    0, 0, &csRunningObjectTable,
    { &critsect_debug.ProcessLocksList, &critsect_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": csRunningObjectTable") }
};
static CRITICAL_SECTION csRunningObjectTable = { &critsect_debug, -1, 0, 0, 0, 0 };

static LONG last_cookie = 1;

static inline void rot_entry_release(struct rot_entry *rot_entry)
{
    if (!InterlockedDecrement(&rot_entry->refs))
    {
        free(rot_entry->object);
        free(rot_entry->moniker);
        free(rot_entry->moniker_data);
        free(rot_entry->owner);
        free(rot_entry);
    }
}

/*
 * The caller of the current call: its user SID (a copy, free()), whether it is the system or a service (the identities
 * that may register for any client), and its process id (0 if not known). The identity comes from impersonating the
 * caller, never from what it sends.
 */
static HRESULT rot_get_caller(handle_t h, PSID *sid, BOOL *service, ULONG *pid)
{
    BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    SID_IDENTIFIER_AUTHORITY nt = {SECURITY_NT_AUTHORITY};
    PSID service_sid = NULL;
    HANDLE token;
    DWORD size, length;
    BOOL member = FALSE;
    HRESULT hr = E_ACCESSDENIED;

    *sid = NULL;
    *service = FALSE;
    *pid = 0;

    if (RpcImpersonateClient(h) != RPC_S_OK)
        return E_ACCESSDENIED;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    {
        if (GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size) &&
            (length = GetLengthSid(user->User.Sid)) != 0 &&
            (*sid = malloc(length)) != NULL &&
            CopySid(length, *sid, user->User.Sid))
        {
            hr = S_OK;
            if (IsWellKnownSid(user->User.Sid, WinLocalSystemSid) ||
                IsWellKnownSid(user->User.Sid, WinLocalServiceSid) ||
                IsWellKnownSid(user->User.Sid, WinNetworkServiceSid))
                *service = TRUE;
            else if (AllocateAndInitializeSid(&nt, 1, SECURITY_SERVICE_RID, 0, 0, 0, 0, 0, 0, 0, &service_sid))
            {
                if (CheckTokenMembership(token, service_sid, &member) && member)
                    *service = TRUE;
                FreeSid(service_sid);
            }
        }
        CloseHandle(token);
    }
    RpcRevertToSelf();

    if (FAILED(hr))
    {
        free(*sid);
        *sid = NULL;
        return hr;
    }
    if (I_RpcBindingInqLocalClientPID(h, pid) != RPC_S_OK)
        *pid = 0;
    return S_OK;
}

/* An entry is seen by callers of its owner's user only, unless it was registered for any client */
static inline BOOL rot_entry_visible(const struct rot_entry *rot_entry, PSID sid)
{
    return (rot_entry->flags & ROTFLAGS_ALLOWANYCLIENT) || EqualSid(rot_entry->owner, sid);
}

HRESULT __cdecl IrotRegister(
    IrotHandle h,
    const MonikerComparisonData *data,
    const InterfaceData *obj,
    const InterfaceData *mk,
    const FILETIME *time,
    DWORD grfFlags,
    IrotCookie *cookie,
    IrotContextHandle *ctxt_handle)
{
    struct rot_entry *rot_entry;
    struct rot_entry *existing_rot_entry;
    PSID owner;
    BOOL service;
    ULONG pid;
    HRESULT hr;

    if (grfFlags & ~(ROTFLAGS_REGISTRATIONKEEPSALIVE|ROTFLAGS_ALLOWANYCLIENT))
    {
        WINE_ERR("Invalid grfFlags: 0x%08lx\n", grfFlags & ~(ROTFLAGS_REGISTRATIONKEEPSALIVE|ROTFLAGS_ALLOWANYCLIENT));
        return E_INVALIDARG;
    }

    *cookie = 0;

    if (FAILED(hr = rot_get_caller(h, &owner, &service, &pid)))
        return hr;

    /* Any client may connect only to a server that runs as a service identity (LocalService or RunAs servers on
     * Windows); an activate-as-activator caller, such as a plain interactive user, is refused */
    if ((grfFlags & ROTFLAGS_ALLOWANYCLIENT) && !service)
    {
        free(owner);
        return CO_E_WRONG_SERVER_IDENTITY;
    }

    if (!(rot_entry = calloc(1, sizeof(*rot_entry))))
    {
        free(owner);
        return E_OUTOFMEMORY;
    }

    rot_entry->refs = 1;
    rot_entry->owner = owner;
    rot_entry->pid = pid;
    rot_entry->flags = grfFlags;
    rot_entry->object = malloc(FIELD_OFFSET(InterfaceData, abData[obj->ulCntData]));
    if (!rot_entry->object)
    {
        rot_entry_release(rot_entry);
        return E_OUTOFMEMORY;
    }
    rot_entry->object->ulCntData = obj->ulCntData;
    memcpy(&rot_entry->object->abData, obj->abData, obj->ulCntData);

    rot_entry->last_modified = *time;

    rot_entry->moniker = malloc(FIELD_OFFSET(InterfaceData, abData[mk->ulCntData]));
    if (!rot_entry->moniker)
    {
        rot_entry_release(rot_entry);
        return E_OUTOFMEMORY;
    }
    rot_entry->moniker->ulCntData = mk->ulCntData;
    memcpy(&rot_entry->moniker->abData, mk->abData, mk->ulCntData);

    if (!(rot_entry->moniker_data = malloc(FIELD_OFFSET(MonikerComparisonData, abData[data->ulCntData]))))
    {
        rot_entry_release(rot_entry);
        return E_OUTOFMEMORY;
    }
    rot_entry->moniker_data->ulCntData = data->ulCntData;
    memcpy(&rot_entry->moniker_data->abData, data->abData, data->ulCntData);

    EnterCriticalSection(&csRunningObjectTable);

    hr = S_OK;

    /* only the entries the caller can see: another user's monikers are neither revealed nor in the way */
    LIST_FOR_EACH_ENTRY(existing_rot_entry, &RunningObjectTable, struct rot_entry, entry)
    {
        if (rot_entry_visible(existing_rot_entry, owner) &&
            (existing_rot_entry->moniker_data->ulCntData == data->ulCntData) &&
            !memcmp(&data->abData, &existing_rot_entry->moniker_data->abData, data->ulCntData))
        {
            hr = MK_S_MONIKERALREADYREGISTERED;
            WINE_TRACE("moniker already registered with cookie %ld\n", existing_rot_entry->cookie);
            break;
        }
    }

    list_add_tail(&RunningObjectTable, &rot_entry->entry);

    LeaveCriticalSection(&csRunningObjectTable);

    /* gives a registration identifier to the registered object*/
    *cookie = rot_entry->cookie = InterlockedIncrement(&last_cookie);
    *ctxt_handle = rot_entry;

    return hr;
}

HRESULT __cdecl IrotRevoke(
    IrotHandle h,
    IrotCookie cookie,
    IrotContextHandle *ctxt_handle,
    PInterfaceData *obj,
    PInterfaceData *mk)
{
    struct rot_entry *rot_entry;

    WINE_TRACE("%ld\n", cookie);

    EnterCriticalSection(&csRunningObjectTable);
    LIST_FOR_EACH_ENTRY(rot_entry, &RunningObjectTable, struct rot_entry, entry)
    {
        /* The registration that the context handle stands for, and only with its own cookie: a cookie is a small
         * number that any client can name, and revoking another client's registration would leave that client's
         * context handle pointing at a freed entry */
        if (rot_entry == *ctxt_handle && rot_entry->cookie == cookie)
        {
            HRESULT hr = S_OK;

            list_remove(&rot_entry->entry);
            LeaveCriticalSection(&csRunningObjectTable);

            *obj = MIDL_user_allocate(FIELD_OFFSET(InterfaceData, abData[rot_entry->object->ulCntData]));
            *mk = MIDL_user_allocate(FIELD_OFFSET(InterfaceData, abData[rot_entry->moniker->ulCntData]));
            if (*obj && *mk)
            {
                (*obj)->ulCntData = rot_entry->object->ulCntData;
                memcpy((*obj)->abData, rot_entry->object->abData, (*obj)->ulCntData);
                (*mk)->ulCntData = rot_entry->moniker->ulCntData;
                memcpy((*mk)->abData, rot_entry->moniker->abData, (*mk)->ulCntData);
            }
            else
            {
                MIDL_user_free(*obj);
                MIDL_user_free(*mk);
                hr = E_OUTOFMEMORY;
            }

            rot_entry_release(rot_entry);
            *ctxt_handle = NULL;
            return hr;
        }
    }
    LeaveCriticalSection(&csRunningObjectTable);

    return E_INVALIDARG;
}

HRESULT __cdecl IrotIsRunning(
    IrotHandle h,
    const MonikerComparisonData *data)
{
    const struct rot_entry *rot_entry;
    HRESULT hr = S_FALSE;
    PSID caller;
    BOOL service;
    ULONG pid;

    WINE_TRACE("\n");

    if (FAILED(rot_get_caller(h, &caller, &service, &pid)))
        return S_FALSE;

    EnterCriticalSection(&csRunningObjectTable);

    LIST_FOR_EACH_ENTRY(rot_entry, &RunningObjectTable, const struct rot_entry, entry)
    {
        if (rot_entry_visible(rot_entry, caller) &&
            (rot_entry->moniker_data->ulCntData == data->ulCntData) &&
            !memcmp(&data->abData, &rot_entry->moniker_data->abData, data->ulCntData))
        {
            hr = S_OK;
            break;
        }
    }
    LeaveCriticalSection(&csRunningObjectTable);

    free(caller);
    return hr;
}

HRESULT __cdecl IrotGetObject(
    IrotHandle h,
    const MonikerComparisonData *moniker_data,
    PInterfaceData *obj,
    IrotCookie *cookie)
{
    const struct rot_entry *rot_entry;
    PSID caller;
    BOOL service;
    ULONG pid;

    WINE_TRACE("%p\n", moniker_data);

    *cookie = 0;

    if (FAILED(rot_get_caller(h, &caller, &service, &pid)))
        return MK_E_UNAVAILABLE;

    EnterCriticalSection(&csRunningObjectTable);

    LIST_FOR_EACH_ENTRY(rot_entry, &RunningObjectTable, const struct rot_entry, entry)
    {
        HRESULT hr = S_OK;
        if (rot_entry_visible(rot_entry, caller) &&
            (rot_entry->moniker_data->ulCntData == moniker_data->ulCntData) &&
            !memcmp(&moniker_data->abData, &rot_entry->moniker_data->abData, moniker_data->ulCntData))
        {
            *obj = MIDL_user_allocate(FIELD_OFFSET(InterfaceData, abData[rot_entry->object->ulCntData]));
            if (*obj)
            {
                (*obj)->ulCntData = rot_entry->object->ulCntData;
                memcpy((*obj)->abData, rot_entry->object->abData, (*obj)->ulCntData);

                *cookie = rot_entry->cookie;
            }
            else
                hr = E_OUTOFMEMORY;

            LeaveCriticalSection(&csRunningObjectTable);

            free(caller);
            return hr;
        }
    }

    LeaveCriticalSection(&csRunningObjectTable);

    free(caller);
    return MK_E_UNAVAILABLE;
}

HRESULT __cdecl IrotNoteChangeTime(
    IrotHandle h,
    IrotCookie cookie,
    const FILETIME *last_modified_time)
{
    struct rot_entry *rot_entry;
    PSID caller;
    BOOL service;
    ULONG pid;

    WINE_TRACE("%ld %p\n", cookie, last_modified_time);

    if (FAILED(rot_get_caller(h, &caller, &service, &pid)))
        return E_INVALIDARG;

    /* only the process that registered the entry (its user, its process) changes its time: for anybody else the cookie
     * is unknown */
    EnterCriticalSection(&csRunningObjectTable);
    LIST_FOR_EACH_ENTRY(rot_entry, &RunningObjectTable, struct rot_entry, entry)
    {
        if (rot_entry->cookie == cookie && rot_entry->pid == pid && EqualSid(rot_entry->owner, caller))
        {
            rot_entry->last_modified = *last_modified_time;
            LeaveCriticalSection(&csRunningObjectTable);
            free(caller);
            return S_OK;
        }
    }
    LeaveCriticalSection(&csRunningObjectTable);

    free(caller);
    return E_INVALIDARG;
}

HRESULT __cdecl IrotGetTimeOfLastChange(
    IrotHandle h,
    const MonikerComparisonData *moniker_data,
    FILETIME *time)
{
    const struct rot_entry *rot_entry;
    HRESULT hr = MK_E_UNAVAILABLE;
    PSID caller;
    BOOL service;
    ULONG pid;

    WINE_TRACE("%p\n", moniker_data);

    memset(time, 0, sizeof(*time));

    if (FAILED(rot_get_caller(h, &caller, &service, &pid)))
        return MK_E_UNAVAILABLE;

    EnterCriticalSection(&csRunningObjectTable);
    LIST_FOR_EACH_ENTRY(rot_entry, &RunningObjectTable, const struct rot_entry, entry)
    {
        if (rot_entry_visible(rot_entry, caller) &&
            (rot_entry->moniker_data->ulCntData == moniker_data->ulCntData) &&
            !memcmp(&moniker_data->abData, &rot_entry->moniker_data->abData, moniker_data->ulCntData))
        {
            *time = rot_entry->last_modified;
            hr = S_OK;
            break;
        }
    }
    LeaveCriticalSection(&csRunningObjectTable);

    free(caller);
    return hr;
}

HRESULT __cdecl IrotEnumRunning(
    IrotHandle h,
    PInterfaceList *list)
{
    const struct rot_entry *rot_entry;
    HRESULT hr = S_OK;
    ULONG moniker_count = 0;
    ULONG i = 0;
    PSID caller;
    BOOL service;
    ULONG pid;

    WINE_TRACE("\n");

    *list = NULL;
    if (FAILED(hr = rot_get_caller(h, &caller, &service, &pid)))
        return hr;

    EnterCriticalSection(&csRunningObjectTable);

    /* the entries the caller can see */
    LIST_FOR_EACH_ENTRY( rot_entry, &RunningObjectTable, const struct rot_entry, entry )
        if (rot_entry_visible(rot_entry, caller))
            moniker_count++;

    *list = MIDL_user_allocate(FIELD_OFFSET(InterfaceList, interfaces[moniker_count]));
    if (*list)
    {
        (*list)->size = moniker_count;
        LIST_FOR_EACH_ENTRY( rot_entry, &RunningObjectTable, const struct rot_entry, entry )
        {
            if (!rot_entry_visible(rot_entry, caller))
                continue;
            (*list)->interfaces[i] = MIDL_user_allocate(FIELD_OFFSET(InterfaceData, abData[rot_entry->moniker->ulCntData]));
            if (!(*list)->interfaces[i])
            {
                /* the entries copied so far, 0 to i - 1 */
                ULONG end = i;
                for (i = 0; i < end; i++)
                    MIDL_user_free((*list)->interfaces[i]);
                MIDL_user_free(*list);
                *list = NULL;
                hr = E_OUTOFMEMORY;
                break;
            }
            (*list)->interfaces[i]->ulCntData = rot_entry->moniker->ulCntData;
            memcpy((*list)->interfaces[i]->abData, rot_entry->moniker->abData, rot_entry->moniker->ulCntData);
            i++;
        }
    }
    else
        hr = E_OUTOFMEMORY;

    LeaveCriticalSection(&csRunningObjectTable);

    free(caller);
    return hr;
}

void __RPC_USER IrotContextHandle_rundown(IrotContextHandle ctxt_handle)
{
    struct rot_entry *rot_entry = ctxt_handle;
    EnterCriticalSection(&csRunningObjectTable);
    list_remove(&rot_entry->entry);
    LeaveCriticalSection(&csRunningObjectTable);
    rot_entry_release(rot_entry);
}

void * __RPC_USER MIDL_user_allocate(SIZE_T size)
{
    return I_RpcAllocate(size);
}

void __RPC_USER MIDL_user_free(void * p)
{
    I_RpcFree(p);
}
