/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     IOCTL_AFD_EVENT_SELECT input sizes: no input, and inputs shorter than AFD_EVENT_SELECT_INFO, are refused;
 *              the full structure, and a longer input that starts with it, select the event
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The statuses (STATUS_INVALID_PARAMETER without an input, STATUS_BUFFER_TOO_SMALL for a short one) are this
 * driver's, the same for 32-bit and 64-bit processes; Windows is not measured.
 */

#include "precomp.h"

static NTSTATUS EsIoctl(SOCKET S, PVOID In, ULONG InLen)
{
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE Done;

    Status = NtCreateEvent(&Done, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;
    Iosb.Status = STATUS_PENDING;
    Status = NtDeviceIoControlFile((HANDLE)S, Done, NULL, NULL, &Iosb, IOCTL_AFD_EVENT_SELECT, In, InLen, NULL, 0);
    if (Status == STATUS_PENDING)
    {
        NtWaitForSingleObject(Done, FALSE, NULL);
        Status = Iosb.Status;
    }
    NtClose(Done);
    return Status;
}

/* A datagram to the socket itself signals the selected event (receive) */
static BOOL Signals(SOCKET S, const struct sockaddr_in *Self, HANDLE Event)
{
    char Byte = 'x', Sink[4];
    BOOL Signalled;

    ResetEvent(Event);
    if (sendto(S, &Byte, 1, 0, (const struct sockaddr *)Self, sizeof(*Self)) != 1)
        return FALSE;
    Signalled = WaitForSingleObject(Event, 5000) == WAIT_OBJECT_0;
    recv(S, Sink, sizeof(Sink), 0);
    return Signalled;
}

START_TEST(eventselectsize)
{
    static const ULONG Short[] = { 1, sizeof(ULONG), sizeof(AFD_EVENT_SELECT_INFO) - 1 };
    UCHAR Long[sizeof(AFD_EVENT_SELECT_INFO) + 64];
    AFD_EVENT_SELECT_INFO Info;
    struct sockaddr_in Self;
    int Len = sizeof(Self);
    WSADATA Wsa;
    HANDLE Event;
    NTSTATUS Status;
    SOCKET S;
    ULONG i;

    if (WSAStartup(MAKEWORD(2, 2), &Wsa) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }
    Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    S = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(S != INVALID_SOCKET && Event != NULL, "socket: %d\n", WSAGetLastError());
    if (S == INVALID_SOCKET || !Event)
        goto Done;
    RtlZeroMemory(&Self, sizeof(Self));
    Self.sin_family = AF_INET;
    Self.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(S, (struct sockaddr *)&Self, sizeof(Self)) != 0 || getsockname(S, (struct sockaddr *)&Self, &Len) != 0)
    {
        ok(0, "bind/getsockname: %d\n", WSAGetLastError());
        goto Done;
    }

    /* no input */
    Status = EsIoctl(S, NULL, 0);
    ok(Status == STATUS_INVALID_PARAMETER, "no input: 0x%lx\n", Status);

    /* inputs shorter than the structure, whatever they hold */
    Info.EventObject = Event;
    Info.Events = AFD_EVENT_RECEIVE;
    for (i = 0; i < ARRAYSIZE(Short); i++)
    {
        Status = EsIoctl(S, &Info, Short[i]);
        ok(Status == STATUS_BUFFER_TOO_SMALL, "input of %lu bytes: 0x%lx\n", Short[i], Status);
    }

    /* the structure: the event is selected and signalled */
    Status = EsIoctl(S, &Info, sizeof(Info));
    ok(Status == STATUS_SUCCESS, "full input: 0x%lx\n", Status);
    ok(Signals(S, &Self, Event), "full input: the event was not signalled\n");

    /* deselect, then a longer input that starts with the structure */
    RtlZeroMemory(&Info, sizeof(Info));
    Status = EsIoctl(S, &Info, sizeof(Info));
    ok(Status == STATUS_SUCCESS, "deselect: 0x%lx\n", Status);
    memset(Long, 0x5A, sizeof(Long));
    Info.EventObject = Event;
    Info.Events = AFD_EVENT_RECEIVE;
    memcpy(Long, &Info, sizeof(Info));
    Status = EsIoctl(S, Long, sizeof(Long));
    ok(Status == STATUS_SUCCESS, "longer input: 0x%lx\n", Status);
    ok(Signals(S, &Self, Event), "longer input: the event was not signalled\n");

    /* the socket API on top of it still works */
    ok(WSAEventSelect(S, Event, FD_READ) == 0, "WSAEventSelect: %d\n", WSAGetLastError());
    ok(Signals(S, &Self, Event), "WSAEventSelect: the event was not signalled\n");
    WSAEventSelect(S, NULL, 0);

Done:
    if (S != INVALID_SOCKET)
        closesocket(S);
    if (Event)
        CloseHandle(Event);
    WSACleanup();
}
