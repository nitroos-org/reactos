/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The link to a lab DHCP server for the rows that send chosen DHCP replies to the client service
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The lab server is a program of the test lab, outside the guest: it is the only host on the link of the guest's NIC. The
 * rows ask it for the form of its next OFFER and ACK with a UDP datagram "scenario NAME" (broadcast, to port 9999) and
 * start a lease cycle of the adapter with the DHCP client API. A guest without that server skips the rows.
 */

#ifndef LABLINK_H
#define LABLINK_H

#define LAB_ADDRESS     "192.0.2.50"
#define LAB_SERVER      "192.0.2.1"

typedef struct
{
    CHAR  Name[64];      /* the adapter name: its GUID in braces */
    WCHAR WName[64];
    DWORD Index;
} LAB_ADAPTER;

typedef struct
{
    CHAR  Address[32];
    CHAR  Mask[32];
    CHAR  Server[32];
    CHAR  Gateway[64];
    CHAR  NameServer[128];
    CHAR  Domain[256];
    DWORD Lease, Obtained, T1, T2;
    BOOL  HasLease;      /* Lease and Obtained were read */
} LAB_LEASE;

/* the adapter that has the address of the lab server's pool; FALSE when there is none (no lab server on the link) */
BOOL LabFindAdapter(LAB_ADAPTER *Adapter);

/* asks the lab server for a scenario; TRUE when it answered "ok" */
BOOL LabScenario(const char *Name);

/* the number of DHCP requests the lab server has seen, -1 when it does not answer */
int LabRequestCount(void);

/* the client API: release, then acquire again; the two return codes */
void LabCycle(const LAB_ADAPTER *Adapter, DWORD *ReleaseError, DWORD *AcquireError);

/* the address of the adapter now (as a string), "" when it has none */
BOOL LabAddressNow(const LAB_ADAPTER *Adapter, CHAR *Address, DWORD Size);

/* waits until the adapter has the lab pool address, and a lease obtained since Since (time_t seconds); the values of the lease */
BOOL LabWaitLease(const LAB_ADAPTER *Adapter, DWORD Seconds, DWORD Since, LAB_LEASE *Lease);

/* the lease values of the adapter key; the strings the key does not have are empty */
void LabReadLease(const LAB_ADAPTER *Adapter, LAB_LEASE *Lease);

/* removes the strings of the lease that are set from the options (gateway, name servers, domain) from the key */
void LabClearLeaseStrings(const LAB_ADAPTER *Adapter);

/* TRUE when the DHCP client service runs; Pid gets its process id */
BOOL LabServiceRunning(DWORD *Pid);

#endif
