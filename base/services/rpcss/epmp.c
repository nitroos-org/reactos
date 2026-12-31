/*
 * Endpoint Mapper
 *
 * Copyright (C) 2007 Robert Shearman for CodeWeavers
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

#include "epm.h"

#include "wine/debug.h"
#include "wine/list.h"

WINE_DEFAULT_DEBUG_CHANNEL(ole);

struct registered_ept_entry
{
    struct list entry;
    GUID object;
    RPC_SYNTAX_IDENTIFIER iface;
    RPC_SYNTAX_IDENTIFIER syntax;
    char *protseq;
    char *endpoint;
    char *address;
    char annotation[ept_max_annotation_size];
    PSID owner;    /* user of the registrant, from its token */
    BOOL service;  /* registered by the system or a service identity */
    BOOL fresh;    /* added by the ept_insert call in progress */
    HANDLE process; /* the registrant's process (SYNCHRONIZE): the entry ends with it; NULL when not known */
};

static struct list registered_ept_entry_list = LIST_INIT(registered_ept_entry_list);

static CRITICAL_SECTION csEpm;
static CRITICAL_SECTION_DEBUG critsect_debug =
{
    0, 0, &csEpm,
    { &critsect_debug.ProcessLocksList, &critsect_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": csEpm") }
};
static CRITICAL_SECTION csEpm = { &critsect_debug, -1, 0, 0, 0, 0 };

static const UUID nil_object;

/* must be called inside csEpm */
static void delete_registered_ept_entry(struct registered_ept_entry *entry)
{
    I_RpcFree(entry->protseq);
    I_RpcFree(entry->endpoint);
    I_RpcFree(entry->address);
    list_remove(&entry->entry);
    free(entry->owner);
    if (entry->process)
        CloseHandle(entry->process);
    free(entry);
}

/* must be called inside csEpm. An entry ends with the process that registered it, as on Windows, where it is gone
 * a few seconds after the registrant exits without unregistering: here it is dropped at the next call to the map */
static void delete_ended_ept_entries(void)
{
    struct registered_ept_entry *entry, *next;

    LIST_FOR_EACH_ENTRY_SAFE(entry, next, &registered_ept_entry_list, struct registered_ept_entry, entry)
    {
        if (entry->process && WaitForSingleObject(entry->process, 0) == WAIT_OBJECT_0)
        {
            WINE_TRACE("registrant of the entry for %s %s has ended\n", wine_dbgstr_guid(&entry->iface.SyntaxGUID),
                       entry->protseq);
            delete_registered_ept_entry(entry);
        }
    }
}

/* The process of a local caller, opened for SYNCHRONIZE; NULL when the transport does not tell it or the process
 * cannot be opened (then its entries stay until they are removed, as before), or when it is this process. This
 * service's own identity may not open the processes of other users: the caller opens its own process */
static HANDLE epm_open_caller_process(handle_t h)
{
    HANDLE process;
    ULONG pid;

    if (I_RpcBindingInqLocalClientPID(h, &pid) != RPC_S_OK || pid == GetCurrentProcessId())
        return NULL;
    process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!process && RpcImpersonateClient(h) == RPC_S_OK)
    {
        process = OpenProcess(SYNCHRONIZE, FALSE, pid);
        RpcRevertToSelf();
    }
    return process;
}

/* Identifies the caller by impersonating it: its user and whether that is the system or a service identity */
static BOOL epm_get_caller(handle_t h, PSID *sid, BOOL *service)
{
    BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    SID_IDENTIFIER_AUTHORITY nt = {SECURITY_NT_AUTHORITY};
    PSID service_sid = NULL;
    HANDLE token;
    DWORD size, length;
    BOOL member = FALSE;

    *sid = NULL;
    *service = FALSE;

    if (RpcImpersonateClient(h) != RPC_S_OK)
        return FALSE;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token))
    {
        if (GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size) &&
            (length = GetLengthSid(user->User.Sid)) != 0 &&
            (*sid = malloc(length)) != NULL &&
            !CopySid(length, *sid, user->User.Sid))
        {
            free(*sid);
            *sid = NULL;
        }
        if (*sid)
        {
            if (IsWellKnownSid(*sid, WinLocalSystemSid) ||
                IsWellKnownSid(*sid, WinLocalServiceSid) ||
                IsWellKnownSid(*sid, WinNetworkServiceSid))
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

    return *sid != NULL;
}

/* Adds an entry after the entries it must not displace: a system or service entry goes before the first entry
 * of other callers, any other entry goes last */
static void add_ept_entry(struct registered_ept_entry *new_entry)
{
    struct registered_ept_entry *entry;

    if (new_entry->service)
    {
        LIST_FOR_EACH_ENTRY(entry, &registered_ept_entry_list, struct registered_ept_entry, entry)
        {
            if (!entry->service)
            {
                list_add_before(&entry->entry, &new_entry->entry);
                return;
            }
        }
    }
    list_add_tail(&registered_ept_entry_list, &new_entry->entry);
}

static inline BOOL same_string(const char *a, const char *b)
{
    return (!a || !b) ? (a == b) : !strcmp(a, b);
}

/* Finds the first matching entry; with an owner, the first matching entry of that owner. With exact, the endpoint
 * and the address must match too. Entries added by the ept_insert call in progress are not found */
static struct registered_ept_entry *find_ept_entry(
    const RPC_SYNTAX_IDENTIFIER *iface, const RPC_SYNTAX_IDENTIFIER *syntax,
    const char *protseq, const char *endpoint, const char *address,
    const UUID *object, PSID owner, BOOL exact)
{
    struct registered_ept_entry *entry;
    LIST_FOR_EACH_ENTRY(entry, &registered_ept_entry_list, struct registered_ept_entry, entry)
    {
        if (entry->fresh) continue;
        if (owner && !EqualSid(entry->owner, owner)) continue;
        if (exact && (!same_string(entry->endpoint, endpoint) || !same_string(entry->address, address))) continue;
        if (memcmp(&entry->iface, iface, sizeof(RPC_SYNTAX_IDENTIFIER))) continue;
        if (memcmp(&entry->syntax, syntax, sizeof(RPC_SYNTAX_IDENTIFIER))) continue;
        if (strcmp(entry->protseq, protseq)) continue;
        if (memcmp(&entry->object, object, sizeof(UUID))) continue;
	WINE_TRACE("found entry with iface %d.%d %s, syntax %d.%d %s, protseq %s, object %s\n",
                   entry->iface.SyntaxVersion.MajorVersion, entry->iface.SyntaxVersion.MinorVersion,
                   wine_dbgstr_guid(&entry->iface.SyntaxGUID),
                   entry->syntax.SyntaxVersion.MajorVersion, entry->syntax.SyntaxVersion.MinorVersion,
                   wine_dbgstr_guid(&entry->syntax.SyntaxGUID), protseq,
                   wine_dbgstr_guid(&entry->object));
        return entry;
    }
    WINE_TRACE("not found\n");
    return NULL;
}

/* TowerExplode for the tower of a request, which may be absent: then it names no binding */
static RPC_STATUS epm_explode_tower(const twr_t *tower, RPC_SYNTAX_IDENTIFIER *iface, RPC_SYNTAX_IDENTIFIER *syntax,
                                    char **protseq, char **endpoint, char **address)
{
    if (!tower)
        return EPT_S_NOT_REGISTERED;
    return TowerExplode(tower, iface, syntax, protseq, endpoint, address);
}

void __RPC_USER ept_lookup_handle_t_rundown(ept_lookup_handle_t entry_handle)
{
    WINE_FIXME("%p\n", entry_handle);
}

void __cdecl ept_insert(handle_t h,
                        unsigned32 num_ents,
                        ept_entry_t entries[],
                        boolean32 replace,
                        error_status_t *status)
{
    unsigned32 i;
    RPC_STATUS rpc_status;
    PSID owner;
    BOOL service;
    DWORD owner_length;
    HANDLE process;
    struct list parsed = LIST_INIT(parsed);
    struct registered_ept_entry *entry, *next;

    WINE_TRACE("(%p, %lu, %p, %lu, %p)\n", h, num_ents, entries, replace, status);

    *status = RPC_S_OK;

    /* Every entry belongs to the user who registers it, as told by its token, never by the request */
    if (!epm_get_caller(h, &owner, &service))
    {
        *status = EPT_S_CANT_PERFORM_OP;
        return;
    }
    owner_length = GetLengthSid(owner);
    process = epm_open_caller_process(h);

    /* The data of the caller is read before the map is locked. The entries before one that cannot be read are kept */
    for (i = 0; i < num_ents; i++)
    {
        entry = malloc(sizeof(*entry));
        if (!entry)
        {
            /* FIXME: cleanup code to delete added entries */
            *status = EPT_S_CANT_PERFORM_OP;
            break;
        }
        entry->process = NULL;
        if (process && !DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &entry->process, 0, FALSE,
                                        DUPLICATE_SAME_ACCESS))
            entry->process = NULL;
        if (!(entry->owner = malloc(owner_length)) || !CopySid(owner_length, entry->owner, owner))
        {
            if (entry->process)
                CloseHandle(entry->process);
            free(entry->owner);
            free(entry);
            *status = EPT_S_CANT_PERFORM_OP;
            break;
        }
        entry->service = service;
        entry->fresh = TRUE;
        memcpy(entry->annotation, entries[i].annotation, sizeof(entries[i].annotation));
        rpc_status = epm_explode_tower(entries[i].tower, &entry->iface, &entry->syntax,
                                       &entry->protseq, &entry->endpoint,
                                       &entry->address);
        if (rpc_status != RPC_S_OK)
        {
            WINE_WARN("TowerExplode failed %lu\n", rpc_status);
            *status = rpc_status;
            if (entry->process)
                CloseHandle(entry->process);
            free(entry->owner);
            free(entry);
            break; /* FIXME: more cleanup? */
        }

        entry->object = entries[i].object;
        list_add_tail(&parsed, &entry->entry);
    }

    EnterCriticalSection(&csEpm);

    delete_ended_ept_entries();

    LIST_FOR_EACH_ENTRY_SAFE(entry, next, &parsed, struct registered_ept_entry, entry)
    {
        list_remove(&entry->entry);

        if (replace)
        {
            /* Replace only an entry of the same registrant, the same binding first, and keep its place. An entry
             * of another user stays where it is, and the new one goes after it. The entries of one call do not
             * replace each other */
            /* FIXME: correct find algorithm */
            struct registered_ept_entry *old_entry = find_ept_entry(&entry->iface, &entry->syntax, entry->protseq, entry->endpoint, entry->address, &entry->object, owner, TRUE);
            if (!old_entry)
                old_entry = find_ept_entry(&entry->iface, &entry->syntax, entry->protseq, entry->endpoint, entry->address, &entry->object, owner, FALSE);
            if (old_entry)
            {
                list_add_before(&old_entry->entry, &entry->entry);
                delete_registered_ept_entry(old_entry);
                continue;
            }
        }
        add_ept_entry(entry);
    }

    LIST_FOR_EACH_ENTRY(entry, &registered_ept_entry_list, struct registered_ept_entry, entry)
        entry->fresh = FALSE;

    LeaveCriticalSection(&csEpm);

    if (process)
        CloseHandle(process);
    free(owner);
}

void __cdecl ept_delete(handle_t h,
                        unsigned32 num_ents,
                        ept_entry_t entries[],
                        error_status_t *status)
{
    unsigned32 i;
    RPC_STATUS rpc_status;
    PSID owner;
    BOOL service;

    *status = RPC_S_OK;

    WINE_TRACE("(%p, %lu, %p, %p)\n", h, num_ents, entries, status);

    if (!epm_get_caller(h, &owner, &service))
    {
        *status = EPT_S_CANT_PERFORM_OP;
        return;
    }

    for (i = 0; i < num_ents; i++)
    {
        struct registered_ept_entry *entry;
        RPC_SYNTAX_IDENTIFIER iface, syntax;
        GUID object = entries[i].object;
        char *protseq;
        char *endpoint;
        char *address;

        /* The data of the caller is read before the map is locked */
        rpc_status = epm_explode_tower(entries[i].tower, &iface, &syntax, &protseq,
                                       &endpoint, &address);
        if (rpc_status != RPC_S_OK)
            break;

        EnterCriticalSection(&csEpm);

        delete_ended_ept_entries();

        /* Only the registrant's user removes an entry, and only the binding it names; the entry of another user is
         * refused, not removed */
        entry = find_ept_entry(&iface, &syntax, protseq, endpoint, address, &object, owner, TRUE);
        if (entry)
            delete_registered_ept_entry(entry);
        else if (find_ept_entry(&iface, &syntax, protseq, endpoint, address, &object, NULL, TRUE))
            *status = EPT_S_CANT_PERFORM_OP;
        else
            *status = EPT_S_NOT_REGISTERED;

        LeaveCriticalSection(&csEpm);

        I_RpcFree(protseq);
        I_RpcFree(endpoint);
        I_RpcFree(address);

        if (*status != RPC_S_OK)
            break;
    }

    free(owner);
}

void __cdecl ept_lookup(handle_t h,
                        unsigned32 inquiry_type,
                        uuid_p_t object,
                        rpc_if_id_p_t interface_id,
                        unsigned32 vers_option,
                        ept_lookup_handle_t *entry_handle,
                        unsigned32 max_ents,
                        unsigned32 *num_ents,
                        ept_entry_t entries[],
                        error_status_t *status)
{
    WINE_FIXME("(%p, %p, %p): stub\n", h, entry_handle, status);

    *status = EPT_S_CANT_PERFORM_OP;
}

void __cdecl ept_map(handle_t h,
                     uuid_p_t object,
                     twr_p_t map_tower,
                     ept_lookup_handle_t *entry_handle,
                     unsigned32 max_towers,
                     unsigned32 *num_towers,
                     twr_p_t *towers,
                     error_status_t *status)
{
    RPC_STATUS rpc_status;
    RPC_SYNTAX_IDENTIFIER iface, syntax;
    char *protseq;
    struct registered_ept_entry *entry;
    GUID no_object = nil_object;

    *status = RPC_S_OK;
    *num_towers = 0;

    WINE_TRACE("(%p, %p, %p, %p, %lu, %p, %p, %p)\n", h, object, map_tower,
          entry_handle, max_towers, num_towers, towers, status);

    /* The object and the tower are full pointers: both may be absent. No object means the nil object */
    if (!object)
        object = &no_object;

    rpc_status = epm_explode_tower(map_tower, &iface, &syntax, &protseq,
                                   NULL, NULL);
    if (rpc_status != RPC_S_OK)
    {
        *status = rpc_status;
        return;
    }

    EnterCriticalSection(&csEpm);

    delete_ended_ept_entries();

    LIST_FOR_EACH_ENTRY(entry, &registered_ept_entry_list, struct registered_ept_entry, entry)
    {
        if (IsEqualGUID(&entry->iface.SyntaxGUID, &iface.SyntaxGUID) &&
            (entry->iface.SyntaxVersion.MajorVersion == iface.SyntaxVersion.MajorVersion) &&
            (entry->iface.SyntaxVersion.MinorVersion >= iface.SyntaxVersion.MinorVersion) &&
            !memcmp(&entry->syntax, &syntax, sizeof(syntax)) &&
            !strcmp(entry->protseq, protseq) &&
            IsEqualGUID(object, &entry->object))
        {
            /* Entries come in list order, so an entry that is already registered is returned before one added
             * by another user later. Count only the towers returned: a count above max_towers cannot be sent */
            if (*num_towers >= max_towers)
                break;
            rpc_status = TowerConstruct(&entry->iface, &entry->syntax,
                                        entry->protseq, entry->endpoint,
                                        entry->address,
                                        &towers[*num_towers]);
            if (rpc_status != RPC_S_OK)
            {
                *status = rpc_status;
                break; /* FIXME: more cleanup? */
            }
            (*num_towers)++;
        }
    }

    LeaveCriticalSection(&csEpm);

    I_RpcFree(protseq);
}

void __cdecl ept_lookup_handle_free(handle_t h,
                                    ept_lookup_handle_t *entry_handle,
                                    error_status_t *status)
{
    WINE_FIXME("(%p, %p, %p): stub\n", h, entry_handle, status);

    *status = EPT_S_CANT_PERFORM_OP;
}

void __cdecl ept_inq_object(handle_t h,
                            GUID *ept_object,
                            error_status_t *status)
{
    WINE_FIXME("(%p, %p, %p): stub\n", h, ept_object, status);

    *status = EPT_S_CANT_PERFORM_OP;
}

void __cdecl ept_mgmt_delete(handle_t h,
                             boolean32 object_speced,
                             uuid_p_t object,
                             twr_p_t tower,
                             error_status_t *status)
{
    WINE_FIXME("(%p, %ld, %p, %p, %p): stub\n", h, object_speced, object, tower, status);

    *status = EPT_S_CANT_PERFORM_OP;
}
