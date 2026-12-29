/*
 * PROJECT:     ReactOS Timedate Control Panel
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Queries the NTP server
 * COPYRIGHT:   Copyright 2006 Ged Murphy <gedmurphy@gmail.com>
 */

#include "w32time.h"

#include <winsock2.h>

#define TIMEOUT 4000 /* 4 second timeout */
#define RECEIVE_ERROR_DELAY 10 /* milliseconds until the next try after a receive error */

typedef struct _INFO
{
    SOCKET Sock;
    SOCKADDR_IN myAddr;
    SOCKADDR_IN ntpAddr;
    NTPPACKET SendPacket;
    NTPPACKET RecvPacket;
} INFO, *PINFO;


static BOOL
InitConnection(PINFO pInfo,
               LPSTR lpAddress)
{
    WSADATA wsaData;
    HOSTENT *he;
    INT Ret;

    pInfo->Sock = INVALID_SOCKET;
    Ret = WSAStartup(MAKEWORD(2, 2),
                     &wsaData);
    if (Ret != 0)
        return FALSE;

    pInfo->Sock = socket(AF_INET,
                         SOCK_DGRAM,
                         0);
    if (pInfo->Sock == INVALID_SOCKET)
        return FALSE;

    /* Setup server info */
    he = gethostbyname(lpAddress);
    if (he != NULL)
    {
        /* Setup server socket info */
        ZeroMemory(&pInfo->ntpAddr, sizeof(SOCKADDR_IN));
        pInfo->ntpAddr.sin_family = AF_INET; // he->h_addrtype;
        pInfo->ntpAddr.sin_port = htons(NTPPORT);
        pInfo->ntpAddr.sin_addr = *((struct in_addr *)he->h_addr);
    }
    else
        return FALSE;

    return TRUE;
}


static VOID
DestroyConnection(PINFO pInfo)
{
    if (pInfo->Sock != INVALID_SOCKET)
        closesocket(pInfo->Sock);
    WSACleanup();
}


BOOLEAN WINAPI SystemFunction036(PVOID Buffer, ULONG Length); /* RtlGenRandom */

/* Seconds from 1 January 1601 (FILETIME) to 1 January 1900 (NTP) */
#define NTP_EPOCH_OFFSET 9435484800ULL

/* Our transmit timestamp: the current time with a random fraction, so that only the server that got the request
 * can know what to put into the originate timestamp of its answer */
static BOOL
GetTransmitTime(PTIMEPACKET ptp)
{
    FILETIME ft;
    ULARGE_INTEGER li;
    DWORD dwFraction;

    if (!SystemFunction036(&dwFraction, sizeof(dwFraction)))
        return FALSE;

    GetSystemTimeAsFileTime(&ft);
    li.LowPart = ft.dwLowDateTime;
    li.HighPart = ft.dwHighDateTime;

    ptp->dwInteger = htonl((DWORD)(li.QuadPart / 10000000 - NTP_EPOCH_OFFSET));
    ptp->dwFractional = dwFraction;
    return TRUE;
}


/* Send some data to wake the server up */
static BOOL
SendData(PINFO pInfo)
{
    TIMEPACKET tp = { 0, 0 };
    INT Ret;

    ZeroMemory(&pInfo->SendPacket, sizeof(pInfo->SendPacket));
    pInfo->SendPacket.LiVnMode = 0x1b;        /* 0x1b = 011 011 - version 3 , mode 3 (client) */
    if (!GetTransmitTime(&tp))
        return FALSE;
    pInfo->SendPacket.TransmitTimestamp = tp;

    Ret = sendto(pInfo->Sock,
                 (char *)&pInfo->SendPacket,
                 sizeof(pInfo->SendPacket),
                 0,
                 (SOCKADDR *)&pInfo->ntpAddr,
                 sizeof(SOCKADDR_IN));

    if (Ret == SOCKET_ERROR)
        return FALSE;

    return TRUE;
}


static ULONG
ReceiveData(PINFO pInfo)
{
    TIMEVAL timeVal;
    FD_SET readFDS;
    INT Ret;
    SOCKADDR_IN From;
    INT FromLength;
    DWORD dwStart = GetTickCount(), dwElapsed;

    /* Wait up to TIMEOUT millisecs for the server's answer. Datagrams that are not that answer (another sender, too
     * short, not a synchronised server, not for our request) are dropped and the wait goes on */
    while ((dwElapsed = GetTickCount() - dwStart) < TIMEOUT)
    {
        FD_ZERO(&readFDS);
        FD_SET(pInfo->Sock, &readFDS);

        timeVal.tv_sec  = (TIMEOUT - dwElapsed) / 1000;
        timeVal.tv_usec = ((TIMEOUT - dwElapsed) % 1000) * 1000;

        Ret = select(0, &readFDS, NULL, NULL, &timeVal);
        if ((Ret == SOCKET_ERROR) || (Ret == 0))
            break;

        ZeroMemory(&pInfo->RecvPacket, sizeof(pInfo->RecvPacket));
        ZeroMemory(&From, sizeof(From));
        FromLength = sizeof(From);
        Ret = recvfrom(pInfo->Sock,
                       (char *)&pInfo->RecvPacket,
                       sizeof(pInfo->RecvPacket),
                       0,
                       (SOCKADDR *)&From,
                       &FromLength);
        if (Ret == SOCKET_ERROR)
        {
            /* a datagram larger than a packet is cut to the packet and still looked at */
            if (WSAGetLastError() != WSAEMSGSIZE)
            {
                /* The answer can still come. The socket may stay readable with the same error until then */
                Sleep(RECEIVE_ERROR_DELAY);
                continue;
            }
            Ret = sizeof(pInfo->RecvPacket);
        }

        if (NtpIsValidReply(&pInfo->RecvPacket, Ret, &From, FromLength, &pInfo->ntpAddr,
                            &pInfo->SendPacket.TransmitTimestamp))
            return ntohl(pInfo->RecvPacket.TransmitTimestamp.dwInteger);
    }

    return 0;
}


ULONG
GetServerTime(LPWSTR lpAddress)
{
    PINFO pInfo;
    LPSTR lpAddr;
    DWORD dwSize = wcslen(lpAddress) + 1;
    ULONG ulTime = 0;

    pInfo = (PINFO)HeapAlloc(GetProcessHeap(),
                             HEAP_ZERO_MEMORY,
                             sizeof(INFO));
    lpAddr = (LPSTR)HeapAlloc(GetProcessHeap(),
                              0,
                              dwSize);

    if (pInfo && lpAddr)
    {
        if (WideCharToMultiByte(CP_ACP,
                                0,
                                lpAddress,
                                -1,
                                lpAddr,
                                dwSize,
                                NULL,
                                NULL))
        {
            if (InitConnection(pInfo, lpAddr))
            {
                if (SendData(pInfo))
                {
                    ulTime = ReceiveData(pInfo);
                }
            }

            DestroyConnection(pInfo);
        }
    }

    if (pInfo)
        HeapFree(GetProcessHeap(), 0, pInfo);
    if (lpAddr)
        HeapFree(GetProcessHeap(), 0, lpAddr);

    return ulTime;
}
