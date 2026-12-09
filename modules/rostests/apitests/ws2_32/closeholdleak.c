/*
 * PROJECT:     ws2_32.dll API tests
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     Many connections whose send window is filled and which are closed at once, the peer reading
 *              everything, resetting or closing without reading in turn, leave neither file objects nor
 *              pool of the socket driver behind
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "closehold.h"

#define ROUNDS 2000
#define SLACK_BYTES (256 * 1024)

START_TEST(closeholdleak)
{
    WSADATA WsaData;
    LONG Baseline, Took;
    LONGLONG PoolBefore, PoolAfter;
    UINT i;
    UINT Failed = 0;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }

    HoldQuiet();
    Baseline = HoldFileObjects();
    PoolBefore = HoldAfdPool(TRUE);
    HoldLiveBase = HoldLiveSockets();
    if (Baseline < 0 || PoolBefore < 0)
    {
        skip("the file objects or the pool cannot be counted\n");
        WSACleanup();
        return;
    }
    trace("baseline: %ld file objects, %ld socket blocks, socket driver pool %I64d\n", Baseline, HoldLiveBase, PoolBefore);

    for (i = 0; i < ROUNDS; i++)
    {
        SOCKET Sender, Peer;
        ULONGLONG Sent;
        int Ended, Error;
        ULONGLONG Mismatch, Got;

        if (!HoldPair(&Sender, &Peer))
        {
            Failed++;
            break;
        }
        Sent = HoldFill(Sender);
        closesocket(Sender);

        switch (i % 3)
        {
            case 0:
                Got = HoldDrain(Peer, 30, &Ended, &Error, &Mismatch);
                if (!Ended || Got != Sent || Mismatch != (ULONGLONG)-1)
                {
                    trace("round %u: read all got %I64u of %I64u, ended %d, error %d\n", i, Got, Sent, Ended, Error);
                    Failed++;
                }
                closesocket(Peer);
                break;
            case 1:
            {
                struct linger Linger = { 1, 0 };

                setsockopt(Peer, SOL_SOCKET, SO_LINGER, (char *)&Linger, sizeof(Linger));
                closesocket(Peer);
                break;
            }
            default:
                closesocket(Peer);
                break;
        }
    }
    ok(Failed == 0, "%u of the rounds did not run as expected\n", Failed);

    Took = HoldWaitFileObjects(Baseline, 60000);
    ok(Took >= 0, "after %u rounds %ld file objects and %ld socket blocks are left, baseline %ld and %ld\n", ROUNDS,
       HoldFileObjects(), HoldLiveSockets(), Baseline, HoldLiveBase);
    trace("file objects back at baseline after %ld ms\n", Took);

    Sleep(2000);
    PoolAfter = HoldAfdPool(TRUE);
    trace("socket driver pool before %I64d after %I64d\n", PoolBefore, PoolAfter);
    ok(PoolAfter - PoolBefore < SLACK_BYTES, "the pool of the socket driver grew from %I64d to %I64d\n", PoolBefore, PoolAfter);

    WSACleanup();
}
