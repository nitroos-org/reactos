/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * FILE:             subsys/system/dhcp/api.c
 * PURPOSE:          DHCP client api handlers
 * PROGRAMMER:       arty
 */

#include <rosdhcp.h>
#include <sddl.h>
#include <pseh/pseh2.h>

#define NDEBUG
#include <reactos/debug.h>

static CRITICAL_SECTION ApiCriticalSection;
static BOOL ApiCriticalSectionReady = FALSE;

extern HANDLE hAdapterStateChangedEvent;

VOID ApiInit() {
    /* ServiceMain can run again in the same process after a stop and start: initialize the lock once */
    if (!ApiCriticalSectionReady)
    {
        InitializeCriticalSection( &ApiCriticalSection );
        ApiCriticalSectionReady = TRUE;
    }
}

VOID ApiLock() {
    EnterCriticalSection( &ApiCriticalSection );
}

VOID ApiUnlock() {
    LeaveCriticalSection( &ApiCriticalSection );
}

VOID ApiFree() {
    DeleteCriticalSection( &ApiCriticalSection );
}

static BOOL RpcRegistered = FALSE;

/* The endpoint: SYSTEM and the administrators have all access; every other caller may read and write the pipe and may not
   create one more instance of it (the service on the other side must be this one). The rights are the ones a client of an
   RPC pipe needs: read and write data, extended attributes and attributes, synchronize, read the descriptor. Anonymous and
   Everyone are not in it: a caller must have logged on. The service accounts of the other services are named, as their
   tokens are not required to hold Authenticated Users. The mandatory label is the one that the default descriptor of an RPC pipe
   has (Untrusted, no write up), so that the DACL decides who may connect, as before. The descriptor is a second line of
   defence: the interface can also be reached over the other endpoints of the process it runs in, so the security callback of the
   interface and the check in each method decide who may do what. */
#define DHCP_PIPE_CLIENT_RIGHTS L"0x1201bb"
#define DHCP_ENDPOINT_SDDL \
    L"D:(A;;GA;;;SY)(A;;GA;;;BA)" \
    L"(A;;" DHCP_PIPE_CLIENT_RIGHTS L";;;AU)" \
    L"(A;;" DHCP_PIPE_CLIENT_RIGHTS L";;;LS)" \
    L"(A;;" DHCP_PIPE_CLIENT_RIGHTS L";;;NS)" \
    L"S:(ML;;NW;;;S-1-16-0)"

/* Who the caller of the call in progress is, found by taking the caller's token. Binding is the handle of the call, or NULL
   inside a method. Anyone who logged on may ask for the options of a lease and renew it (measured on Windows 10); registering
   the names in the DNS is for SYSTEM, the administrators and the network configuration operators (measured on Windows 10), and
   so are the other methods that change the configuration of the machine (not measured). A caller that cannot be impersonated, or that is anonymous,
   is none of them. */
static
BOOL
ApiCallerAllowed(
    _In_opt_ RPC_BINDING_HANDLE Binding,
    _In_ BOOL ChangesState)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    PSID AnonymousSid = NULL, SystemSid = NULL, AdminsSid = NULL, OperatorsSid = NULL;
    HANDLE Token = NULL;
    PTOKEN_USER User = NULL;
    DWORD Size = 0;
    BOOL Impersonating = FALSE, Allowed = FALSE, Member;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return FALSE;
    Impersonating = TRUE;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
        goto done;

    GetTokenInformation(Token, TokenUser, NULL, 0, &Size);
    if (Size == 0)
        goto done;
    User = HeapAlloc(GetProcessHeap(), 0, Size);
    if (User == NULL || !GetTokenInformation(Token, TokenUser, User, Size, &Size))
        goto done;

    if (!AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_ANONYMOUS_LOGON_RID, 0, 0, 0, 0, 0, 0, 0, &AnonymousSid))
        goto done;
    if (EqualSid(User->User.Sid, AnonymousSid))
        goto done;

    if (!ChangesState)
    {
        Allowed = TRUE;
        goto done;
    }

    if (!AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &SystemSid) ||
        !AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &AdminsSid) ||
        !AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_NETWORK_CONFIGURATION_OPS,
                                  0, 0, 0, 0, 0, 0, &OperatorsSid))
        goto done;

    if ((CheckTokenMembership(Token, SystemSid, &Member) && Member) ||
        (CheckTokenMembership(Token, AdminsSid, &Member) && Member) ||
        (CheckTokenMembership(Token, OperatorsSid, &Member) && Member))
        Allowed = TRUE;

done:
    if (Impersonating)
        RpcRevertToSelfEx(Binding);
    if (Token)
        CloseHandle(Token);
    if (User)
        HeapFree(GetProcessHeap(), 0, User);
    if (AnonymousSid)
        FreeSid(AnonymousSid);
    if (SystemSid)
        FreeSid(SystemSid);
    if (AdminsSid)
        FreeSid(AdminsSid);
    if (OperatorsSid)
        FreeSid(OperatorsSid);

    return Allowed;
}

/* The security callback of the interface: no call from a caller that is anonymous or cannot be told. */
static
RPC_STATUS
RPC_ENTRY
ApiSecurityCallback(
    _In_ RPC_IF_HANDLE Interface,
    _In_ void *Context)
{
    return ApiCallerAllowed((RPC_BINDING_HANDLE)Context, FALSE) ? RPC_S_OK : RPC_S_ACCESS_DENIED;
}

/* The service shares its process (svchost -k netsvcs) with other services. Its interface listens on its own
   (auto-listen), so no service of the process starts or stops the listening of the others, and it is registered
   before the service reports that it runs (no thread to race a stop). The service runs without its API when the
   registration fails, as it did before. */
VOID
InitRpc(VOID)
{
    RPC_STATUS Status;
    PSECURITY_DESCRIPTOR EndpointSd = NULL;

    /* without its descriptor the endpoint is not made (the service then runs without its API) */
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(DHCP_ENDPOINT_SDDL, SDDL_REVISION_1, &EndpointSd, NULL))
    {
        DPRINT1("The descriptor of the endpoint failed (error %lu)\n", GetLastError());
        return;
    }

    Status = RpcServerUseProtseqEpW(L"ncacn_np", 20, L"\\pipe\\dhcpcsvc", EndpointSd);
    LocalFree(EndpointSd);
    if (Status != RPC_S_OK && Status != RPC_S_DUPLICATE_ENDPOINT)
    {
        DPRINT1("RpcServerUseProtseqEpW() failed (Status %lx)\n", Status);
        return;
    }

    /* local callers only; the callback refuses a caller that is anonymous or cannot be told */
    Status = RpcServerRegisterIfEx(Server_dhcpcsvc_v0_0_s_ifspec, NULL, NULL,
                                   RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_LOCAL_ONLY,
                                   RPC_C_LISTEN_MAX_CALLS_DEFAULT, ApiSecurityCallback);
    if (Status != RPC_S_OK)
    {
        DPRINT1("RpcServerRegisterIfEx() failed (Status %lx)\n", Status);
        return;
    }

    RpcRegistered = TRUE;
}

VOID
ShutdownRpc(VOID)
{
    /* Only this interface goes, once the calls in it have returned (the service state is torn down next);
       the other services of the process keep listening. The next start registers it again. */
    if (RpcRegistered)
    {
        RpcServerUnregisterIf(Server_dhcpcsvc_v0_0_s_ifspec, NULL, TRUE);
        RpcRegistered = FALSE;
    }
}

static
PBYTE
GetVendorOption(
    _In_ PBYTE Data,
    _In_ ULONG Length,
    _In_ ULONG OptionId)
{
    DWORD Offset, OptionLength;
    PBYTE Ptr;

    Ptr = Data;
    Offset = 0;
    while (Offset < Length)
    {
        /* the header and the body of an entry must lie in the data; the data come from the DHCP server */
        if (Length - Offset < 2)
            return NULL;

        OptionLength = (DWORD)*(Ptr + 1);
        if (OptionLength > Length - Offset - 2)
            return NULL;

        if ((DWORD)*Ptr == OptionId)
            return Ptr;

        Offset += (OptionLength + 2);
        Ptr += (OptionLength + 2);
    }

    return NULL;
}

/* What a call of RequestParams may ask and get: the ids of the options of a lease are one byte, one stored option is not
   longer than what the parser can join from one received datagram (the receive buffer after the fixed part and the cookie,
   plus file and sname when they carry options), and the reply is bounded as a whole. The bound caps the reply; the storage
   of an option is exact. A renewal that a caller starts is not started again within that many milliseconds while the
   adapter is not bound. */
#define DHCP_RPC_MAX_OPTION_ID  255
#define DHCP_RPC_MAX_OPTION_LEN (DHCP_RECEIVE_MAX - DHCP_FIXED_NON_UDP - 4 + DHCP_FILE_LEN + DHCP_SNAME_LEN)
#define DHCP_RPC_RENEW_INTERVAL 10000
#define DHCP_RPC_MAX_PARAMS     1024
#define DHCP_RPC_MAX_REPLY      0x100000

/* This represents the service portion of the DHCP client API */

/* Function 0 */
DWORD
__stdcall
Server_EnableDhcp(
    _In_ PDHCP_SERVER_NAME ServerName,
    _In_ LPWSTR AdapterName,
    _In_ BOOL Enable)
{
    PDHCP_ADAPTER Adapter;
    struct protocol* proto;
    DWORD ret = ERROR_SUCCESS;

    DPRINT1("Server_EnableDhcp(%S %u)\n", AdapterName, Enable);

    if (!ApiCallerAllowed(NULL, TRUE))
        return ERROR_ACCESS_DENIED;

    /* the lock is let go when the body ends and when it faults, so that a fault of a method cannot leave the service locked */
    ApiLock();
    _SEH2_TRY
    {

    Adapter = AdapterFindName(AdapterName);
    if (Adapter == NULL)
    {
        ret = ERROR_FILE_NOT_FOUND;
        goto done;
    }

    DPRINT1("Adapter: %p\n", Adapter);

    if (Enable)
    {
        DPRINT1("Enable DHCP for Adapter: %p\n", Adapter);

        if (Adapter->DhclientState.state != S_STATIC)
        {
            DPRINT1("The Adapter is already enabled!\n");
            goto done;
        }

        /* the static addresses and routes go, and the lease is the only configuration of the adapter */
        RemoveStaticConfiguration(Adapter);

        add_protocol(Adapter->DhclientInfo.name,
                     Adapter->DhclientInfo.rfdesc, got_one,
                     &Adapter->DhclientInfo);

        Adapter->DhclientInfo.client->state = S_INIT;
        state_reboot(&Adapter->DhclientInfo);
    }
    else
    {
        DPRINT1("Disable DHCP for Adapter: %p\n", Adapter);

        if (Adapter->DhclientState.state == S_STATIC)
        {
            DPRINT1("The Adapter is already disabled!\n");
            goto done;
        }

        Adapter->DhclientState.state = S_STATIC;
        proto = find_protocol_by_adapter(&Adapter->DhclientInfo);
        if (proto)
            remove_protocol(proto);
    }

    if (hAdapterStateChangedEvent != NULL)
        SetEvent(hAdapterStateChangedEvent);

done:
        ;
    }
    _SEH2_FINALLY
    {
        ApiUnlock();
    }
    _SEH2_END;

    return ret;
}

/* Function 1 */
DWORD
__stdcall
Server_AcquireParameters(
    _In_ PDHCP_SERVER_NAME ServerName,
    _In_ LPWSTR AdapterName)
{
    PDHCP_ADAPTER Adapter;
    struct protocol* proto;
    DWORD ret = ERROR_SUCCESS;

    DPRINT("Server_AcquireParameters(%S)\n", AdapterName);

    /* a renewal is open to anyone who logged on: measured on Windows 10 */
    if (!ApiCallerAllowed(NULL, FALSE))
        return ERROR_ACCESS_DENIED;

    /* the lock is let go when the body ends and when it faults, so that a fault of a method cannot leave the service locked */
    ApiLock();
    _SEH2_TRY
    {

    Adapter = AdapterFindName(AdapterName);
    if (Adapter == NULL || Adapter->DhclientState.state == S_STATIC)
    {
        ret = ERROR_FILE_NOT_FOUND;
        goto done;
    }

    DPRINT("Adapter: %p\n", Adapter);

    proto = find_protocol_by_adapter(&Adapter->DhclientInfo);

    /* A renewal that is still being answered (a request is out and the adapter listens for the answer) is not started again
       within a few seconds: the request in flight keeps its timers, and a caller that renews in a loop cannot hold the adapter
       out of the bound state. An adapter whose lease was released, or that does not listen, starts at once. */
    if (proto != NULL &&
        (Adapter->DhclientState.state == S_REBOOTING ||
         Adapter->DhclientState.state == S_SELECTING ||
         Adapter->DhclientState.state == S_REQUESTING) &&
        Adapter->RenewTickSet &&
        (GetTickCount() - Adapter->RenewTick) < DHCP_RPC_RENEW_INTERVAL)
    {
        goto done;
    }
    Adapter->RenewTick = GetTickCount();
    Adapter->RenewTickSet = TRUE;

    if (proto)
        remove_protocol(proto);

    add_protocol(Adapter->DhclientInfo.name,
                 Adapter->DhclientInfo.rfdesc, got_one,
                 &Adapter->DhclientInfo);

    Adapter->DhclientInfo.client->state = S_INIT;
    state_reboot(&Adapter->DhclientInfo);

    if (hAdapterStateChangedEvent != NULL)
        SetEvent(hAdapterStateChangedEvent);

done:
        ;
    }
    _SEH2_FINALLY
    {
        ApiUnlock();
    }
    _SEH2_END;

    return ret;
}

/* Function 2 */
DWORD
__stdcall
Server_AcquireParametersByBroadcast(
    _In_ PDHCP_SERVER_NAME ServerName,
    _In_ LPWSTR AdapterName)
{
    DPRINT1("Server_AcquireParametersByBroadcast(%S) is unimplemented!\n", AdapterName);

    if (!ApiCallerAllowed(NULL, TRUE))
        return ERROR_ACCESS_DENIED;

    return ERROR_SUCCESS;
}

/* Function 3 */
DWORD
__stdcall
Server_ReleaseParameters(
    _In_ PDHCP_SERVER_NAME ServerName,
    _In_ LPWSTR AdapterName)
{
    PDHCP_ADAPTER Adapter;
    struct protocol* proto;
    DWORD ret = ERROR_SUCCESS;

    DPRINT("Server_ReleaseParameters(%S)\n", AdapterName);

    if (!ApiCallerAllowed(NULL, TRUE))
        return ERROR_ACCESS_DENIED;

    /* the lock is let go when the body ends and when it faults, so that a fault of a method cannot leave the service locked */
    ApiLock();
    _SEH2_TRY
    {

    Adapter = AdapterFindName(AdapterName);
    if (Adapter == NULL)
    {
        ret = ERROR_FILE_NOT_FOUND;
        goto done;
    }

    DPRINT("Adapter: %p\n", Adapter);

    /* an adapter with a static address has nothing to release, whatever lease it had before the address was set, and neither
       has an adapter whose lease was released already */
    if (Adapter->DhclientState.state == S_STATIC ||
        Adapter->DhclientInfo.client == NULL || Adapter->DhclientInfo.client->active == NULL)
        goto done;

    state_release(&Adapter->DhclientInfo);

    proto = find_protocol_by_adapter(&Adapter->DhclientInfo);
    if (proto)
        remove_protocol(proto);

    if (hAdapterStateChangedEvent != NULL)
        SetEvent(hAdapterStateChangedEvent);

done:
        ;
    }
    _SEH2_FINALLY
    {
        ApiUnlock();
    }
    _SEH2_END;

    return ret;
}

/* Function 4 */
DWORD
__stdcall
Server_FallbackRefreshParams(
    _In_ PDHCP_SERVER_NAME ServerName,
    _In_ LPWSTR AdapterName)
{
    PDHCP_ADAPTER Adapter;
    HKEY hAdapterKey;
    DWORD ret = ERROR_SUCCESS;

    DPRINT("Server_FallbackRefreshParams(%S)\n", AdapterName);

    if (!ApiCallerAllowed(NULL, TRUE))
        return ERROR_ACCESS_DENIED;

    /* the lock is let go when the body ends and when it faults, so that a fault of a method cannot leave the service locked */
    ApiLock();
    _SEH2_TRY
    {

    Adapter = AdapterFindName(AdapterName);
    if (Adapter == NULL)
    {
        ret = ERROR_FILE_NOT_FOUND;
        goto done;
    }

    DPRINT("Adapter: %p\n", Adapter);

    if (Adapter->AlternateConfiguration)
    {
        free(Adapter->AlternateConfiguration);
        Adapter->AlternateConfiguration = NULL;
    }

    hAdapterKey = FindAdapterKey(Adapter);
    if (hAdapterKey)
    {
        ret = LoadAlternateConfiguration(Adapter, hAdapterKey);
        RegCloseKey(hAdapterKey);
    }

done:
        ;
    }
    _SEH2_FINALLY
    {
        ApiUnlock();
    }
    _SEH2_END;

    return ret;
}


/* Function 5 */
DWORD
__stdcall
Server_StaticRefreshParams(
    _In_ PDHCP_SERVER_NAME ServerName,
    _In_ DWORD AdapterIndex,
    _In_ DWORD Address,
    _In_ DWORD Netmask)
{
    PDHCP_ADAPTER Adapter;
    struct protocol* proto;
    DWORD ret = ERROR_SUCCESS;

    DPRINT("Server_StaticRefreshParams()\n");

    if (!ApiCallerAllowed(NULL, TRUE))
        return ERROR_ACCESS_DENIED;

    /* the lock is let go when the body ends and when it faults, so that a fault of a method cannot leave the service locked */
    ApiLock();
    _SEH2_TRY
    {

    Adapter = AdapterFindIndex(AdapterIndex);
    if (Adapter == NULL)
    {
        ret = ERROR_FILE_NOT_FOUND;
        goto done;
    }

    DPRINT("Adapter: %p\n", Adapter);

    if (Adapter->NteContext)
    {
        DeleteIPAddress(Adapter->NteContext);
        Adapter->NteContext = 0;
    }
    if (Adapter->RouterMib.dwForwardNextHop)
    {
        DeleteIpForwardEntry(&Adapter->RouterMib);
        Adapter->RouterMib.dwForwardNextHop = 0;
    }

    Adapter->DhclientState.state = S_STATIC;
    proto = find_protocol_by_adapter(&Adapter->DhclientInfo);
    if (proto)
        remove_protocol(proto);

    ret = AddIPAddress(Address,
                       Netmask,
                       AdapterIndex,
                       &Adapter->NteContext,
                       &Adapter->NteInstance);
    /* not a lease's address: a lease never confirms it in place (setup_adapter) */
    Adapter->NteMask = 0;

    if (hAdapterStateChangedEvent != NULL)
        SetEvent(hAdapterStateChangedEvent);

done:
        ;
    }
    _SEH2_FINALLY
    {
        ApiUnlock();
    }
    _SEH2_END;

    return ret;
}

/* Function 6 */
DWORD
__stdcall
Server_RemoveDNSRegistrations(
    _In_ PDHCP_SERVER_NAME ServerName)
{
    DPRINT1("Server_RemoveDNSRegistrations()\n");

    if (!ApiCallerAllowed(NULL, TRUE))
        return ERROR_ACCESS_DENIED;

    /* FIXME: Call dnsapi.DnsRemoveRegistrations() */
    return ERROR_SUCCESS;
}

/* Function 7 */
DWORD
__stdcall
Server_RequestParams(
    _In_ PDHCP_SERVER_NAME ServerName,
    _In_ LPWSTR AdapterName,
    _In_ DHCPCAPI_CLASSID *ClassId,
    _In_ DHCPCAPI_PARAMS_ARRAY *SendParams,
    _In_ DHCPCAPI_PARAMS_ARRAY *RecdParams,
    _Inout_ LPDHCPCAPI_RESULT_ARRAY *RecdResults)
{
    PDHCP_ADAPTER Adapter;
    DHCPCAPI_RESULT_ARRAY *Results = NULL;
    DWORD i, dwReturnCount, dwReturnLength;
    ULONGLONG ReturnLength = 0;
    DWORD OptionId, DataSize, Offset, Index;
    PBYTE Data, OptionPtr;
    struct option_data *Options;
    DWORD ret = ERROR_SUCCESS;

    DPRINT("Server_RequestParams(%S %p %p %p %p)\n",
           AdapterName, ClassId, SendParams, RecdParams, RecdResults);

#if 0
    if (SendParams != NULL)
    {
        DPRINT1("SendParams nParams %lu  Params %p\n", SendParams->nParams, SendParams->Params);
        for (i = 0; i < SendParams->nParams; i++)
        {
            DPRINT1("SendParam %lu: Option %lu  Vendor %u\n", i, SendParams->Params[i].OptionId, SendParams->Params[i].IsVendor);
        }
    }

    if (RecdParams != NULL)
    {
        DPRINT1("RecdParams nParams %lu  Params %p\n", RecdParams->nParams, RecdParams->Params);
        for (i = 0; i < RecdParams->nParams; i++)
        {
            DPRINT1("RecdParam %lu: Option %lu  Vendor %u\n", i, RecdParams->Params[i].OptionId, RecdParams->Params[i].IsVendor);
        }
    }
#endif

    /* the caller's block of options: it may be missing, its array may be missing, and every id must name one of the 256
       options of a lease (a vendor id is one byte of the vendor options) */
    if (RecdParams == NULL || RecdResults == NULL)
        return ERROR_INVALID_PARAMETER;

    if (RecdParams->nParams > DHCP_RPC_MAX_PARAMS ||
        (RecdParams->nParams != 0 && RecdParams->Params == NULL))
        return ERROR_INVALID_PARAMETER;

    for (i = 0; i < RecdParams->nParams; i++)
    {
        if (RecdParams->Params[i].OptionId > DHCP_RPC_MAX_OPTION_ID)
            return ERROR_INVALID_PARAMETER;
    }

    /* the lock is let go when the body ends and when it faults, so that a fault of a method cannot leave the service locked */
    ApiLock();
    _SEH2_TRY
    {

    Adapter = AdapterFindName(AdapterName);
    if (Adapter == NULL)
    {
        DPRINT1("Adapter not found\n");
        ret = ERROR_FILE_NOT_FOUND;
        goto done;
    }

    DPRINT("Adapter: %p\n", Adapter);

    if (Adapter->DhclientState.state != S_BOUND)
    {
        DPRINT1("Adapter is not in S_BOUND state!\n");
        ret = ERROR_FILE_NOT_FOUND;
        goto done;
    }

    dwReturnCount = 0;
    dwReturnLength = 0;

    DPRINT("ActiveLease: %p \n", Adapter->DhclientState.active);
    if (Adapter->DhclientState.active)
    {
        Options = Adapter->DhclientState.active->options;
        for (i = 0; i < RecdParams->nParams; i++)
        {
            OptionId = RecdParams->Params[i].OptionId;
            if (RecdParams->Params[i].IsVendor == FALSE)
            {
                DPRINT("Option %u: Length %d \n", OptionId, Options[OptionId].len);
                if (Options[OptionId].len < 0 || Options[OptionId].len > DHCP_RPC_MAX_OPTION_LEN)
                {
                    ret = ERROR_INVALID_DATA;
                    goto done;
                }
                if (Options[OptionId].len != 0 && Options[OptionId].data != NULL)
                {
                    ReturnLength += Options[OptionId].len;
                    dwReturnCount++;
                }
            }
            else
            {
                if (Options[DHO_VENDOR_ENCAPSULATED_OPTIONS].len > 0 &&
                    Options[DHO_VENDOR_ENCAPSULATED_OPTIONS].len <= DHCP_RPC_MAX_OPTION_LEN &&
                    Options[DHO_VENDOR_ENCAPSULATED_OPTIONS].data != NULL)
                {
                    DPRINT("Have vendor options!\n");
                    OptionPtr = GetVendorOption(Options[DHO_VENDOR_ENCAPSULATED_OPTIONS].data,
                                                Options[DHO_VENDOR_ENCAPSULATED_OPTIONS].len,
                                                OptionId);
                    if (OptionPtr)
                    {
                        DPRINT("Vendor option %lu: Length %lu\n", OptionId, (DWORD)*(OptionPtr + 1));
                        ReturnLength += (DWORD)*(OptionPtr + 1);
                        dwReturnCount++;
                    }
                }
            }

            /* summed in 64 bits, so that the sum cannot wrap */
            if (ReturnLength > DHCP_RPC_MAX_REPLY)
            {
                ret = ERROR_INVALID_PARAMETER;
                goto done;
            }
        }

        dwReturnLength = (DWORD)ReturnLength;
        DPRINT("Return count: %lu  Return length: %lu\n", dwReturnCount, dwReturnLength);

        Results = MIDL_user_allocate(sizeof(DHCPCAPI_RESULT_ARRAY));
        if (Results == NULL)
        {
            DPRINT1("Result allocation failed!\n");
            ret = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }

        Results->ResultsCount = dwReturnCount;
        Results->Results = MIDL_user_allocate(dwReturnCount * sizeof(DHCPCAPI_RESULTS));
        if (Results->Results == NULL)
        {
            DPRINT1("Results allocation failed!\n");
            ret = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }

        Results->DataSize = dwReturnLength;
        Results->Data = MIDL_user_allocate(dwReturnLength);
        if (Results->Data == NULL)
        {
            DPRINT1("Data allocation failed!\n");
            ret = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }

        Offset = 0;
        Index = 0;
        for (i = 0; i < RecdParams->nParams; i++)
        {
            OptionId = RecdParams->Params[i].OptionId;

            if (RecdParams->Params[i].IsVendor == FALSE)
            {
                DataSize = Options[OptionId].len;
                Data = Options[OptionId].data;

                DPRINT("Option %u: Length %d \n", OptionId, DataSize);

                if (DataSize != 0 && Data != NULL)
                {
                    Results->Results[Index].OptionId = OptionId;
                    Results->Results[Index].IsVendor = FALSE;
                    Results->Results[Index].DataSize = DataSize;
                    Results->Results[Index].DataOffset = Offset;

                    CopyMemory(&Results->Data[Offset], Data, DataSize);

                    Index++;
                    Offset += DataSize;
                }
            }
            else
            {
                if (Options[DHO_VENDOR_ENCAPSULATED_OPTIONS].len > 0 &&
                    Options[DHO_VENDOR_ENCAPSULATED_OPTIONS].len <= DHCP_RPC_MAX_OPTION_LEN &&
                    Options[DHO_VENDOR_ENCAPSULATED_OPTIONS].data != NULL)
                {
                    DPRINT1("Have vendor options!\n");
                    OptionPtr = GetVendorOption(Options[DHO_VENDOR_ENCAPSULATED_OPTIONS].data,
                                                Options[DHO_VENDOR_ENCAPSULATED_OPTIONS].len,
                                                OptionId);
                    if (OptionPtr)
                    {
                        DataSize = (DWORD)*(OptionPtr + 1);
                        Data = (OptionPtr + 2);

                        DPRINT1("Vendor option %u: Length %d\n", OptionId, DataSize);

                        Results->Results[Index].OptionId = OptionId;
                        Results->Results[Index].IsVendor = TRUE;
                        Results->Results[Index].DataSize = DataSize;
                        Results->Results[Index].DataOffset = Offset;

                        CopyMemory(&Results->Data[Offset], Data, DataSize);

                        Index++;
                        Offset += DataSize;
                    }
                }
            }
        }

        *RecdResults = Results;
        Results = NULL;
    }

done:
    /* a reply that was not given to the caller is not kept */
    if (Results != NULL)
    {
        if (Results->Results)
            MIDL_user_free(Results->Results);
        if (Results->Data)
            MIDL_user_free(Results->Data);
        MIDL_user_free(Results);
    }

    }
    _SEH2_FINALLY
    {
        ApiUnlock();
    }
    _SEH2_END;

    return ret;
}
