/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A DNS reply whose records are in an unusual order: address records of an alias target before the
 *              record that makes it the target are not part of the answer, and the resolver lives
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The test is its own DNS server on 127.0.0.1 and makes it the server of the machine's adapters for the time of
 * the test (their NameServer value is put back). Without an adapter it is skipped.
 */

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <stdio.h>
#include <windns.h>
#include <winsvc.h>
#include <apitest.h>

#define GOOD_ADDRESS  0x010200c0 /* 192.0.2.1 */
#define FALSE_ADDRESS 0x0606060a /* 10.6.6.6 */
#define PARAMETERS L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\"

static SOCKET Udp = INVALID_SOCKET;
static int Early, Replies;

/* "label.row.test" in the form of a message */
static int
PutName(BYTE *Out, const char *Label)
{
    int Length = (int)strlen(Label);

    Out[0] = (BYTE)Length;
    memcpy(Out + 1, Label, Length);
    memcpy(Out + 1 + Length, "\3row\4test", 10);
    return Length + 11;
}

/* One record; Owner NULL is the name asked. Alias NULL: an A record with Address, else a CNAME */
static int
PutRecord(BYTE *Out, const char *Owner, const char *Alias, DWORD Address)
{
    int Size, DataLength;

    if (Owner)
        Size = PutName(Out, Owner);
    else
    {
        Out[0] = 0xc0;
        Out[1] = 0x0c;
        Size = 2;
    }
    Out[Size++] = 0;
    Out[Size++] = Alias ? 5 : 1;
    Out[Size++] = 0;
    Out[Size++] = 1;
    memset(Out + Size, 0, 3);
    Size += 3;
    Out[Size++] = 60;
    if (Alias)
        DataLength = PutName(Out + Size + 2, Alias);
    else
    {
        DataLength = 4;
        memcpy(Out + Size + 2, &Address, 4);
    }
    Out[Size++] = 0;
    Out[Size++] = (BYTE)DataLength;
    return Size + DataLength;
}

static DWORD WINAPI
UdpServer(PVOID Context)
{
    BYTE Query[600], Reply[1024];
    struct sockaddr_in From;

    for (;;)
    {
        int FromLength = sizeof(From), Length, End = 12, Size, Records = 0, i;
        char First[64];

        Length = recvfrom(Udp, (char *)Query, sizeof(Query), 0, (struct sockaddr *)&From, &FromLength);
        if (Length == SOCKET_ERROR)
        {
            if (WSAGetLastError() == WSAECONNRESET) continue;
            break;
        }
        if (Length < 17) continue;
        while (End < Length && Query[End]) End += Query[End] + 1;
        End += 5;
        if (End > Length) continue;
        memcpy(First, Query + 13, min(Query[12], 63));
        First[min(Query[12], 63)] = 0;

        memcpy(Reply, Query, End);
        Reply[2] = 0x81;
        Reply[3] = 0x80;
        memset(Reply + 6, 0, 6);
        Size = End;
        if (Query[End - 3] != 1)
            ;   /* not asked for addresses: nothing to say */
        else if (!strncmp(First, "early", 5))
        {
            /* target A (Early times), asked CNAME target, target A */
            for (i = 0; i < Early; i++, Records++)
                Size += PutRecord(Reply + Size, "target", NULL, FALSE_ADDRESS);
            Size += PutRecord(Reply + Size, NULL, "target", 0);
            Size += PutRecord(Reply + Size, "target", NULL, GOOD_ADDRESS);
            Records += 2;
            Replies++;
        }
        else if (!strncmp(First, "alias", 5))
        {
            Size += PutRecord(Reply + Size, NULL, "target", 0);
            Size += PutRecord(Reply + Size, "target", NULL, GOOD_ADDRESS);
            Records = 2;
        }
        else if (!strncmp(First, "chain", 5))
        {
            Size += PutRecord(Reply + Size, NULL, "hop1", 0);
            Size += PutRecord(Reply + Size, "hop1", "hop2", 0);
            Size += PutRecord(Reply + Size, "hop2", NULL, GOOD_ADDRESS);
            Records = 3;
        }
        else if (!strcmp(First, "hop1"))
        {
            Size += PutRecord(Reply + Size, NULL, "hop2", 0);
            Size += PutRecord(Reply + Size, "hop2", NULL, GOOD_ADDRESS);
            Records = 2;
        }
        else
        {
            Size += PutRecord(Reply + Size, NULL, NULL, GOOD_ADDRESS);
            Records = 1;
        }
        Reply[7] = (BYTE)Records;
        sendto(Udp, (char *)Reply, Size, 0, (struct sockaddr *)&From, FromLength);
    }
    return 0;
}

static SOCKET
LoopbackSocket(int Type, USHORT Port)
{
    struct sockaddr_in Address = { 0 };
    SOCKET s = socket(AF_INET, Type, 0);

    if (s == INVALID_SOCKET) return s;
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Address.sin_port = htons(Port);
    if (bind(s, (struct sockaddr *)&Address, sizeof(Address)))
    {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

typedef struct
{
    WCHAR Key[200];
    WCHAR Value[300];
    BOOL Had;
} SAVED;

static int
SetServers(SAVED *Saved, int Max)
{
    static const WCHAR Loopback[] = L"127.0.0.1";
    IP_ADAPTER_INFO *Info, *Adapter;
    ULONG Size = 0;
    int Count = 0;

    if (GetAdaptersInfo(NULL, &Size) != ERROR_BUFFER_OVERFLOW) return 0;
    Info = HeapAlloc(GetProcessHeap(), 0, Size);
    if (GetAdaptersInfo(Info, &Size) == ERROR_SUCCESS)
    {
        for (Adapter = Info; Adapter && Count < Max; Adapter = Adapter->Next)
        {
            SAVED *s = &Saved[Count];
            DWORD Bytes = sizeof(s->Value) - sizeof(WCHAR), Type;
            HKEY Key;

            wcscpy(s->Key, PARAMETERS);
            MultiByteToWideChar(CP_ACP, 0, Adapter->AdapterName, -1,
                                s->Key + wcslen(s->Key), MAX_ADAPTER_NAME_LENGTH + 1);
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, s->Key, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &Key))
                continue;
            memset(s->Value, 0, sizeof(s->Value));
            s->Had = !RegQueryValueExW(Key, L"NameServer", NULL, &Type, (BYTE *)s->Value, &Bytes);
            if (!RegSetValueExW(Key, L"NameServer", 0, REG_SZ, (const BYTE *)Loopback, sizeof(Loopback)))
                Count++;
            RegCloseKey(Key);
        }
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return Count;
}

static void
RestoreServers(SAVED *Saved, int Count)
{
    int i;

    for (i = 0; i < Count; i++)
    {
        HKEY Key;

        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Saved[i].Key, 0, KEY_SET_VALUE, &Key))
        {
            ok(0, "cannot restore NameServer\n");
            continue;
        }
        if (Saved[i].Had)
            RegSetValueExW(Key, L"NameServer", 0, REG_SZ, (const BYTE *)Saved[i].Value,
                           (DWORD)(wcslen(Saved[i].Value) + 1) * sizeof(WCHAR));
        else
            RegDeleteValueW(Key, L"NameServer");
        RegCloseKey(Key);
    }
}

/* The lookup succeeds with the good address and no other one */
static void
Resolve(const char *Label)
{
    char Name[100];
    PDNS_RECORD Records = NULL, Record;
    DNS_STATUS Status;
    int Good = 0, Bad = 0;

    sprintf(Name, "%s.row.test.", Label);
    Status = DnsQuery_A(Name, DNS_TYPE_A, DNS_QUERY_BYPASS_CACHE, NULL, &Records, NULL);
    ok(Status == ERROR_SUCCESS, "%s: %ld\n", Name, (long)Status);
    if (Status != ERROR_SUCCESS)
        return;
    for (Record = Records; Record; Record = Record->pNext)
    {
        if (Record->wType != DNS_TYPE_A) continue;
        if (Record->Data.A.IpAddress == GOOD_ADDRESS) Good++;
        else Bad++;
    }
    ok(Good == 1 && !Bad, "%s: %d good and %d other addresses\n", Name, Good, Bad);
    DnsRecordListFree(Records, DnsFreeRecordList);
}

/* The process of the resolver service, 0 if there is none */
static DWORD
ResolverProcess(void)
{
    SC_HANDLE Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), Service;
    SERVICE_STATUS_PROCESS Status = { 0 };
    DWORD Size;

    if (!Manager) return 0;
    Service = OpenServiceW(Manager, L"Dnscache", SERVICE_QUERY_STATUS);
    if (Service)
    {
        QueryServiceStatusEx(Service, SC_STATUS_PROCESS_INFO, (BYTE *)&Status, sizeof(Status), &Size);
        CloseServiceHandle(Service);
    }
    CloseServiceHandle(Manager);
    return Status.dwProcessId;
}

START_TEST(DnsQueryReply)
{
    static SAVED Saved[8];
    HANDLE Thread;
    BYTE Buffer[2048];
    FIXED_INFO *Network = (FIXED_INFO *)Buffer;
    ULONG Size = sizeof(Buffer);
    DWORD Process;
    char Label[64];
    WSADATA Wsa;
    int Count, i;
    static const int Counts[] = { 1, 2, 10 };

    ok(!WSAStartup(MAKEWORD(2, 2), &Wsa), "WSAStartup failed\n");
    Udp = LoopbackSocket(SOCK_DGRAM, 53);
    if (Udp == INVALID_SOCKET)
    {
        skip("port 53 of 127.0.0.1 is not free\n");
        return;
    }
    Count = SetServers(Saved, ARRAYSIZE(Saved));
    if (!Count || GetNetworkParams(Network, &Size) != ERROR_SUCCESS ||
        strcmp(Network->DnsServerList.IpAddress.String, "127.0.0.1"))
    {
        skip("the test cannot make itself the DNS server (%d adapters)\n", Count);
        RestoreServers(Saved, Count);
        return;
    }
    Thread = CreateThread(NULL, 0, UdpServer, NULL, 0, NULL);

    sprintf(Label, "plain-%lu", GetCurrentProcessId());
    Resolve(Label);
    Process = ResolverProcess();
    sprintf(Label, "alias-%lu", GetCurrentProcessId());
    Resolve(Label);
    sprintf(Label, "chain-%lu", GetCurrentProcessId());
    Resolve(Label);

    for (i = 0; i < ARRAYSIZE(Counts); i++)
    {
        Early = Counts[i];
        Replies = 0;
        sprintf(Label, "early%d-%lu", Early, GetCurrentProcessId());
        Resolve(Label);
        ok(Replies >= 1, "no query seen\n");
    }

    sprintf(Label, "after-%lu", GetCurrentProcessId());
    Resolve(Label);
    ok(ResolverProcess() == Process, "the resolver service is another process\n");

    RestoreServers(Saved, Count);
    closesocket(Udp);
    WaitForSingleObject(Thread, 5000);
    CloseHandle(Thread);
    WSACleanup();
}
