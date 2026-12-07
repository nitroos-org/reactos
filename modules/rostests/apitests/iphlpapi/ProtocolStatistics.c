/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     GetIpStatistics, GetTcpStatistics, GetUdpStatistics and GetIcmpStatistics count the traffic of the
 *              IPv4 path (netstat -s prints them): the counters grow when datagrams, connections and echo requests
 *              go over the loopback address
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <stdlib.h>
#include <string.h>

static SOCKET MakeSocket(int Type, USHORT *Port)
{
    SOCKET Socket = socket(AF_INET, Type, 0);
    SOCKADDR_IN Address;
    int Length = sizeof(Address);

    if (Socket == INVALID_SOCKET)
        return Socket;
    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(Socket, (SOCKADDR *)&Address, sizeof(Address)) != 0 ||
        getsockname(Socket, (SOCKADDR *)&Address, &Length) != 0)
    {
        closesocket(Socket);
        return INVALID_SOCKET;
    }
    *Port = Address.sin_port;
    return Socket;
}

static void TestUdp(void)
{
    MIB_UDPSTATS Before, After;
    SOCKET Receiver, Sender, Closed;
    USHORT ReceiverPort, SenderPort, ClosedPort;
    SOCKADDR_IN To;
    char Data[32] = "protocol statistics", Buffer[64];
    DWORD Error;
    int Got, Tries;
    u_long Timeout = 3000;

    memset(&Before, 0, sizeof(Before));
    Error = GetUdpStatistics(&Before);
    ok(Error == NO_ERROR, "GetUdpStatistics: %lu\n", Error);
    if (Error != NO_ERROR)
        return;

    Receiver = MakeSocket(SOCK_DGRAM, &ReceiverPort);
    Sender = MakeSocket(SOCK_DGRAM, &SenderPort);
    Closed = MakeSocket(SOCK_DGRAM, &ClosedPort);
    ok(Receiver != INVALID_SOCKET && Sender != INVALID_SOCKET && Closed != INVALID_SOCKET, "sockets: %d\n", WSAGetLastError());
    if (Receiver == INVALID_SOCKET || Sender == INVALID_SOCKET || Closed == INVALID_SOCKET)
        goto done;
    closesocket(Closed);
    Closed = INVALID_SOCKET;
    setsockopt(Receiver, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));

    memset(&To, 0, sizeof(To));
    To.sin_family = AF_INET;
    To.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    To.sin_port = ReceiverPort;
    ok(sendto(Sender, Data, sizeof(Data), 0, (SOCKADDR *)&To, sizeof(To)) == sizeof(Data), "sendto: %d\n", WSAGetLastError());
    Got = recv(Receiver, Buffer, sizeof(Buffer), 0);
    ok(Got == sizeof(Data), "recv: %d (%d)\n", Got, WSAGetLastError());

    /* a datagram to a port nobody listens on */
    To.sin_port = ClosedPort;
    sendto(Sender, Data, sizeof(Data), 0, (SOCKADDR *)&To, sizeof(To));

    for (Tries = 0; Tries < 30; Tries++)
    {
        Sleep(100);
        memset(&After, 0, sizeof(After));
        ok(GetUdpStatistics(&After) == NO_ERROR, "GetUdpStatistics failed\n");
        if (After.dwNoPorts > Before.dwNoPorts)
            break;
    }
    ok(After.dwInDatagrams >= Before.dwInDatagrams + 1, "UDP datagrams received %lu -> %lu\n", Before.dwInDatagrams, After.dwInDatagrams);
    ok(After.dwOutDatagrams >= Before.dwOutDatagrams + 2, "UDP datagrams sent %lu -> %lu\n", Before.dwOutDatagrams, After.dwOutDatagrams);
    ok(After.dwNoPorts >= Before.dwNoPorts + 1, "UDP datagrams without a port %lu -> %lu\n", Before.dwNoPorts, After.dwNoPorts);
    ok(After.dwNumAddrs >= Before.dwNumAddrs + 1, "UDP listeners %lu -> %lu (the two sockets are open)\n", Before.dwNumAddrs, After.dwNumAddrs);

done:
    if (Receiver != INVALID_SOCKET) closesocket(Receiver);
    if (Sender != INVALID_SOCKET) closesocket(Sender);
    if (Closed != INVALID_SOCKET) closesocket(Closed);
}

static void TestTcp(void)
{
    MIB_TCPSTATS Before, During, After;
    SOCKET Listener, Client, Server;
    USHORT Port;
    SOCKADDR_IN To;
    char Data[256], Buffer[256];
    DWORD Error;
    int Got, Total;

    memset(&Before, 0, sizeof(Before));
    Error = GetTcpStatistics(&Before);
    ok(Error == NO_ERROR, "GetTcpStatistics: %lu\n", Error);
    if (Error != NO_ERROR)
        return;
    ok(Before.dwRtoAlgorithm != 0, "No retransmission algorithm\n");

    Listener = MakeSocket(SOCK_STREAM, &Port);
    ok(Listener != INVALID_SOCKET, "listener: %d\n", WSAGetLastError());
    if (Listener == INVALID_SOCKET)
        return;
    ok(listen(Listener, 1) == 0, "listen: %d\n", WSAGetLastError());

    Client = socket(AF_INET, SOCK_STREAM, 0);
    memset(&To, 0, sizeof(To));
    To.sin_family = AF_INET;
    To.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    To.sin_port = Port;
    ok(connect(Client, (SOCKADDR *)&To, sizeof(To)) == 0, "connect: %d\n", WSAGetLastError());
    Server = accept(Listener, NULL, NULL);
    ok(Server != INVALID_SOCKET, "accept: %d\n", WSAGetLastError());
    if (Server == INVALID_SOCKET)
    {
        closesocket(Client);
        closesocket(Listener);
        return;
    }

    memset(Data, 'x', sizeof(Data));
    ok(send(Client, Data, sizeof(Data), 0) == sizeof(Data), "send: %d\n", WSAGetLastError());
    for (Total = 0; Total < (int)sizeof(Data); Total += Got)
    {
        Got = recv(Server, Buffer, sizeof(Buffer), 0);
        if (Got <= 0)
            break;
    }
    ok(Total == sizeof(Data), "received %d bytes\n", Total);
    Sleep(300);

    memset(&During, 0, sizeof(During));
    ok(GetTcpStatistics(&During) == NO_ERROR, "GetTcpStatistics failed\n");
    ok(During.dwActiveOpens >= Before.dwActiveOpens + 1, "TCP active opens %lu -> %lu\n", Before.dwActiveOpens, During.dwActiveOpens);
    ok(During.dwPassiveOpens >= Before.dwPassiveOpens + 1, "TCP passive opens %lu -> %lu\n", Before.dwPassiveOpens, During.dwPassiveOpens);
    ok(During.dwInSegs >= Before.dwInSegs + 2, "TCP segments received %lu -> %lu\n", Before.dwInSegs, During.dwInSegs);
    ok(During.dwOutSegs >= Before.dwOutSegs + 2, "TCP segments sent %lu -> %lu\n", Before.dwOutSegs, During.dwOutSegs);
    ok(During.dwCurrEstab >= Before.dwCurrEstab + 2, "TCP open connections %lu -> %lu (both ends of one connection are open)\n", Before.dwCurrEstab, During.dwCurrEstab);
    ok(During.dwNumConns >= Before.dwNumConns + 3, "TCP connections %lu -> %lu (the listener and both ends)\n", Before.dwNumConns, During.dwNumConns);

    closesocket(Client);
    closesocket(Server);
    closesocket(Listener);
    Sleep(500);
    memset(&After, 0, sizeof(After));
    ok(GetTcpStatistics(&After) == NO_ERROR, "GetTcpStatistics failed\n");
    ok(After.dwCurrEstab <= During.dwCurrEstab - 2, "TCP open connections %lu -> %lu after the close\n", During.dwCurrEstab, After.dwCurrEstab);
}

static void TestIpAndIcmp(void)
{
    MIB_IPSTATS IpBefore, IpAfter;
    MIB_ICMP IcmpBefore, IcmpAfter;
    HANDLE Icmp;
    char Request[32] = "icmp statistics", Reply[sizeof(ICMP_ECHO_REPLY) + sizeof(Request) + 8];
    DWORD Error;

    memset(&IpBefore, 0, sizeof(IpBefore));
    memset(&IcmpBefore, 0, sizeof(IcmpBefore));
    Error = GetIpStatistics(&IpBefore);
    ok(Error == NO_ERROR, "GetIpStatistics: %lu\n", Error);
    if (Error != NO_ERROR)
        return;
    Error = GetIcmpStatistics(&IcmpBefore);
    ok(Error == NO_ERROR, "GetIcmpStatistics: %lu\n", Error);
    if (Error != NO_ERROR)
        return;

    Icmp = IcmpCreateFile();
    ok(Icmp != INVALID_HANDLE_VALUE, "IcmpCreateFile: %lu\n", GetLastError());
    if (Icmp == INVALID_HANDLE_VALUE)
        return;
    ok(IcmpSendEcho(Icmp, htonl(INADDR_LOOPBACK), Request, sizeof(Request), NULL, Reply, sizeof(Reply), 3000) == 1,
       "IcmpSendEcho: %lu\n", GetLastError());
    IcmpCloseHandle(Icmp);
    Sleep(300);

    memset(&IpAfter, 0, sizeof(IpAfter));
    memset(&IcmpAfter, 0, sizeof(IcmpAfter));
    ok(GetIpStatistics(&IpAfter) == NO_ERROR, "GetIpStatistics failed\n");
    ok(GetIcmpStatistics(&IcmpAfter) == NO_ERROR, "GetIcmpStatistics failed\n");

    ok(IpAfter.dwInReceives >= IpBefore.dwInReceives + 2, "IP datagrams received %lu -> %lu\n", IpBefore.dwInReceives, IpAfter.dwInReceives);
    ok(IpAfter.dwInDelivers >= IpBefore.dwInDelivers + 2, "IP datagrams delivered %lu -> %lu\n", IpBefore.dwInDelivers, IpAfter.dwInDelivers);
    ok(IpAfter.dwOutRequests >= IpBefore.dwOutRequests + 2, "IP datagrams sent %lu -> %lu\n", IpBefore.dwOutRequests, IpAfter.dwOutRequests);
    ok(IcmpAfter.stats.icmpInStats.dwMsgs >= IcmpBefore.stats.icmpInStats.dwMsgs + 2, "ICMP messages received %lu -> %lu\n",
       IcmpBefore.stats.icmpInStats.dwMsgs, IcmpAfter.stats.icmpInStats.dwMsgs);
    ok(IcmpAfter.stats.icmpOutStats.dwMsgs >= IcmpBefore.stats.icmpOutStats.dwMsgs + 2, "ICMP messages sent %lu -> %lu\n",
       IcmpBefore.stats.icmpOutStats.dwMsgs, IcmpAfter.stats.icmpOutStats.dwMsgs);
    ok(IcmpAfter.stats.icmpInStats.dwEchos >= IcmpBefore.stats.icmpInStats.dwEchos + 1, "ICMP echo requests received %lu -> %lu\n",
       IcmpBefore.stats.icmpInStats.dwEchos, IcmpAfter.stats.icmpInStats.dwEchos);
    ok(IcmpAfter.stats.icmpInStats.dwEchoReps >= IcmpBefore.stats.icmpInStats.dwEchoReps + 1, "ICMP echo replies received %lu -> %lu\n",
       IcmpBefore.stats.icmpInStats.dwEchoReps, IcmpAfter.stats.icmpInStats.dwEchoReps);
    ok(IcmpAfter.stats.icmpOutStats.dwEchos >= IcmpBefore.stats.icmpOutStats.dwEchos + 1, "ICMP echo requests sent %lu -> %lu\n",
       IcmpBefore.stats.icmpOutStats.dwEchos, IcmpAfter.stats.icmpOutStats.dwEchos);
    ok(IcmpAfter.stats.icmpOutStats.dwEchoReps >= IcmpBefore.stats.icmpOutStats.dwEchoReps + 1, "ICMP echo replies sent %lu -> %lu\n",
       IcmpBefore.stats.icmpOutStats.dwEchoReps, IcmpAfter.stats.icmpOutStats.dwEchoReps);
}

START_TEST(ProtocolStatistics)
{
    WSADATA Wsa;

    WSAStartup(MAKEWORD(2, 2), &Wsa);
    TestUdp();
    TestTcp();
    TestIpAndIcmp();
    WSACleanup();
}
