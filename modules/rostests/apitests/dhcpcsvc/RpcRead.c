/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The question about the options of a lease through the documented call: an administrator and a standard
 *              user get the subnet mask of the lease and the answer to a question that names every option id of the
 *              range; an anonymous caller gets nothing. The rows only read: they change nothing on the machine.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <lm.h>
#include <dhcpcsdk.h>
#include <dhcpcapi.h>
#include <stdio.h>
#include <string.h>

#define ROW_USER     L"DhcpReadUser"
#define ROW_PASSWORD L"Dhcp-Read-Test-2026!"
#define NO_ADAPTER   L"{00000000-0000-0000-0000-000000000000}"
#define OPTION_SUBNET_MASK 1
#define OPTIONS_IN_RANGE 255

/* the first adapter that has DHCP on and an address */
static BOOL FindAdapter(WCHAR *Name, DWORD Cch)
{
    PIP_ADAPTER_INFO Info, Cur;
    ULONG Size = 0;
    BOOL Found = FALSE;

    if (GetAdaptersInfo(NULL, &Size) != ERROR_BUFFER_OVERFLOW)
        return FALSE;
    Info = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Info)
        return FALSE;
    if (GetAdaptersInfo(Info, &Size) == NO_ERROR)
    {
        for (Cur = Info; Cur && !Found; Cur = Cur->Next)
        {
            if (Cur->DhcpEnabled && inet_addr(Cur->IpAddressList.IpAddress.String) != 0)
            {
                MultiByteToWideChar(CP_ACP, 0, Cur->AdapterName, -1, Name, Cch);
                Found = TRUE;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return Found;
}

/* the subnet mask option of the lease through the documented call */
static DWORD QueryMask(WCHAR *Name, DWORD *Length)
{
    DHCPCAPI_PARAMS Param;
    DHCPCAPI_PARAMS_ARRAY Send, Recd;
    BYTE Buffer[256];
    DWORD Size = sizeof(Buffer), Version, Err;

    memset(&Param, 0, sizeof(Param));
    Param.OptionId = OPTION_SUBNET_MASK;
    Send.nParams = 0;
    Send.Params = NULL;
    Recd.nParams = 1;
    Recd.Params = &Param;

    Err = DhcpCApiInitialize(&Version);
    if (Err != ERROR_SUCCESS)
        return Err;
    Err = DhcpRequestParams(DHCPCAPI_REQUEST_SYNCHRONOUS, NULL, Name, NULL, Send, Recd, Buffer, &Size, NULL);
    DhcpCApiCleanup();
    *Length = Param.nBytesData;
    return Err;
}

/* one question that names every option id of the range: the answer is a success or "no such option", never a failure of the call */
static DWORD QueryAll(WCHAR *Name)
{
    DHCPCAPI_PARAMS Params[OPTIONS_IN_RANGE];
    DHCPCAPI_PARAMS_ARRAY Send, Recd;
    BYTE *Buffer;
    DWORD Size = 64 * 1024, Version, Err, i;

    Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Buffer)
        return ERROR_NOT_ENOUGH_MEMORY;
    memset(Params, 0, sizeof(Params));
    for (i = 0; i < OPTIONS_IN_RANGE; i++)
        Params[i].OptionId = i + 1;
    Send.nParams = 0;
    Send.Params = NULL;
    Recd.nParams = OPTIONS_IN_RANGE;
    Recd.Params = Params;

    Err = DhcpCApiInitialize(&Version);
    if (Err == ERROR_SUCCESS)
    {
        Err = DhcpRequestParams(DHCPCAPI_REQUEST_SYNCHRONOUS, NULL, Name, NULL, Send, Recd, Buffer, &Size, NULL);
        DhcpCApiCleanup();
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
    return Err;
}

/* what the standard user or the anonymous caller gets, in a process of its own: one line on the standard output */
static void ReadMain(BOOL Anonymous, WCHAR *Name)
{
    HANDLE Token;
    DWORD Length = 0, Read, All;

    if (Anonymous)
    {
        if (!ImpersonateAnonymousToken(GetCurrentThread()))
        {
            printf("noimpersonation=%lu\n", GetLastError());
            return;
        }
    }
    else
    {
        if (!LogonUserW((WCHAR *)ROW_USER, L".", ROW_PASSWORD, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Token))
        {
            printf("nologon=%lu\n", GetLastError());
            return;
        }
        if (!ImpersonateLoggedOnUser(Token))
        {
            printf("noimpersonation=%lu\n", GetLastError());
            return;
        }
    }
    Read = QueryMask(Name, &Length);
    All = QueryAll(Name);
    RevertToSelf();
    printf("read=%lu length=%lu all=%lu\n", Read, Length, All);
}

static BOOL RunChild(const char *Self, const char *Mode, const WCHAR *Name, char *Out, DWORD OutSize)
{
    SECURITY_ATTRIBUTES Sa;
    STARTUPINFOA Si;
    PROCESS_INFORMATION Pi;
    HANDLE Read = NULL, Write = NULL;
    char Cmd[MAX_PATH + 160], NameA[64];
    DWORD Got, Total = 0, Wait;

    Sa.nLength = sizeof(Sa);
    Sa.lpSecurityDescriptor = NULL;
    Sa.bInheritHandle = TRUE;
    if (!CreatePipe(&Read, &Write, &Sa, 0))
        return FALSE;
    SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0);

    WideCharToMultiByte(CP_ACP, 0, Name, -1, NameA, sizeof(NameA), NULL, NULL);
    memset(&Si, 0, sizeof(Si));
    Si.cb = sizeof(Si);
    Si.dwFlags = STARTF_USESTDHANDLES;
    Si.hStdOutput = Write;
    Si.hStdError = Write;
    Si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    snprintf(Cmd, sizeof(Cmd), "\"%s\" RpcRead %s %s", Self, Mode, NameA);
    if (!CreateProcessA(NULL, Cmd, NULL, NULL, TRUE, 0, NULL, NULL, &Si, &Pi))
    {
        CloseHandle(Read);
        CloseHandle(Write);
        return FALSE;
    }
    CloseHandle(Write);
    Out[0] = 0;
    while (Total < OutSize - 1 && ReadFile(Read, Out + Total, OutSize - 1 - Total, &Got, NULL) && Got)
        Total += Got;
    Out[Total] = 0;
    Wait = WaitForSingleObject(Pi.hProcess, 60000);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(Pi.hProcess, 1);
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);
    CloseHandle(Read);
    return Wait == WAIT_OBJECT_0;
}

static NET_API_STATUS AddRowUser(void)
{
    USER_INFO_1 Info;
    DWORD ParmErr;

    memset(&Info, 0, sizeof(Info));
    Info.usri1_name = (PWSTR)ROW_USER;
    Info.usri1_password = (PWSTR)ROW_PASSWORD;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    return NetUserAdd(NULL, 1, (PBYTE)&Info, &ParmErr);
}

static BOOL ParseRead(const char *Text, DWORD *Read, DWORD *Length, DWORD *All)
{
    return sscanf(Text, "read=%lu length=%lu all=%lu", Read, Length, All) == 3;
}

START_TEST(RpcRead)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    WCHAR Name[64];
    char Out[256];
    DWORD Read, Length, All, Err;
    NET_API_STATUS Net;

    if (argc >= 4 && (!strcmp(argv[2], "user") || !strcmp(argv[2], "anonymous")))
    {
        WCHAR NameW[64];

        MultiByteToWideChar(CP_ACP, 0, argv[3], -1, NameW, ARRAYSIZE(NameW));
        ReadMain(!strcmp(argv[2], "anonymous"), NameW);
        return;
    }

    if (!FindAdapter(Name, ARRAYSIZE(Name)))
    {
        skip("no adapter with DHCP and an address: the rows need a lease\n");
        return;
    }

    /* the caller of the test (an administrator, or the system) */
    Length = 0;
    Err = QueryMask(Name, &Length);
    ok(Err == ERROR_SUCCESS, "the subnet mask of the lease: error %lu\n", Err);
    if (Err == ERROR_SUCCESS)
        ok(Length == 4, "the subnet mask option has %lu bytes\n", Length);
    Err = QueryAll(Name);
    ok(Err == ERROR_SUCCESS || Err == ERROR_FILE_NOT_FOUND, "the question that names every option id: error %lu\n", Err);

    /* a standard user asks the same */
    NetUserDel(NULL, ROW_USER);
    Net = AddRowUser();
    if (Net != NERR_Success)
        skip("NetUserAdd returned %lu\n", Net);
    else
    {
        if (!RunChild(argv[0], "user", Name, Out, sizeof(Out)))
            ok(0, "the process of the standard user did not run to its end\n");
        else if (!strncmp(Out, "nologon=", 8) || !strncmp(Out, "noimpersonation=", 16))
            skip("the standard user cannot be used: %s\n", Out);
        else if (!ParseRead(Out, &Read, &Length, &All))
            ok(0, "the process of the standard user wrote: %s\n", Out);
        else
        {
            ok(Read == ERROR_SUCCESS, "standard user: the subnet mask returned %lu\n", Read);
            ok(Length == 4, "standard user: the subnet mask option has %lu bytes\n", Length);
            ok(All == ERROR_SUCCESS || All == ERROR_FILE_NOT_FOUND, "standard user: the question that names every option id: error %lu\n", All);
        }
        Net = NetUserDel(NULL, ROW_USER);
        ok(Net == NERR_Success, "NetUserDel returned %lu\n", Net);
    }

    /* an anonymous caller gets no answer */
    if (!RunChild(argv[0], "anonymous", Name, Out, sizeof(Out)))
        ok(0, "the anonymous process did not run to its end\n");
    else if (!strncmp(Out, "noimpersonation=", 16))
        skip("no anonymous token: %s\n", Out);
    else if (!ParseRead(Out, &Read, &Length, &All))
        ok(0, "the anonymous process wrote: %s\n", Out);
    else
        ok(Read != ERROR_SUCCESS && All != ERROR_SUCCESS, "anonymous: the question about the lease was answered (%lu, %lu)\n", Read, All);
}
