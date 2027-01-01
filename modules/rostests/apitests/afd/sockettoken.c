/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     A socket needs no access to its transport device: a caller in an AppContainer or with a restricted
 *              token gets its TCP and UDP sockets
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "precomp.h"

typedef LONG (NTAPI *PFN_CREATELOWBOX)(PHANDLE, HANDLE, ACCESS_MASK, PVOID, PSID, ULONG, PSID_AND_ATTRIBUTES, ULONG,
                                       HANDLE *);

/* An impersonation token of a caller whose sockets must be made: 'A' an AppContainer token without capabilities;
   'R' a restricted copy of this process's token (no privileges; restricting SIDs the user, Everyone and
   RESTRICTED); 'U' a restricted copy whose only restricting SID is the user. NULL if it cannot be made here */
static
HANDLE
CallerToken(
    _In_ char Kind)
{
    static SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY }, World = { SECURITY_WORLD_SID_AUTHORITY };
    static SID_IDENTIFIER_AUTHORITY AppPackage = { { 0, 0, 0, 0, 0, 15 } };
    BYTE UserBuf[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    SID_AND_ATTRIBUTES Restrict[3];
    PSID Everyone = NULL, Restricted = NULL, Package = NULL;
    HANDLE Self = NULL, Primary = NULL, Token = NULL, Impersonation = NULL;
    PFN_CREATELOWBOX pNtCreateLowBoxToken;
    DWORD Length, Count = 0;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &Self))
        return NULL;

    if (Kind == 'A')
    {
        pNtCreateLowBoxToken = (PFN_CREATELOWBOX)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateLowBoxToken");
        if (pNtCreateLowBoxToken &&
            AllocateAndInitializeSid(&AppPackage, 8, 2, 1, 2, 3, 4, 5, 6, 7, &Package) &&
            DuplicateTokenEx(Self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Primary))
        {
            if (pNtCreateLowBoxToken(&Token, Primary, TOKEN_ALL_ACCESS, NULL, Package, 0, NULL, 0, NULL) < 0)
                Token = NULL;
        }
    }
    else if (GetTokenInformation(Self, TokenUser, UserBuf, sizeof(UserBuf), &Length) &&
             AllocateAndInitializeSid(&World, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone) &&
             AllocateAndInitializeSid(&Nt, 1, SECURITY_RESTRICTED_CODE_RID, 0, 0, 0, 0, 0, 0, 0, &Restricted))
    {
        Restrict[Count].Sid = ((TOKEN_USER *)UserBuf)->User.Sid;
        Restrict[Count++].Attributes = 0;
        if (Kind == 'R')
        {
            Restrict[Count].Sid = Everyone;
            Restrict[Count++].Attributes = 0;
            Restrict[Count].Sid = Restricted;
            Restrict[Count++].Attributes = 0;
        }
        if (!CreateRestrictedToken(Self, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, Count, Restrict, &Token))
            Token = NULL;
    }

    if (Token)
    {
        if (!DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Impersonation))
            Impersonation = NULL;
        CloseHandle(Token);
    }
    if (Primary) CloseHandle(Primary);
    if (Package) FreeSid(Package);
    if (Everyone) FreeSid(Everyone);
    if (Restricted) FreeSid(Restricted);
    CloseHandle(Self);
    return Impersonation;
}

/* One socket made by the calling thread while it impersonates Token; the status of the creation */
static
NTSTATUS
CreateAs(
    _In_ HANDLE Token,
    _In_ int Type,
    _In_ int Protocol,
    _In_ PCWSTR Transport)
{
    HANDLE Socket = NULL;
    NTSTATUS Status;

    if (!SetThreadToken(NULL, Token))
        return STATUS_CANNOT_IMPERSONATE;
    Status = AfdCreateSocketOnTransport(&Socket, AF_INET, Type, Protocol, Transport);
    if (NT_SUCCESS(Status))
        NtClose(Socket);
    RevertToSelf();
    return Status;
}

START_TEST(sockettoken)
{
    static const struct
    {
        char Kind;
        const char *Name;
    } Callers[] =
    {
        { 'A', "AppContainer" },
        { 'R', "restricted (user, Everyone, RESTRICTED)" },
        { 'U', "restricted (user only)" },
    };
    HANDLE Token, Socket = NULL;
    NTSTATUS Status;
    ULONG i;

    /* The test's own token, as the control */
    Status = AfdCreateSocketOnTransport(&Socket, AF_INET, SOCK_STREAM, IPPROTO_TCP, L"\\Device\\Tcp");
    ok(Status == STATUS_SUCCESS, "own token: TCP socket gave 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
        NtClose(Socket);

    for (i = 0; i < RTL_NUMBER_OF(Callers); i++)
    {
        Token = CallerToken(Callers[i].Kind);
        if (!Token)
        {
            skip("%s: no such token here (%lu)\n", Callers[i].Name, GetLastError());
            continue;
        }

        Status = CreateAs(Token, SOCK_STREAM, IPPROTO_TCP, L"\\Device\\Tcp");
        ok(Status == STATUS_SUCCESS, "%s: TCP socket gave 0x%lx\n", Callers[i].Name, Status);
        Status = CreateAs(Token, SOCK_DGRAM, IPPROTO_UDP, L"\\Device\\Udp");
        ok(Status == STATUS_SUCCESS, "%s: UDP socket gave 0x%lx\n", Callers[i].Name, Status);

        CloseHandle(Token);
    }
}
