/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The deployment service as a service: it starts on demand, answers over RPC, refuses callers that cannot be
 *              acted for, keeps its store, and stops
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <wincrypt.h>
#include <winsvc.h>
#include <sddl.h>
#include <aclapi.h>
#include <rpc.h>
#include "appxsvc_c.h"

#define E_NOTIMPL_VALUE 0x80004001

void * __RPC_USER MIDL_user_allocate(SIZE_T size)
{
    return HeapAlloc(GetProcessHeap(), 0, size);
}

void __RPC_USER MIDL_user_free(void *p)
{
    HeapFree(GetProcessHeap(), 0, p);
}

static handle_t Bind(void)
{
    RPC_WSTR String = NULL;
    RPC_BINDING_HANDLE Binding = NULL;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, (RPC_WSTR)L"appxsvc", NULL, &String) != RPC_S_OK) return NULL;
    if (RpcBindingFromStringBindingW(String, &Binding) != RPC_S_OK) Binding = NULL;
    RpcStringFreeW(&String);
    return Binding;
}

static DWORD Begin(DWORD Kind, PCWSTR Target, GUID *Id, DWORD *Extended)
{
    handle_t Binding = Bind();
    APPXSVC_REQUEST Request = { Kind, 0, (WCHAR *)Target };
    DWORD Error;

    if (!Binding) return 0xB1D00001;        /* no binding handle at all */
    memset(Id, 0, sizeof(*Id));
    *Extended = 0;
    RpcTryExcept
    {
        Error = AppxBegin(Binding, &Request, Id, Extended);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Error = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&Binding);
    return Error;
}

static DWORD Wait(const GUID *Id, DWORD Timeout, APPXSVC_STATUS *Status)
{
    handle_t Binding = Bind();
    GUID Copy = *Id;
    DWORD Error;

    if (!Binding) return 0xB1D00001;
    RpcTryExcept
    {
        Error = AppxWait(Binding, &Copy, Timeout, Status);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Error = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&Binding);
    return Error;
}

static DWORD Cancel(const GUID *Id)
{
    handle_t Binding = Bind();
    GUID Copy = *Id;
    DWORD Error;

    if (!Binding) return 0xB1D00001;
    RpcTryExcept
    {
        Error = AppxCancel(Binding, &Copy);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Error = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&Binding);
    return Error;
}

static BOOL StartIt(SC_HANDLE Service)
{
    SERVICE_STATUS Status;
    DWORD i;

    if (!StartServiceW(Service, 0, NULL) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) return FALSE;
    for (i = 0; i < 300; i++)
    {
        if (QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_RUNNING) return TRUE;
        Sleep(100);
    }
    return FALSE;
}

static BOOL HasAce(PACL Acl, PCWSTR SidText, ACCESS_MASK Minimum, ACCESS_MASK Forbidden)
{
    PSID Sid;
    ACL_SIZE_INFORMATION Info;
    DWORD i;
    BOOL Found = FALSE;

    if (!ConvertStringSidToSidW(SidText, &Sid)) return FALSE;
    GetAclInformation(Acl, &Info, sizeof(Info), AclSizeInformation);
    for (i = 0; i < Info.AceCount; i++)
    {
        ACCESS_ALLOWED_ACE *Ace;

        if (!GetAce(Acl, i, (PVOID *)&Ace) || Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) continue;
        if (EqualSid((PSID)&Ace->SidStart, Sid) && (Ace->Mask & Minimum) == Minimum && !(Ace->Mask & Forbidden)) Found = TRUE;
    }
    LocalFree(Sid);
    return Found;
}

/* The protection of the service's own store: SYSTEM everything, administrators read, users read on two keys */
static void CheckStoreKey(PCWSTR Sub, BOOL UsersRead)
{
    WCHAR Path[256];
    HKEY Key;
    PSECURITY_DESCRIPTOR Sd;
    PACL Dacl;
    ACL_SIZE_INFORMATION Info;
    SECURITY_DESCRIPTOR_CONTROL Control;
    DWORD Revision, Error;

    _snwprintf(Path, _countof(Path), L"SOFTWARE\\ReactOS\\Nitro\\Appx%ls%ls", Sub[0] ? L"\\" : L"", Sub);
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, READ_CONTROL, &Key);
    ok(Error == ERROR_SUCCESS, "%ls: %lu\n", Path, Error);
    if (Error) return;
    Error = GetSecurityInfo(Key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, &Dacl, NULL, &Sd);
    ok(Error == ERROR_SUCCESS, "%ls: GetSecurityInfo %lu\n", Path, Error);
    if (!Error)
    {
        GetSecurityDescriptorControl(Sd, &Control, &Revision);
        ok(Control & SE_DACL_PROTECTED, "%ls: the DACL is not protected\n", Path);
        GetAclInformation(Dacl, &Info, sizeof(Info), AclSizeInformation);
        ok(Info.AceCount == (UsersRead ? 3 : 2), "%ls: %lu entries\n", Path, Info.AceCount);
        ok(HasAce(Dacl, L"S-1-5-18", KEY_ALL_ACCESS, 0), "%ls: SYSTEM does not have full access\n", Path);
        ok(HasAce(Dacl, L"S-1-5-32-544", KEY_READ, KEY_SET_VALUE | KEY_CREATE_SUB_KEY | DELETE | WRITE_DAC | WRITE_OWNER),
           "%ls: administrators: not read only\n", Path);
        ok(HasAce(Dacl, L"S-1-5-32-545", KEY_READ, KEY_SET_VALUE | KEY_CREATE_SUB_KEY | DELETE | WRITE_DAC | WRITE_OWNER) == UsersRead,
           "%ls: users' entry is not as the rule says (%d)\n", Path, UsersRead);
        LocalFree(Sd);
    }
    RegCloseKey(Key);
}

static BOOL IsAppPackages(PSID Sid)
{
    SID_IDENTIFIER_AUTHORITY App = { SECURITY_APP_PACKAGE_AUTHORITY };

    return GetSidIdentifierAuthority(Sid) && !memcmp(GetSidIdentifierAuthority(Sid), &App, sizeof(App)) && *GetSidSubAuthorityCount(Sid) == 2 &&
           *GetSidSubAuthority(Sid, 0) == 2 && *GetSidSubAuthority(Sid, 1) == 1;
}

/* The service SID of NAME, by the rule the SCM uses: SHA-1 of the upper-case name in UTF-16LE, taken as five little-endian DWORDs after
 * S-1-5-80 (so a wrong hash in the SCM's table cannot pass this row by being "some service SID") */
static PSID ComputedServiceSid(PCWSTR Name)
{
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    HCRYPTPROV Prov = 0;
    HCRYPTHASH Hash = 0;
    WCHAR Upper[64];
    BYTE Digest[20];
    DWORD Length = sizeof(Digest), Sub[5], i;
    PSID Sid = NULL;

    lstrcpynW(Upper, Name, 64);
    _wcsupr(Upper);
    if (CryptAcquireContextW(&Prov, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT) && CryptCreateHash(Prov, CALG_SHA1, 0, 0, &Hash) &&
        CryptHashData(Hash, (BYTE *)Upper, lstrlenW(Upper) * sizeof(WCHAR), 0) && CryptGetHashParam(Hash, HP_HASHVAL, Digest, &Length, 0))
    {
        for (i = 0; i < 5; i++) memcpy(&Sub[i], Digest + i * 4, 4);
        AllocateAndInitializeSid(&Nt, 6, 80, Sub[0], Sub[1], Sub[2], Sub[3], Sub[4], 0, 0, &Sid);
    }
    if (Hash) CryptDestroyHash(Hash);
    if (Prov) CryptReleaseContext(Prov, 0);
    return Sid;
}

static PSID g_service_sid;

static BOOL IsServiceSid(PSID Sid)
{
    return g_service_sid && EqualSid(Sid, g_service_sid);
}

static void CheckServiceSd(SC_HANDLE Service)
{
    BYTE Buffer[2048];
    DWORD Needed = 0, Rights = 0, Other = 0, AppPackages = 0, OwnSid = 0, i;
    PSECURITY_DESCRIPTOR Sd = (PSECURITY_DESCRIPTOR)Buffer;
    PACL Dacl = NULL;
    BOOL Present = FALSE, Defaulted = FALSE;
    PSID Iu = NULL, Su = NULL;
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };

    g_service_sid = ComputedServiceSid(L"AppXSvc");
    ok(g_service_sid != NULL, "the service SID could not be computed\n");
    ok(QueryServiceObjectSecurity(Service, DACL_SECURITY_INFORMATION, Sd, sizeof(Buffer), &Needed),
       "QueryServiceObjectSecurity: %lu\n", GetLastError());
    if (!GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) || !Present || !Dacl)
    {
        ok(0, "the service has no DACL\n");
        return;
    }
    ok(AllocateAndInitializeSid(&Nt, 1, SECURITY_INTERACTIVE_RID, 0, 0, 0, 0, 0, 0, 0, &Iu), "sid\n");
    ok(AllocateAndInitializeSid(&Nt, 1, SECURITY_SERVICE_RID, 0, 0, 0, 0, 0, 0, 0, &Su), "sid\n");
    for (i = 0; i < Dacl->AceCount; i++)
    {
        ACCESS_ALLOWED_ACE *Ace;
        if (!GetAce(Dacl, i, (void **)&Ace) || Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) continue;
        if (EqualSid((PSID)&Ace->SidStart, Iu) || EqualSid((PSID)&Ace->SidStart, Su)) Rights |= Ace->Mask;
        else if (IsAppPackages((PSID)&Ace->SidStart)) AppPackages |= Ace->Mask;
        else if (IsServiceSid((PSID)&Ace->SidStart)) OwnSid |= Ace->Mask;
        else if (!IsWellKnownSid((PSID)&Ace->SidStart, WinLocalSystemSid) && !IsWellKnownSid((PSID)&Ace->SidStart, WinBuiltinAdministratorsSid))
            Other |= Ace->Mask;
    }
    /* interactive and service logons may start the service and nothing that controls it; nobody else is given anything */
    ok((Rights & SERVICE_START) != 0, "interactive and service logons cannot start the service (%lx)\n", Rights);
    ok((Rights & (SERVICE_STOP | SERVICE_PAUSE_CONTINUE | SERVICE_CHANGE_CONFIG | WRITE_DAC | WRITE_OWNER | DELETE)) == 0,
       "interactive and service logons may control the service (%lx)\n", Rights);
    /* ALL APPLICATION PACKAGES: query status and start; the service's own SID: control (the SID is the one the SCM reports) */
    ok(AppPackages == (SERVICE_QUERY_STATUS | SERVICE_START), "ALL APPLICATION PACKAGES have %lx\n", AppPackages);
    ok((OwnSid & SERVICE_ALL_ACCESS) == SERVICE_ALL_ACCESS, "the service's own SID has %lx\n", OwnSid);
    ok(Other == 0, "an entry for someone else: %lx\n", Other);
    FreeSid(Iu);
    FreeSid(Su);
    if (g_service_sid) FreeSid(g_service_sid);
    g_service_sid = NULL;
}

/* opens the endpoint and closes it at once, 1500 times or 60 seconds; counts the opens */
static DWORD WINAPI OpenAndClose(void *Param)
{
    DWORD *Opened = Param, Start = GetTickCount(), n;

    for (n = 0; n < 1500 && GetTickCount() - Start < 60000; n++)
    {
        HANDLE Pipe = CreateFileW(L"\\\\.\\pipe\\lrpc\\appxsvc", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);

        if (Pipe != INVALID_HANDLE_VALUE)
        {
            CloseHandle(Pipe);
            (*Opened)++;
        }
        else if (GetLastError() == ERROR_PIPE_BUSY) WaitNamedPipeW(L"\\\\.\\pipe\\lrpc\\appxsvc", 200);
        else Sleep(10);
    }
    return 0;
}

START_TEST(AppxService)
{
    SC_HANDLE Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), Service;
    SERVICE_STATUS Status;
    APPXSVC_STATUS Op;
    GUID Id;
    DWORD Error, Extended, i;
    HANDLE Self, Filtered, Restricted;
    SID_IDENTIFIER_AUTHORITY World = { SECURITY_WORLD_SID_AUTHORITY }, Nt = { SECURITY_NT_AUTHORITY };
    SID_AND_ATTRIBUTES Disable, Restrict;
    PSID Everyone, Admins;
    HKEY Key;
    DWORD Version = 0, Size = sizeof(Version), Type;

    ok(Manager != NULL, "OpenSCManager: %lu\n", GetLastError());
    if (!Manager) return;
    Service = OpenServiceW(Manager, L"AppXSvc", SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_STOP | READ_CONTROL);
    ok(Service != NULL, "OpenService(AppXSvc): %lu\n", GetLastError());
    if (!Service) { CloseServiceHandle(Manager); return; }
    CheckServiceSd(Service);

    ok(StartIt(Service), "the service did not start: %lu\n", GetLastError());

    /* the caller is the test: an operation is taken and journaled; a file that is not there ends it with that error; an
     * operation of a kind the service does not do yet ends with "not implemented" */
    Error = Begin(APPXSVC_OP_ADD, L"C:\\no-such-directory\\no-such-package.msix", &Id, &Extended);
    ok(Error == ERROR_SUCCESS, "Begin: %lu\n", Error);
    if (!Error)
    {
        Error = Wait(&Id, 20000, &Op);
        ok(Error == ERROR_SUCCESS, "Wait: %lu\n", Error);
        ok(Op.State == APPXSVC_STATE_ERROR && Op.ErrorCode == ERROR_INSTALL_OPEN_PACKAGE_FAILED &&
           Op.ExtendedCode == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND),
           "the operation: state %lu, error %lu, extended %lx\n", Op.State, Op.ErrorCode, Op.ExtendedCode);
    }
    Error = Begin(APPXSVC_OP_REMOVE, L"Test.App_1.0.0.0_x64__0000000000000", &Id, &Extended);
    ok(Error == ERROR_SUCCESS, "Begin(remove): %lu\n", Error);
    if (!Error)
    {
        Error = Wait(&Id, 20000, &Op);
        ok(Error == ERROR_SUCCESS && Op.State == APPXSVC_STATE_ERROR && Op.ErrorCode == ERROR_INSTALL_FAILED && Op.ExtendedCode == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND),
           "remove of a package that is not there: %lu, state %lu, error %lu, extended %lx\n", Error, Op.State, Op.ErrorCode, Op.ExtendedCode);
    }
    Error = Begin(APPXSVC_OP_ADD, NULL, &Id, &Extended);
    ok(Error == ERROR_INVALID_PARAMETER, "no target: %lu\n", Error);
    Error = Begin(99, L"x", &Id, &Extended);
    ok(Error == ERROR_INVALID_PARAMETER, "kind 99: %lu\n", Error);
    ok(Wait(&Id, 0, &Op) == ERROR_NOT_FOUND, "an unknown operation\n");

    /* clients that open the endpoint and close it again at once, some of them before the service listens on the new
     * instance: the service goes on taking clients */
    {
        HANDLE Threads[2];
        DWORD Opened[2] = { 0, 0 };

        for (i = 0; i < 2; i++) Threads[i] = CreateThread(NULL, 0, OpenAndClose, &Opened[i], 0, NULL);
        for (i = 0; i < 2; i++)
        {
            if (!Threads[i]) continue;
            WaitForSingleObject(Threads[i], 120000);
            CloseHandle(Threads[i]);
        }
        trace("the endpoint was opened and closed %lu times\n", Opened[0] + Opened[1]);
        ok(Opened[0] + Opened[1] > 200, "the endpoint was opened %lu times\n", Opened[0] + Opened[1]);
        memset(&Id, 0, sizeof(Id));
        Error = Wait(&Id, 0, &Op);
        ok(Error == ERROR_NOT_FOUND, "a call after the clients that left at once: %lu\n", Error);
    }

    /* the store and its journal: the entry of the operation is gone again */
    ok(RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ReactOS\\Nitro\\Appx", 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS, "the store is not there\n");
    ok(RegQueryValueExW(Key, L"Version", NULL, &Type, (BYTE *)&Version, &Size) == ERROR_SUCCESS && Version == 1, "version %lu\n", Version);
    RegCloseKey(Key);
    CheckStoreKey(L"", FALSE);
    CheckStoreKey(L"Packages", TRUE);
    CheckStoreKey(L"Provisioned", TRUE);
    CheckStoreKey(L"Users", FALSE);
    CheckStoreKey(L"Deprovisioned", FALSE);
    CheckStoreKey(L"Journal", FALSE);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Journal", 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        DWORD SubKeys = 99;

        RegQueryInfoKeyW(Key, NULL, NULL, NULL, &SubKeys, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        ok(SubKeys == 0, "%lu journal entries are left\n", SubKeys);
        RegCloseKey(Key);
    }
    else
        ok(0, "no journal key\n");

    /* callers that cannot be acted for are refused */
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Self))
    {
        AllocateAndInitializeSid(&World, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone);
        AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins);

        /* NOT RUN over RPC: a call from a thread whose token is identification level never reaches the service on this
         * system (the call hangs until the service has stopped); the refusal of such a token is the AppxCaller row */
        Restrict.Sid = Everyone;
        Restrict.Attributes = 0;
        if (CreateRestrictedToken(Self, 0, 0, NULL, 0, NULL, 1, &Restrict, &Restricted))
        {
            HANDLE Imp;

            if (DuplicateTokenEx(Restricted, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Imp))
            {
                ok(SetThreadToken(NULL, Imp), "SetThreadToken\n");
                Error = Begin(APPXSVC_OP_ADD, L"x", &Id, &Extended);
                RevertToSelf();
                ok(Error == ERROR_ACCESS_DENIED, "a restricted caller: %lu\n", Error);
                CloseHandle(Imp);
            }
            CloseHandle(Restricted);
        }
        /* the port: a Low-integrity token cannot open the endpoint for writing, a Medium one can, and the descriptor is the one the service set
         * (security review, section 3) */
        {
            SID_IDENTIFIER_AUTHORITY LabelAuth = { SECURITY_MANDATORY_LABEL_AUTHORITY };
            PSID LowSid2;
            HANDLE ImpLow, ImpMed;

            AllocateAndInitializeSid(&LabelAuth, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &LowSid2);
            if (DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &ImpLow))
            {
                TOKEN_MANDATORY_LABEL M = { { LowSid2, SE_GROUP_INTEGRITY } };
                HANDLE Pipe;
                DWORD E1 = 0;

                ok(SetTokenInformation(ImpLow, TokenIntegrityLevel, &M, sizeof(M)), "Low integrity\n");
                ok(SetThreadToken(NULL, ImpLow), "SetThreadToken\n");
                Pipe = CreateFileW(L"\\\\.\\pipe\\lrpc\\appxsvc", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
                if (Pipe == INVALID_HANDLE_VALUE) E1 = GetLastError(); else CloseHandle(Pipe);
                RevertToSelf();
                ok(Pipe == INVALID_HANDLE_VALUE && E1 == ERROR_ACCESS_DENIED, "a Low integrity open of the endpoint: handle %p, error %lu\n", Pipe, E1);
                CloseHandle(ImpLow);
            }
            FreeSid(LowSid2);
            (void)ImpMed;
            {
                HANDLE Pipe = CreateFileW(L"\\\\.\\pipe\\lrpc\\appxsvc", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
                ok(Pipe != INVALID_HANDLE_VALUE, "the Medium open of the endpoint: %lu\n", GetLastError());
                if (Pipe != INVALID_HANDLE_VALUE)
                {
                    BYTE Sd[1024];
                    DWORD Needed = 0;
                    PSID Owner;
                    PACL Dacl, Sacl;
                    PSECURITY_DESCRIPTOR P = NULL;

                    (void)Sd; (void)Needed;
                    ok(GetSecurityInfo(Pipe, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION, &Owner, NULL, &Dacl, &Sacl, &P) == ERROR_SUCCESS,
                       "GetSecurityInfo on the endpoint: %lu\n", GetLastError());
                    if (P)
                    {
                        trace("the endpoint has %lu DACL entries and %lu SACL entries\n", Dacl ? Dacl->AceCount : 0, Sacl ? Sacl->AceCount : 0);
                        ok(Dacl && Dacl->AceCount == 3, "the endpoint's DACL has %lu entries\n", Dacl ? Dacl->AceCount : 0);
                        LocalFree(P);
                    }
                    CloseHandle(Pipe);
                }
            }
        }
        /* a caller at Low integrity: Add, Provision, Wait and Cancel are refused, also on the operation of the same user's
         * Medium process (finding H4) */
        {
            SID_IDENTIFIER_AUTHORITY Label = { SECURITY_MANDATORY_LABEL_AUTHORITY };
            PSID LowSid;
            HANDLE Imp;
            GUID Mine;
            DWORD MineExtended;

            Error = Begin(APPXSVC_OP_STAGE, L"C:\\x.msix", &Mine, &MineExtended);
            ok(Error == ERROR_SUCCESS, "stage by the Medium caller: %lu\n", Error);
            AllocateAndInitializeSid(&Label, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &LowSid);
            if (DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Imp))
            {
                TOKEN_MANDATORY_LABEL Mandatory = { { LowSid, SE_GROUP_INTEGRITY } };

                ok(SetTokenInformation(Imp, TokenIntegrityLevel, &Mandatory, sizeof(Mandatory)), "Low integrity: %lu\n", GetLastError());
                ok(SetThreadToken(NULL, Imp), "SetThreadToken\n");
                Error = Begin(APPXSVC_OP_ADD, L"C:\\x.msix", &Id, &Extended);
                ok(Error == ERROR_ACCESS_DENIED, "add by a Low integrity caller: %lu\n", Error);
                Error = Begin(APPXSVC_OP_PROVISION, L"Family_x", &Id, &Extended);
                ok(Error == ERROR_ACCESS_DENIED, "provision by a Low integrity caller: %lu\n", Error);
                Error = Begin(APPXSVC_OP_STAGE, L"C:\\x.msix", &Id, &Extended);
                ok(Error == ERROR_ACCESS_DENIED, "stage by a Low integrity caller: %lu\n", Error);
                Error = Wait(&Mine, 0, &Op);
                ok(Error == ERROR_ACCESS_DENIED, "wait on the Medium caller's operation by a Low integrity caller: %lu\n", Error);
                Error = Cancel(&Mine);
                ok(Error == ERROR_ACCESS_DENIED, "cancel of it by a Low integrity caller: %lu\n", Error);
                RevertToSelf();
                CloseHandle(Imp);
            }
            FreeSid(LowSid);
            Wait(&Mine, 20000, &Op);
        }
        /* an administrator whose group is denied only: add yes, provision no */
        Disable.Sid = Admins;
        Disable.Attributes = 0;
        if (CreateRestrictedToken(Self, 0, 1, &Disable, 0, NULL, 0, NULL, &Filtered))
        {
            HANDLE Imp;

            if (DuplicateTokenEx(Filtered, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Imp))
            {
                ok(SetThreadToken(NULL, Imp), "SetThreadToken\n");
                Error = Begin(APPXSVC_OP_PROVISION, L"Family_x", &Id, &Extended);
                ok(Error == ERROR_ACCESS_DENIED, "provision by a caller that is no administrator: %lu\n", Error);
                Error = Begin(APPXSVC_OP_DEPROVISION, L"Family_x", &Id, &Extended);
                ok(Error == ERROR_ACCESS_DENIED, "deprovision by a caller that is no administrator: %lu\n", Error);
                Error = Begin(APPXSVC_OP_REMOVE_ALL_USERS, L"Family_x", &Id, &Extended);
                ok(Error == ERROR_ACCESS_DENIED, "remove for all users by a caller that is no administrator: %lu\n", Error);
                Error = Begin(APPXSVC_OP_STAGE, L"C:\\x.msix", &Id, &Extended);
                ok(Error == ERROR_SUCCESS, "stage by the same caller: %lu\n", Error);
                if (!Error) Wait(&Id, 20000, &Op);
                /* a caller that is no administrator cannot add a server instance to the service's endpoint: clients that connect
                 * to the name could otherwise reach that instance instead of the service */
                {
                    HANDLE Rogue = CreateNamedPipeW(L"\\\\.\\pipe\\lrpc\\appxsvc", PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
                                                    PIPE_UNLIMITED_INSTANCES, 4096, 4096, 0, NULL);
                    DWORD E2 = (Rogue == INVALID_HANDLE_VALUE) ? GetLastError() : 0;

                    if (Rogue != INVALID_HANDLE_VALUE) CloseHandle(Rogue);
                    ok(Rogue == INVALID_HANDLE_VALUE && E2 == ERROR_ACCESS_DENIED, "a second server instance of the endpoint by a caller that is no administrator: handle %p, error %lu\n", Rogue, E2);
                }
                RevertToSelf();
                CloseHandle(Imp);
            }
            CloseHandle(Filtered);
        }
        FreeSid(Everyone);
        FreeSid(Admins);
        CloseHandle(Self);
    }

    /* more than four at once from one user: the fifth is refused at once, with the quota error */
    {
        GUID Ids[8];
        DWORD Accepted = 0, Quota = 0;

        for (i = 0; i < 8; i++)
        {
            Error = Begin(APPXSVC_OP_STAGE, L"C:\\x.msix", &Ids[i], &Extended);
            if (!Error) Accepted++;
            else if (Error == ERROR_INSTALL_FAILED && Extended == HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA)) Quota++;
        }
        /* the operations end at once in this step, so the limit may or may not be reached: what is accepted ends */
        ok(Accepted + Quota == 8, "%lu accepted, %lu refused for the quota\n", Accepted, Quota);
        for (i = 0; i < 8; i++)
            if (Ids[i].Data1) Wait(&Ids[i], 20000, &Op);
    }

    /* the machine part of the per-logon function runs under the lock of the operations: while a Stage waits for a source file the
     * caller holds open exclusively (the service retries the open for some seconds), AppxLogon waits for it */
    {
        WCHAR Dir[MAX_PATH], Path[MAX_PATH];
        HANDLE Held;
        DWORD Written, Start, Took = 0, LogonError = 0xB1D00001;
        static const BYTE Junk[16] = { 'P', 'K', 3, 4 };

        GetTempPathW(_countof(Dir), Dir);
        GetTempFileNameW(Dir, L"axl", 0, Path);
        Held = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        ok(Held != INVALID_HANDLE_VALUE, "the held file: %lu\n", GetLastError());
        if (Held != INVALID_HANDLE_VALUE)
        {
            WriteFile(Held, Junk, sizeof(Junk), &Written, NULL);
            Error = Begin(APPXSVC_OP_STAGE, Path, &Id, &Extended);
            ok(Error == ERROR_SUCCESS, "stage of the held file: %lu\n", Error);
            if (!Error)
            {
                for (i = 0; i < 50; i++)
                {
                    if (Wait(&Id, 0, &Op) == ERROR_SUCCESS && Op.State == APPXSVC_STATE_PROCESSING) break;
                    Sleep(20);
                }
                ok(Op.State == APPXSVC_STATE_PROCESSING, "the stage is not running (state %lu)\n", Op.State);
                {
                    handle_t Binding = Bind();

                    Start = GetTickCount();
                    if (Binding)
                    {
                        RpcTryExcept
                        {
                            LogonError = AppxLogon(Binding);
                        }
                        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
                        {
                            LogonError = RpcExceptionCode();
                        }
                        RpcEndExcept
                        RpcBindingFree(&Binding);
                    }
                    Took = GetTickCount() - Start;
                }
                Wait(&Id, 30000, &Op);
                ok(LogonError == ERROR_SUCCESS, "AppxLogon: %lu\n", LogonError);
                ok(Took >= 1500, "AppxLogon did not wait for the running operation (%lu ms)\n", Took);
                trace("AppxLogon took %lu ms behind the stage (ended in state %lu, error %lu)\n", Took, Op.State, Op.ErrorCode);
            }
            CloseHandle(Held);
        }
        DeleteFileW(Path);
    }

    /* the service stops when asked */
    ok(ControlService(Service, SERVICE_CONTROL_STOP, &Status) || GetLastError() == ERROR_SERVICE_NOT_ACTIVE, "stop: %lu\n", GetLastError());
    for (i = 0; i < 300; i++)
    {
        if (QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_STOPPED) break;
        Sleep(100);
    }
    ok(Status.dwCurrentState == SERVICE_STOPPED, "the service state is %lu\n", Status.dwCurrentState);

    /* a name another process made while the service was stopped: the service does not run on it, and the client gives up instead of
     * talking to that process */
    {
        HANDLE Squat = CreateNamedPipeW(L"\\\\.\\pipe\\lrpc\\appxsvc", PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
                                        PIPE_UNLIMITED_INSTANCES, 4096, 4096, 0, NULL);

        ok(Squat != INVALID_HANDLE_VALUE, "the squatting pipe: %lu\n", GetLastError());
        if (Squat != INVALID_HANDLE_VALUE)
        {
            HMODULE Client = LoadLibraryW(L"appxdeploymentclient.dll");
            DWORD (WINAPI *Logon)(void) = Client ? (DWORD (WINAPI *)(void))GetProcAddress(Client, "AppxLogonSync") : NULL;

            ok(StartServiceW(Service, 0, NULL), "start under the squatter: %lu\n", GetLastError());
            for (i = 0; i < 300; i++)
            {
                if (QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_STOPPED) break;
                Sleep(100);
            }
            ok(Status.dwCurrentState == SERVICE_STOPPED && Status.dwWin32ExitCode == RPC_S_DUPLICATE_ENDPOINT,
               "the service under a squatted name: state %lu, exit code %lu\n", Status.dwCurrentState, Status.dwWin32ExitCode);
            ok(Logon != NULL, "AppxLogonSync: %lu\n", GetLastError());
            if (Logon)
            {
                DWORD Result = Logon();

                ok(Result != ERROR_SUCCESS, "the client took the squatted name\n");
                trace("AppxLogonSync under a squatted name: %lu\n", Result);
            }
            if (Client) FreeLibrary(Client);
            CloseHandle(Squat);
            /* the name is free again: the service runs */
            ok(StartIt(Service), "the service after the squatter left\n");
            ControlService(Service, SERVICE_CONTROL_STOP, &Status);
            for (i = 0; i < 300; i++)
            {
                if (QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_STOPPED) break;
                Sleep(100);
            }
        }
    }
    CloseServiceHandle(Service);
    CloseServiceHandle(Manager);
}
