/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What a forger of DNS replies has to guess: transaction ids and source ports of the queries are not
 *              a sequence, and only a reply with the id of the query, from the port asked, is taken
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
#include <apitest.h>

#define LOOKUPS 64
#define GOOD_ADDRESS  0x010200c0 /* 192.0.2.1 */
#define FALSE_ADDRESS 0x0606060a /* 10.6.6.6 */
#define PARAMETERS L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\"

static SOCKET Udp = INVALID_SOCKET, Tcp = INVALID_SOCKET, Other = INVALID_SOCKET;
static CRITICAL_SECTION Lock;
static USHORT Ids[LOOKUPS], Ports[LOOKUPS];
static int Seen;
static USHORT TcUdpId, TcTcpId;
static int TcTcp;

/* Makes the reply to Query with one A record; 0 if this is not a question of this test */
static int
MakeReply(const BYTE *Query, int Length, BYTE *Reply, DWORD Address, BOOL Truncated, char *First)
{
    static const BYTE Answer[] = { 0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4 };
    int End = 12, Size;

    if (Length < 17) return 0;
    while (End < Length && Query[End]) End += Query[End] + 1;
    End += 5;
    if (End > Length) return 0;
    memcpy(First, Query + 13, min(Query[12], 63));
    First[min(Query[12], 63)] = 0;

    memcpy(Reply, Query, End);
    Reply[2] = Truncated ? 0x83 : 0x81;
    Reply[3] = 0x80;
    Reply[4] = 0; Reply[5] = 1;
    Reply[6] = 0; Reply[7] = Truncated ? 0 : 1;
    memset(Reply + 8, 0, 4);
    Size = End;
    if (!Truncated)
    {
        memcpy(Reply + Size, Answer, sizeof(Answer));
        Size += sizeof(Answer);
        memcpy(Reply + Size, &Address, 4);
        Size += 4;
    }
    return Size;
}

static DWORD WINAPI
UdpServer(PVOID Context)
{
    BYTE Query[600], Reply[700];
    struct sockaddr_in From;
    char First[64];

    for (;;)
    {
        int FromLength = sizeof(From), Length, Size;
        USHORT Id;

        Length = recvfrom(Udp, (char *)Query, sizeof(Query), 0, (struct sockaddr *)&From, &FromLength);
        if (Length == SOCKET_ERROR)
        {
            if (WSAGetLastError() == WSAECONNRESET) continue;
            break;
        }
        Size = MakeReply(Query, Length, Reply, GOOD_ADDRESS, FALSE, First);
        if (!Size) continue;
        Id = (Query[0] << 8) | Query[1];

        if (!strncmp(First, "id", 2))
        {
            EnterCriticalSection(&Lock);
            if (Seen < LOOKUPS && atoi(First + 2) == Seen)
            {
                Ids[Seen] = Id;
                Ports[Seen] = ntohs(From.sin_port);
                Seen++;
            }
            LeaveCriticalSection(&Lock);
        }
        else if (!strncmp(First, "badid", 5))
        {
            BYTE Bad[700];
            int BadSize = MakeReply(Query, Length, Bad, FALSE_ADDRESS, FALSE, First);

            Bad[0] ^= 0x55; Bad[1] ^= 0xaa;
            sendto(Udp, (char *)Bad, BadSize, 0, (struct sockaddr *)&From, FromLength);
            Sleep(100);
        }
        else if (!strncmp(First, "badport", 7))
        {
            BYTE Bad[700];
            int BadSize = MakeReply(Query, Length, Bad, FALSE_ADDRESS, FALSE, First);

            sendto(Other, (char *)Bad, BadSize, 0, (struct sockaddr *)&From, FromLength);
            Sleep(100);
        }
        else if (!strncmp(First, "truncated", 9))
        {
            TcUdpId = Id;
            Size = MakeReply(Query, Length, Reply, 0, TRUE, First);
        }
        sendto(Udp, (char *)Reply, Size, 0, (struct sockaddr *)&From, FromLength);
    }
    return 0;
}

static DWORD WINAPI
TcpServer(PVOID Context)
{
    BYTE Query[600], Reply[700];
    char First[64];

    for (;;)
    {
        SOCKET s = accept(Tcp, NULL, NULL);
        int Got = 0, Need = 2, n, Size;

        if (s == INVALID_SOCKET) break;
        while (Got < Need)
        {
            n = recv(s, (char *)Query + Got, Need - Got, 0);
            if (n <= 0) break;
            Got += n;
            if (Got == 2) Need = 2 + ((Query[0] << 8) | Query[1]);
            if (Need > sizeof(Query)) break;
        }
        if (Got == Need && Got > 2 &&
            (Size = MakeReply(Query + 2, Got - 2, Reply + 2, GOOD_ADDRESS, FALSE, First)))
        {
            TcTcpId = (Query[2] << 8) | Query[3];
            TcTcp++;
            Reply[0] = Size >> 8;
            Reply[1] = Size & 0xff;
            send(s, (char *)Reply, Size + 2, 0);
            /* until the client closes */
            recv(s, (char *)Query, sizeof(Query), 0);
        }
        closesocket(s);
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

static void
Resolve(const char *Label, int Number)
{
    char Name[100];
    PDNS_RECORD Records = NULL;
    DNS_STATUS Status;
    DWORD Address = 0;

    sprintf(Name, "%s%d.t%lu.row.test.", Label, Number, GetCurrentProcessId());
    Status = DnsQuery_A(Name, DNS_TYPE_A, DNS_QUERY_BYPASS_CACHE, NULL, &Records, NULL);
    ok(Status == ERROR_SUCCESS, "%s: %ld\n", Name, (long)Status);
    if (Status == ERROR_SUCCESS && Records)
    {
        Address = Records->Data.A.IpAddress;
        DnsRecordListFree(Records, DnsFreeRecordList);
    }
    ok(Address == GOOD_ADDRESS, "%s: address %08lx\n", Name, Address);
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

static int
Distinct(const USHORT *Values, int Count)
{
    int i, j, n = 0;

    for (i = 0; i < Count; i++)
    {
        for (j = 0; j < i && Values[j] != Values[i]; j++);
        if (j == i) n++;
    }
    return n;
}

static int
Steps(const USHORT *Values, int Count)
{
    int i, n = 0;

    for (i = 1; i < Count; i++)
        if ((USHORT)(Values[i] - Values[i - 1]) == 1) n++;
    return n;
}

START_TEST(DnsQueryId)
{
    static SAVED Saved[8];
    HANDLE Threads[2];
    BYTE Buffer[2048];
    FIXED_INFO *Network = (FIXED_INFO *)Buffer;
    ULONG Size = sizeof(Buffer);
    WSADATA Wsa;
    int Count, i, High = 0;

    ok(!WSAStartup(MAKEWORD(2, 2), &Wsa), "WSAStartup failed\n");
    InitializeCriticalSection(&Lock);
    Udp = LoopbackSocket(SOCK_DGRAM, 53);
    Tcp = LoopbackSocket(SOCK_STREAM, 53);
    Other = LoopbackSocket(SOCK_DGRAM, 0);
    if (Udp == INVALID_SOCKET || Tcp == INVALID_SOCKET || Other == INVALID_SOCKET || listen(Tcp, 4))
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
    Threads[0] = CreateThread(NULL, 0, UdpServer, NULL, 0, NULL);
    Threads[1] = CreateThread(NULL, 0, TcpServer, NULL, 0, NULL);

    for (i = 0; i < LOOKUPS; i++)
        Resolve("id", i);
    ok(Seen == LOOKUPS, "%d queries seen\n", Seen);
    for (i = 0; i < Seen; i++)
        if (Ports[i] >= 49152) High++;
    trace("ids %04x %04x %04x %04x, %d distinct, %d steps of one\n", Ids[0], Ids[1], Ids[2], Ids[3],
          Distinct(Ids, Seen), Steps(Ids, Seen));
    trace("ports %u %u %u %u, %d distinct, %d steps of one, %d from 49152 up\n", Ports[0], Ports[1], Ports[2],
          Ports[3], Distinct(Ports, Seen), Steps(Ports, Seen), High);
    ok(Distinct(Ids, Seen) >= LOOKUPS / 2, "%d distinct ids\n", Distinct(Ids, Seen));
    ok(Steps(Ids, Seen) < 8, "the ids count up (%d times)\n", Steps(Ids, Seen));
    ok(Distinct(Ports, Seen) >= LOOKUPS / 2, "%d distinct ports\n", Distinct(Ports, Seen));
    ok(Steps(Ports, Seen) < 8, "the ports count up (%d times)\n", Steps(Ports, Seen));
    ok(High == Seen, "%d of %d ports below 49152\n", Seen - High, Seen);

    /* a reply with another id, then the right one */
    for (i = 0; i < 4; i++)
        Resolve("badid", i);
    /* a reply from another port, then the right one */
    for (i = 0; i < 4; i++)
        Resolve("badport", i);
    /* a truncated answer: asked again over TCP, with an id of its own */
    for (i = 0; i < 4; i++)
    {
        TcTcp = 0;
        Resolve("truncated", i);
        ok(TcTcp == 1, "%d queries over TCP\n", TcTcp);
        /* one chance in 65536 of the same id by chance */
        if (TcUdpId == TcTcpId)
        {
            TcTcp = 0;
            Resolve("truncated", i + 100);
        }
        ok(TcUdpId != TcTcpId, "the same id %04x over UDP and TCP\n", TcUdpId);
    }

    RestoreServers(Saved, Count);
    closesocket(Udp);
    closesocket(Tcp);
    closesocket(Other);
    WaitForMultipleObjects(2, Threads, TRUE, 5000);
    CloseHandle(Threads[0]);
    CloseHandle(Threads[1]);
    DeleteCriticalSection(&Lock);
    WSACleanup();
}
