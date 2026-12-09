/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     An ncalrpc client in an AppContainer: refused at once by an endpoint whose descriptor has no entry for
 *              its package, served by one that grants ALL APPLICATION PACKAGES or its own package
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The server is this process (not in an AppContainer), with three ncalrpc endpoints: one with the default descriptor,
 * one whose descriptor grants ALL APPLICATION PACKAGES (S-1-15-2-1) the client rights and one that grants them to a
 * single package. The client is a copy of this program started with a lowbox (AppContainer) token; it binds to one
 * endpoint and makes one call. The AppContainer pass of the access check grants a lowbox token only what an entry for
 * its package or ALL APPLICATION PACKAGES grants it, so the client may not connect to the endpoint with the default
 * descriptor nor to the endpoint of another package: the call must fail at once and the server must not see it. A
 * client that waited there for the server instead never returned (nothing changes while it waits).
 */

#include <apitest.h>
#include <windows.h>
#include <rpc.h>
#include <sddl.h>
#include <stdio.h>

#include "appcontainer_client_c.h"

RPC_STATUS ac_server_add_endpoint(const char *endpoint, PSECURITY_DESCRIPTOR sd);
RPC_STATUS ac_server_start(void);
void ac_server_stop(void);
extern LONG g_ac_srv_calls;

typedef LONG (NTAPI *PFN_NtCreateLowBoxToken)(PHANDLE, HANDLE, ACCESS_MASK, PVOID, PSID, ULONG, PVOID, ULONG, HANDLE *);

#define CHILD_REFUSED_LIMIT 10000   /* ms: "at once", process start included */
#define CHILD_WAIT          30000   /* ms: a client that is still waiting then is blocked */
#define CHILD_BLOCKED       0xffffffff

/* The client rights of the default descriptor (FILE_READ_DATA, FILE_WRITE_DATA, the EA and attribute rights,
   SYNCHRONIZE, READ_CONTROL), a Low label so that an AppContainer (Low) may write */
#define SD_ALL_PACKAGES "D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)(A;;0x12019b;;;WD)(A;;0x12019b;;;AC)S:(ML;;NW;;;LW)"
#define SD_ONE_PACKAGE  "D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)(A;;0x12019b;;;WD)(A;;0x12019b;;;%s)S:(ML;;NW;;;LW)"

static const char EpDefault[] = "rpcacc-default";
static const char EpAllPackages[] = "rpcacc-allpkg";
static const char EpOnePackage[] = "rpcacc-onepkg";

/* The child: one call on the endpoint; the exit code is 0 for a call that returned the right sum, else the RPC
   status (or exception code) the call failed with */
static void Child(const char *Endpoint)
{
    char StringBinding[128];
    handle_t Binding = NULL;
    RPC_STATUS Status;
    DWORD Code = 0;

    sprintf(StringBinding, "ncalrpc:[%s]", Endpoint);
    Status = RpcBindingFromStringBindingA((RPC_CSTR)StringBinding, &Binding);
    if (Status != RPC_S_OK)
        ExitProcess(0x10000 | Status);
    RpcTryExcept
    {
        Code = (ac_add(Binding, 2, 3) == 5) ? 0 : 0xbad;
    }
    RpcExcept(1)
    {
        Code = RpcExceptionCode();
        if (Code == 0)
            Code = 0xbad;
    }
    RpcEndExcept
    RpcBindingFree(&Binding);
    ExitProcess(Code);
}

/* The child, second form: open the endpoint's pipe as the client transport does; the exit code is the error */
static void ChildPipe(const char *Endpoint)
{
    char Name[128];
    HANDLE Pipe;

    sprintf(Name, "\\\\.\\pipe\\lrpc\\%s", Endpoint);
    Pipe = CreateFileA(Name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (Pipe == INVALID_HANDLE_VALUE)
        ExitProcess(GetLastError());
    CloseHandle(Pipe);
    ExitProcess(0);
}

/* A primary lowbox token of this process's for the package Package; NULL when it cannot be made */
static HANDLE LowboxToken(PSID Package)
{
    PFN_NtCreateLowBoxToken pCreate =
        (PFN_NtCreateLowBoxToken)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateLowBoxToken");
    HANDLE Me = NULL, Plain = NULL, Lowbox = NULL, Primary = NULL;
    LONG Status;

    if (!pCreate)
        return NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Me) &&
        DuplicateTokenEx(Me, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Plain))
    {
        Status = pCreate(&Lowbox, Plain, TOKEN_ALL_ACCESS, NULL, Package, 0, NULL, 0, NULL);
        if (Status >= 0)
        {
            if (!DuplicateTokenEx(Lowbox, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Primary))
                Primary = NULL;
            CloseHandle(Lowbox);
        }
        else
        {
            trace("NtCreateLowBoxToken: 0x%lx\n", Status);
        }
    }
    if (Plain)
        CloseHandle(Plain);
    if (Me)
        CloseHandle(Me);
    return Primary;
}

/* Runs "Exe AppContainerClient Mode Endpoint" with Token; its exit code (CHILD_BLOCKED when it had not ended after
   CHILD_WAIT ms: it is ended) and in *Elapsed the time it ran */
static DWORD RunChild(HANDLE Token, const char *Exe, const char *Mode, const char *Endpoint, DWORD *Elapsed)
{
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    char CommandLine[MAX_PATH + 128];
    DWORD Code = CHILD_BLOCKED, Start;

    *Elapsed = 0;
    sprintf(CommandLine, "\"%s\" AppContainerClient %s %s", Exe, Mode, Endpoint);
    if (!CreateProcessAsUserA(Token, Exe, CommandLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Si, &Pi))
    {
        ok(0, "CreateProcessAsUser (%s %s): %lu\n", Mode, Endpoint, GetLastError());
        return 0xdead;
    }
    Start = GetTickCount();
    if (WaitForSingleObject(Pi.hProcess, CHILD_WAIT) == WAIT_OBJECT_0)
    {
        GetExitCodeProcess(Pi.hProcess, &Code);
    }
    else
    {
        FILETIME Creation, Exit, Kernel, User;

        /* Whether it waited or ran (a loop of refused opens) */
        if (GetProcessTimes(Pi.hProcess, &Creation, &Exit, &Kernel, &User))
            trace("%s %s: still running, %lu ms in the kernel, %lu ms in user mode\n", Mode, Endpoint,
                  Kernel.dwLowDateTime / 10000, User.dwLowDateTime / 10000);
        TerminateProcess(Pi.hProcess, 1);
    }
    *Elapsed = GetTickCount() - Start;
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);
    return Code;
}

static PSECURITY_DESCRIPTOR MakeSd(const char *Text)
{
    PSECURITY_DESCRIPTOR Sd = NULL;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(Text, SDDL_REVISION_1, &Sd, NULL))
    {
        ok(0, "descriptor %s: %lu\n", Text, GetLastError());
        return NULL;
    }
    return Sd;
}

/* A refused call: RPC_S_ACCESS_DENIED, or the NT status of the refused connection */
static BOOL IsRefused(DWORD Code)
{
    return (Code == RPC_S_ACCESS_DENIED) || (Code == 0xc0000022);
}

static void TestRefused(HANDLE Token, const char *Exe, const char *Endpoint, const char *What)
{
    DWORD Code, Elapsed;
    LONG Calls = g_ac_srv_calls;

    Code = RunChild(Token, Exe, "child", Endpoint, &Elapsed);
    ok(Code != CHILD_BLOCKED, "%s: the client in the AppContainer is still waiting after %lu ms\n", What, Elapsed);
    ok(IsRefused(Code), "%s: the call ended with 0x%lx, expected access denied\n", What, Code);
    ok(Elapsed < CHILD_REFUSED_LIMIT, "%s: refused after %lu ms, expected at once\n", What, Elapsed);
    ok(g_ac_srv_calls == Calls, "%s: the server ran %ld calls of the refused client\n", What, g_ac_srv_calls - Calls);
    trace("%s: 0x%lx after %lu ms\n", What, Code, Elapsed);

    /* Here the endpoint is a pipe: its own open is refused at once (nothing to wait for) */
    if (is_reactos())
    {
        Code = RunChild(Token, Exe, "pipe", Endpoint, &Elapsed);
        ok(Code == ERROR_ACCESS_DENIED, "%s: the pipe open ended with %lu, expected ERROR_ACCESS_DENIED\n", What, Code);
    }
}

static void TestServed(HANDLE Token, const char *Exe, const char *Endpoint, const char *What)
{
    DWORD Code, Elapsed;
    LONG Calls = g_ac_srv_calls;

    Code = RunChild(Token, Exe, "child", Endpoint, &Elapsed);
    ok(Code == 0, "%s: the call of the client in the AppContainer ended with 0x%lx after %lu ms\n", What, Code, Elapsed);
    ok(g_ac_srv_calls == Calls + 1, "%s: the server ran %ld calls, expected 1\n", What, g_ac_srv_calls - Calls);
}

/* An own call on Endpoint from this process (not in an AppContainer): the endpoint serves */
static void TestOwnCall(const char *Endpoint)
{
    char StringBinding[128];
    handle_t Binding = NULL;
    DWORD Code = 0;

    sprintf(StringBinding, "ncalrpc:[%s]", Endpoint);
    if (RpcBindingFromStringBindingA((RPC_CSTR)StringBinding, &Binding) != RPC_S_OK)
    {
        ok(0, "RpcBindingFromStringBinding %s failed\n", Endpoint);
        return;
    }
    RpcTryExcept
    {
        Code = (ac_add(Binding, 2, 3) == 5) ? 0 : 0xbad;
    }
    RpcExcept(1)
    {
        Code = RpcExceptionCode();
    }
    RpcEndExcept
    RpcBindingFree(&Binding);
    ok(Code == 0, "a call of this process on %s: 0x%lx\n", Endpoint, Code);
}

START_TEST(AppContainerClient)
{
    char Exe[MAX_PATH], Dir[MAX_PATH], Copy[MAX_PATH], Text[512], PackageAnsi[128];
    PSID PackageA = NULL, PackageB = NULL;
    PWSTR PackageText = NULL;
    PSECURITY_DESCRIPTOR SdAll = NULL, SdOne = NULL, SdDir = NULL;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa) };
    HANDLE TokenA = NULL, TokenB = NULL;
    RPC_STATUS Status;
    int argc;
    char **argv;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 4 && !strcmp(argv[2], "child"))
        Child(argv[3]);
    if (argc >= 4 && !strcmp(argv[2], "pipe"))
        ChildPipe(argv[3]);

    if (!ConvertStringSidToSidA("S-1-15-2-1103-2204-3305-4406-5507-6608-7709", &PackageA) ||
        !ConvertStringSidToSidA("S-1-15-2-1104-2205-3306-4407-5508-6609-7710", &PackageB) ||
        !ConvertSidToStringSidW(PackageA, &PackageText))
    {
        skip("no package SIDs: %lu\n", GetLastError());
        return;
    }
    TokenA = LowboxToken(PackageA);
    TokenB = LowboxToken(PackageB);
    if (!TokenA || !TokenB)
    {
        skip("no lowbox tokens\n");
        goto Cleanup;
    }

    /* The client program, where a process in an AppContainer may read and run it */
    GetModuleFileNameA(NULL, Exe, sizeof(Exe));
    GetEnvironmentVariableA("SystemDrive", Dir, sizeof(Dir));
    strcat(Dir, "\\rpcrt4_apitest_acc");
    sprintf(Copy, "%s\\rpcrt4_apitest.exe", Dir);
    SdDir = MakeSd("D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;OW)(A;OICI;GRGX;;;WD)(A;OICI;GRGX;;;AC)");
    Sa.lpSecurityDescriptor = SdDir;
    DeleteFileA(Copy);
    RemoveDirectoryA(Dir);
    if (!SdDir || !CreateDirectoryA(Dir, &Sa) || !CopyFileA(Exe, Copy, FALSE))
    {
        skip("no copy of the program for the AppContainer: %lu\n", GetLastError());
        goto Cleanup;
    }

    /* The server and its endpoints */
    SdAll = MakeSd(SD_ALL_PACKAGES);
    WideCharToMultiByte(CP_ACP, 0, PackageText, -1, PackageAnsi, sizeof(PackageAnsi), NULL, NULL);
    sprintf(Text, SD_ONE_PACKAGE, PackageAnsi);
    SdOne = MakeSd(Text);
    if (!SdAll || !SdOne)
        goto Cleanup;
    Status = ac_server_add_endpoint(EpDefault, NULL);
    ok(Status == RPC_S_OK, "endpoint %s: %ld\n", EpDefault, Status);
    Status = ac_server_add_endpoint(EpAllPackages, SdAll);
    ok(Status == RPC_S_OK, "endpoint %s: %ld\n", EpAllPackages, Status);
    Status = ac_server_add_endpoint(EpOnePackage, SdOne);
    ok(Status == RPC_S_OK, "endpoint %s: %ld\n", EpOnePackage, Status);
    Status = ac_server_start();
    ok(Status == RPC_S_OK, "server: %ld\n", Status);
    if (Status != RPC_S_OK)
        goto Cleanup;

    /* Every endpoint serves a client that is not in an AppContainer */
    TestOwnCall(EpDefault);
    TestOwnCall(EpAllPackages);
    TestOwnCall(EpOnePackage);

    /* Refused: no entry for the client's package */
    TestRefused(TokenA, Copy, EpDefault, "default descriptor");
    TestRefused(TokenB, Copy, EpOnePackage, "descriptor of another package");

    /* Served: an entry for ALL APPLICATION PACKAGES or for the client's own package */
    TestServed(TokenA, Copy, EpAllPackages, "ALL APPLICATION PACKAGES");
    TestServed(TokenB, Copy, EpAllPackages, "ALL APPLICATION PACKAGES, second package");
    TestServed(TokenA, Copy, EpOnePackage, "own package");

    ac_server_stop();

Cleanup:
    DeleteFileA(Copy);
    RemoveDirectoryA(Dir);
    if (SdDir)
        LocalFree(SdDir);
    if (SdAll)
        LocalFree(SdAll);
    if (SdOne)
        LocalFree(SdOne);
    if (TokenA)
        CloseHandle(TokenA);
    if (TokenB)
        CloseHandle(TokenB);
    if (PackageText)
        LocalFree(PackageText);
    if (PackageA)
        LocalFree(PackageA);
    if (PackageB)
        LocalFree(PackageB);
}
