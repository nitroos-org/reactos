/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The DHCP client service takes the lease, the router, the name servers, the domain and the lease times from
 *              valid OFFER and ACK packets of every form: the smallest, the usual, many options, options in the file and
 *              server name fields (option overload), a packet that fills an Ethernet frame, and packets of 2000 and 4096
 *              bytes (the size of the receive buffer) that arrive as IP fragments. The packets come from a
 *              lab DHCP server that is the only host on the link of the guest (see LabLink.h); without it the row skips.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <dhcpcsdk.h>
#include <dhcpcapi.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "LabLink.h"

typedef struct
{
    const char *Scenario;
    const char *Gateway;
    const char *NameServer;
    const char *Domain;
} CELL;

static const CELL Cells[] =
{
    { "minimal",    NULL,        NULL,                                          NULL },
    { "typical",    "192.0.2.1", "192.0.2.53,192.0.2.54",                       "lab.test" },
    { "many",       "192.0.2.1", "192.0.2.53,192.0.2.54,192.0.2.55,192.0.2.56", "many.lab.test" },
    { "ovl-file",   "192.0.2.1", "192.0.2.53,192.0.2.54",                       "lab.test" },
    { "ovl-sname",  "192.0.2.1", "192.0.2.53,192.0.2.54",                       "lab.test" },
    { "ovl-both",   "192.0.2.1", "192.0.2.53,192.0.2.54",                       "lab.test" },
    { "full",       "192.0.2.1", "192.0.2.53,192.0.2.54",                       "lab.test" },
    /* datagrams of more than one frame, that arrive as IP fragments; 4096 bytes is the size of the receive buffer */
    { "big-2000",   "192.0.2.1", "192.0.2.53,192.0.2.54",                       "lab.test" },
    { "big-4096",   "192.0.2.1", "192.0.2.53,192.0.2.54",                       "lab.test" },
};

static void
CheckString(const char *Scenario, const char *What, const char *Got, const char *Want)
{
    if (Want)
        ok(!strcmp(Got, Want), "%s: %s is '%s', expected '%s'\n", Scenario, What, Got, Want);
}

static void
RunCell(const LAB_ADAPTER *Adapter, const CELL *Cell)
{
    LAB_LEASE Lease;
    DWORD ReleaseError, AcquireError, Since;
    BOOL Got;

    ok(LabScenario(Cell->Scenario), "%s: the lab server did not take the scenario\n", Cell->Scenario);
    LabClearLeaseStrings(Adapter);
    Since = (DWORD)time(NULL);
    LabCycle(Adapter, &ReleaseError, &AcquireError);
    ok(AcquireError == ERROR_SUCCESS, "%s: acquire returned %lu\n", Cell->Scenario, AcquireError);

    Got = LabWaitLease(Adapter, 20, Since, &Lease);
    ok(Got, "%s: no lease of %s within 20 seconds\n", Cell->Scenario, LAB_ADDRESS);
    if (!Got)
        return;

    CheckString(Cell->Scenario, "address", Lease.Address, LAB_ADDRESS);
    CheckString(Cell->Scenario, "mask", Lease.Mask, "255.255.255.0");
    CheckString(Cell->Scenario, "server", Lease.Server, LAB_SERVER);
    ok(Lease.Lease == 3600, "%s: lease is %lu\n", Cell->Scenario, Lease.Lease);
    ok(Lease.T1 - Lease.Obtained == 1800, "%s: renewal after %lu\n", Cell->Scenario, Lease.T1 - Lease.Obtained);
    ok(Lease.T2 - Lease.Obtained == 3150, "%s: rebinding after %lu\n", Cell->Scenario, Lease.T2 - Lease.Obtained);
    if (Cell->Gateway)
        CheckString(Cell->Scenario, "gateway", Lease.Gateway, Cell->Gateway);
    else
        ok(Lease.Gateway[0] == 0, "%s: gateway is '%s', the packet has no router\n", Cell->Scenario, Lease.Gateway);
    if (Cell->NameServer)
        CheckString(Cell->Scenario, "name servers", Lease.NameServer, Cell->NameServer);
    else
        ok(Lease.NameServer[0] == 0, "%s: name servers are '%s', the packet has none\n", Cell->Scenario, Lease.NameServer);
    if (Cell->Domain)
        CheckString(Cell->Scenario, "domain", Lease.Domain, Cell->Domain);
    else
        ok(Lease.Domain[0] == 0, "%s: domain is '%s', the packet has none\n", Cell->Scenario, Lease.Domain);
}

START_TEST(ClientPackets)
{
    LAB_ADAPTER Adapter;
    DWORD i;

    if (!LabFindAdapter(&Adapter))
    {
        skip("no adapter with an address of the lab DHCP server\n");
        return;
    }
    if (!LabScenario("typical"))
    {
        skip("the lab DHCP server does not answer\n");
        return;
    }

    for (i = 0; i < ARRAYSIZE(Cells); i++)
        RunCell(&Adapter, &Cells[i]);

    /* the lab server ends with the usual lease */
    RunCell(&Adapter, &Cells[1]);
}
