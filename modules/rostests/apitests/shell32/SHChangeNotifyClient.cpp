/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     SHChangeNotification_Lock: the delivery ticket is copied, so that its sender cannot change what the
 *              receiver reads after the lock
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * These are the layout of the delivery ticket of ReactOS, not of Windows.
 */

#include "shelltest.h"

#define WM_DESKTOP_GET_CNOTIFY_SERVER (WM_USER + 25)
#define TICKET_MAGIC 0xDEADFACE

typedef struct
{
    DWORD dwMagic;
    LONG wEventId;
    UINT uFlags;
    DWORD dwTick;
    DWORD ibOffset1;
    DWORD ibOffset2;
} TESTTICKET;

/* A ticket of a first list (an item of 8 bytes and the terminator, 10 bytes) at ibOffset1 */
static HANDLE MakeTicket(DWORD ibOffset1, DWORD dwPID)
{
    BYTE buf[sizeof(TESTTICKET) + 10];
    TESTTICKET *p = (TESTTICKET *)buf;

    ZeroMemory(buf, sizeof(buf));
    p->dwMagic = TICKET_MAGIC;
    p->wEventId = SHCNE_UPDATEITEM;
    p->ibOffset1 = ibOffset1;
    *(USHORT *)(buf + sizeof(TESTTICKET)) = 8;
    return SHAllocShared(buf, sizeof(buf), dwPID);
}

START_TEST(SHChangeNotifyClient)
{
    DWORD dwPID = GetCurrentProcessId();
    HANDLE hTicket, hLock;
    PIDLIST_ABSOLUTE *ppidls = NULL;
    LONG lEvent = 0;
    UINT cb1, cb2;
    BYTE *pShared;
    HWND hwndShell = GetShellWindow();

    /* The layout of the ticket is the one of ReactOS: without the server window of ReactOS there is nothing to test */
    if (!hwndShell || !IsWindow((HWND)SendMessageW(hwndShell, WM_DESKTOP_GET_CNOTIFY_SERVER, TRUE, 0)))
    {
        skip("No change notification server window\n");
        return;
    }

    /* A well-formed ticket */
    hTicket = MakeTicket(sizeof(TESTTICKET), dwPID);
    ok(hTicket != NULL, "SHAllocShared failed\n");
    if (!hTicket)
        return;
    hLock = SHChangeNotification_Lock(hTicket, dwPID, &ppidls, &lEvent);
    ok(hLock != NULL, "SHChangeNotification_Lock of a well-formed ticket failed\n");
    if (hLock)
    {
        ok(lEvent == SHCNE_UPDATEITEM, "event %lx\n", lEvent);
        ok(ppidls[0] != NULL && ppidls[1] == NULL, "lists %p %p\n", ppidls[0], ppidls[1]);
        cb1 = ILGetSize(ppidls[0]);
        ok(cb1 == 10, "the first list has %u bytes\n", cb1);

        /* the sender changes the item size after the lock: what the receiver reads stays what it was */
        pShared = (BYTE *)SHLockShared(hTicket, dwPID);
        ok(pShared != NULL, "SHLockShared failed\n");
        if (pShared)
        {
            *(USHORT *)(pShared + sizeof(TESTTICKET)) = 2;
            SHUnlockShared(pShared);
        }
        cb2 = ILGetSize(ppidls[0]);
        ok(cb2 == cb1, "the first list has %u bytes after the sender changed the ticket, was %u\n", cb2, cb1);
        SHChangeNotification_Unlock(hLock);
    }
    SHFreeShared(hTicket, dwPID);

    /* A ticket whose first list starts outside the ticket is refused */
    hTicket = MakeTicket(0x1000, dwPID);
    ok(hTicket != NULL, "SHAllocShared failed\n");
    if (hTicket)
    {
        hLock = SHChangeNotification_Lock(hTicket, dwPID, &ppidls, &lEvent);
        ok(hLock == NULL, "SHChangeNotification_Lock of a ticket with a list outside it succeeded\n");
        if (hLock)
            SHChangeNotification_Unlock(hLock);
        SHFreeShared(hTicket, dwPID);
    }
}
