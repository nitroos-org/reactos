/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The pipe of an ncalrpc endpoint made by a sandboxed server (restricted token, Low integrity level):
 *              the server makes the instances for its next clients, and who else may make one
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * An ncalrpc endpoint is a named pipe here (an ALPC port on Windows); the server makes a new instance of it for
 * each client. Making an instance of a pipe that exists by its name needs FILE_CREATE_PIPE_INSTANCE in the pipe's
 * descriptor, and a restricted token gets a right only when its restricting SIDs are granted it as well. On Windows
 * no second process can serve an ncalrpc endpoint: nobody but the server may make an instance of its pipe.
 */

#include <apitest.h>
#include <windows.h>
#include <rpc.h>
#include <lm.h>
#include <sddl.h>
#include <aclapi.h>
#include <stdio.h>

static CHAR g_Exe[MAX_PATH];
static WCHAR UserName[] = L"rpcrsptest";
static WCHAR Password[] = L"Rpc-Sandbox-Test-2026!";

/* A standard user made for the test, logged on (its own logon session); NULL when that cannot be done */
static HANDLE LogonScratchUser(void)
{
    USER_INFO_1 Info = { 0 };
    HANDLE Token = NULL;
    DWORD Err;

    NetUserDel(NULL, UserName);
    Info.usri1_name = UserName;
    Info.usri1_password = Password;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    Err = NetUserAdd(NULL, 1, (LPBYTE)&Info, NULL);
    if (Err != NERR_Success)
    {
        skip("NetUserAdd failed %lu\n", Err);
        return NULL;
    }
    if (!LogonUserW(UserName, L".", Password, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Token) &&
        !LogonUserW(UserName, L".", Password, LOGON32_LOGON_BATCH, LOGON32_PROVIDER_DEFAULT, &Token))
    {
        skip("LogonUser failed %lu\n", GetLastError());
        NetUserDel(NULL, UserName);
        return NULL;
    }
    return Token;
}

/* The logon SID of the token (a copy, LocalFree), NULL when it has none */
static PSID GetLogonSid(HANDLE Token)
{
    PTOKEN_GROUPS Groups;
    DWORD Length = 0, i;
    PSID Sid = NULL;

    GetTokenInformation(Token, TokenGroups, NULL, 0, &Length);
    Groups = LocalAlloc(LPTR, Length);
    if (!Groups)
        return NULL;
    if (GetTokenInformation(Token, TokenGroups, Groups, Length, &Length))
    {
        for (i = 0; i < Groups->GroupCount; i++)
        {
            if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
            {
                DWORD SidLength = GetLengthSid(Groups->Groups[i].Sid);
                Sid = LocalAlloc(LPTR, SidLength);
                if (Sid)
                    CopySid(SidLength, Sid, Groups->Groups[i].Sid);
                break;
            }
        }
    }
    LocalFree(Groups);
    return Sid;
}

static BOOL SetLevel(HANDLE Token, PCWSTR SidText)
{
    TOKEN_MANDATORY_LABEL Label;
    PSID Sid;
    BOOL Ret;

    if (!ConvertStringSidToSidW(SidText, &Sid))
        return FALSE;
    Label.Label.Attributes = SE_GROUP_INTEGRITY;
    Label.Label.Sid = Sid;
    Ret = SetTokenInformation(Token, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(Sid));
    LocalFree(Sid);
    return Ret;
}

/*
 * A sandbox token of this process's: no privileges, the Administrators deny-only, at the level LevelSid; restricting
 * SIDs Everyone, Users, RESTRICTED and, with LogonSid, the logon SID. The user SID is not a restricting SID.
 */
static HANDLE SandboxToken(PSID LogonSid, PCWSTR LevelSid)
{
    static const PCWSTR Names[] = { L"S-1-1-0", L"S-1-5-32-545", L"S-1-5-12" };
    SID_AND_ATTRIBUTES Restrict[4] = { { 0 } }, Disable[1] = { { 0 } };
    HANDLE Me = NULL, New = NULL;
    DWORD Count = 0, i;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Me))
        return NULL;
    for (i = 0; i < _countof(Names); i++)
        ConvertStringSidToSidW(Names[i], &Restrict[Count++].Sid);
    if (LogonSid)
        Restrict[Count++].Sid = LogonSid;
    ConvertStringSidToSidW(L"S-1-5-32-544", &Disable[0].Sid);
    if (!CreateRestrictedToken(Me, DISABLE_MAX_PRIVILEGE, 1, Disable, 0, NULL, Count, Restrict, &New))
        New = NULL;
    if (New && !SetLevel(New, LevelSid))
    {
        CloseHandle(New);
        New = NULL;
    }
    for (i = 0; i < _countof(Names); i++)
        LocalFree(Restrict[i].Sid);
    LocalFree(Disable[0].Sid);
    CloseHandle(Me);
    return New;
}

/* One more instance of the pipe Name, made with Token (a primary token, impersonated); the error, 0 when it was made */
static DWORD CreateInstanceAs(HANDLE Token, PCSTR Name)
{
    HANDLE Pipe;
    DWORD Error;

    if (!ImpersonateLoggedOnUser(Token))
        return GetLastError();
    Pipe = CreateNamedPipeA(Name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE,
                            PIPE_UNLIMITED_INSTANCES, 4096, 4096, 5000, NULL);
    Error = (Pipe == INVALID_HANDLE_VALUE) ? GetLastError() : ERROR_SUCCESS;
    RevertToSelf();
    if (Pipe != INVALID_HANDLE_VALUE)
        CloseHandle(Pipe);
    return Error;
}

/* A client connection to the pipe Name (waits up to Timeout ms for a free instance); the handle or INVALID_HANDLE_VALUE */
static HANDLE Connect(PCSTR Name, DWORD Timeout)
{
    if (!WaitNamedPipeA(Name, Timeout))
        return INVALID_HANDLE_VALUE;
    return CreateFileA(Name, GENERIC_READ | GENERIC_WRITE | READ_CONTROL, 0, NULL, OPEN_EXISTING, 0, NULL);
}

/* The child: an ncalrpc server on the endpoint, until it is ended */
static void Server(PCSTR Endpoint)
{
    RPC_STATUS Status;

    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", 20, (RPC_CSTR)Endpoint, NULL);
    if (Status != RPC_S_OK)
        ExitProcess(Status);
    Status = RpcServerListen(1, 20, TRUE);
    if (Status != RPC_S_OK)
        ExitProcess(Status);
    Sleep(120000);
    ExitProcess(0);
}

/* The descriptor of the pipe, through a client handle (opening the pipe only to read it would take an instance) */
static void TraceDescriptor(HANDLE Client)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    PWSTR Text = NULL;

    if (GetSecurityInfo(Client, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
                        NULL, NULL, NULL, NULL, &Sd) == ERROR_SUCCESS &&
        ConvertSecurityDescriptorToStringSecurityDescriptorW(Sd, SDDL_REVISION_1,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION, &Text, NULL))
    {
        trace("the sandboxed server's pipe: %ls\n", Text);
        LocalFree(Text);
    }
    LocalFree(Sd);
}

START_TEST(RestrictedServerPipe)
{
    static const CHAR Endpoint[] = "rpcrsp-sandbox";
    static const CHAR PipeName[] = "\\\\.\\pipe\\lrpc\\rpcrsp-sandbox";
    static const CHAR OwnEndpoint[] = "rpcrsp-own";
    static const CHAR OwnPipeName[] = "\\\\.\\pipe\\lrpc\\rpcrsp-own";
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    CHAR CommandLine[MAX_PATH + 64];
    HANDLE Me, Token, Other, First = INVALID_HANDLE_VALUE, Second = INVALID_HANDLE_VALUE, Third = INVALID_HANDLE_VALUE;
    PSID LogonSid;
    DWORD Error, i, ExitCode;
    BOOL Running;
    RPC_STATUS Status;
    int argc;
    char **argv;

    GetModuleFileNameA(NULL, g_Exe, sizeof(g_Exe));
    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "server"))
    {
        Server(argv[3]);
        return;
    }

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Me))
    {
        skip("OpenProcessToken failed %lu\n", GetLastError());
        return;
    }
    LogonSid = GetLogonSid(Me);
    CloseHandle(Me);
    if (!LogonSid)
    {
        skip("this logon has no logon SID\n");
        return;
    }

    /* The endpoint of a server that is not sandboxed: a sandboxed process of the same logon may not add instances */
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", 20, (RPC_CSTR)OwnEndpoint, NULL);
    ok(Status == RPC_S_OK, "RpcServerUseProtseqEp: %ld\n", Status);
    Other = SandboxToken(LogonSid, L"S-1-16-4096");
    ok(Other != NULL, "no Low sandbox token: %lu\n", GetLastError());
    if (Status == RPC_S_OK && Other)
    {
        Error = CreateInstanceAs(Other, OwnPipeName);
        ok(Error == ERROR_ACCESS_DENIED, "a sandbox made an instance of the pipe of a server that is not sandboxed: %lu\n", Error);
    }
    if (Other)
        CloseHandle(Other);

    /* The sandboxed server: Low, restricted, its logon SID among the restricting SIDs */
    Token = SandboxToken(LogonSid, L"S-1-16-4096");
    if (!Token)
    {
        skip("no sandbox token: %lu\n", GetLastError());
        LocalFree(LogonSid);
        return;
    }
    sprintf(CommandLine, "\"%s\" RestrictedServerPipe server %s", g_Exe, Endpoint);
    if (!CreateProcessAsUserA(Token, g_Exe, CommandLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Si, &Pi))
    {
        skip("CreateProcessAsUser failed %lu\n", GetLastError());
        CloseHandle(Token);
        LocalFree(LogonSid);
        return;
    }

    /* Its endpoint's pipe */
    for (i = 0; i < 100 && !WaitNamedPipeA(PipeName, 1); i++)
    {
        if (WaitForSingleObject(Pi.hProcess, 100) == WAIT_OBJECT_0)
            break;
    }
    Running = (WaitForSingleObject(Pi.hProcess, 0) == WAIT_TIMEOUT);
    ExitCode = 0;
    if (!Running)
        GetExitCodeProcess(Pi.hProcess, &ExitCode);
    ok(Running, "the sandboxed server ended with %lu\n", ExitCode);

    /* The first client */
    First = Connect(PipeName, 5000);
    ok(First != INVALID_HANDLE_VALUE, "the first client found no instance: %lu\n", GetLastError());
    if (First != INVALID_HANDLE_VALUE)
        TraceDescriptor(First);

    /* Who else may make an instance of the sandboxed server's pipe (it exists: the server holds the first client's) */
    if (Running && First != INVALID_HANDLE_VALUE)
    {
        /* A sandbox of the same logon at the server's level, its logon SID restricting (a peer of the server): no.
           The server makes its instances through a server end of the pipe; by name nobody new gets the right */
        Other = SandboxToken(LogonSid, L"S-1-16-4096");
        if (Other)
        {
            Error = CreateInstanceAs(Other, PipeName);
            ok(Error == ERROR_ACCESS_DENIED, "a sandbox of the server's level and logon made an instance: %lu\n", Error);
            CloseHandle(Other);
        }

        /* A sandbox without the logon SID (Everyone, Users and RESTRICTED only): no */
        Other = SandboxToken(NULL, L"S-1-16-4096");
        if (Other)
        {
            Error = CreateInstanceAs(Other, PipeName);
            ok(Error == ERROR_ACCESS_DENIED, "a sandbox without the logon SID made an instance: %lu\n", Error);
            CloseHandle(Other);
        }

        /* A sandbox of the same logon below the server's level (Untrusted): no */
        Other = SandboxToken(LogonSid, L"S-1-16-0");
        if (Other)
        {
            Error = CreateInstanceAs(Other, PipeName);
            ok(Error == ERROR_ACCESS_DENIED, "an Untrusted sandbox made an instance: %lu\n", Error);
            CloseHandle(Other);
        }

        /* Another user (its own logon): no */
        Other = LogonScratchUser();
        if (Other)
        {
            Error = CreateInstanceAs(Other, PipeName);
            ok(Error == ERROR_ACCESS_DENIED, "another user made an instance: %lu\n", Error);
            CloseHandle(Other);
            NetUserDel(NULL, UserName);
        }
    }

    /* The second and the third client: the server made an instance for each when the one before came */
    Second = Connect(PipeName, 5000);
    ok(Second != INVALID_HANDLE_VALUE, "the second client found no instance: %lu\n", GetLastError());
    Third = Connect(PipeName, 5000);
    ok(Third != INVALID_HANDLE_VALUE, "the third client found no instance: %lu\n", GetLastError());

    if (First != INVALID_HANDLE_VALUE)
        CloseHandle(First);
    if (Second != INVALID_HANDLE_VALUE)
        CloseHandle(Second);
    if (Third != INVALID_HANDLE_VALUE)
        CloseHandle(Third);
    TerminateProcess(Pi.hProcess, 0);
    WaitForSingleObject(Pi.hProcess, 10000);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);
    CloseHandle(Token);
    LocalFree(LogonSid);
}
