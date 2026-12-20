/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The link to a lab DHCP server for the rows that send chosen DHCP replies to the client service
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

#define LAB_CONTROL_PORT    9999

#define INTERFACES_KEY  "SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\"

static BOOL WinsockUp;

static BOOL
Winsock(void)
{
    WSADATA Data;

    if (!WinsockUp && WSAStartup(MAKEWORD(2, 2), &Data) == 0)
        WinsockUp = TRUE;
    return WinsockUp;
}

BOOL
LabFindAdapter(LAB_ADAPTER *Adapter)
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
            if (Cur->DhcpEnabled && !strcmp(Cur->IpAddressList.IpAddress.String, LAB_ADDRESS))
            {
                strncpy(Adapter->Name, Cur->AdapterName, sizeof(Adapter->Name) - 1);
                Adapter->Name[sizeof(Adapter->Name) - 1] = 0;
                MultiByteToWideChar(CP_ACP, 0, Adapter->Name, -1, Adapter->WName, ARRAYSIZE(Adapter->WName));
                Adapter->Index = Cur->Index;
                Found = TRUE;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return Found;
}

static BOOL
Exchange(const char *Text, char *Answer, int AnswerSize)
{
    SOCKET s;
    struct sockaddr_in To, From;
    int FromLen = sizeof(From), Got = -1;
    DWORD Timeout = 1000;
    BOOL Yes = TRUE;
    DWORD Try;

    if (!Winsock())
        return FALSE;
    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET)
        return FALSE;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&Yes, sizeof(Yes));
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&Timeout, sizeof(Timeout));
    memset(&To, 0, sizeof(To));
    To.sin_family = AF_INET;
    To.sin_port = htons(LAB_CONTROL_PORT);
    To.sin_addr.s_addr = INADDR_BROADCAST;
    for (Try = 0; Try < 5 && Got < 0; Try++)
    {
        sendto(s, Text, (int)strlen(Text), 0, (struct sockaddr *)&To, sizeof(To));
        Got = recvfrom(s, Answer, AnswerSize - 1, 0, (struct sockaddr *)&From, &FromLen);
    }
    closesocket(s);
    if (Got < 0)
        return FALSE;
    Answer[Got] = 0;
    return TRUE;
}

BOOL
LabScenario(const char *Name)
{
    char Text[96], Answer[96], Want[96];

    _snprintf(Text, sizeof(Text) - 1, "scenario %s", Name);
    Text[sizeof(Text) - 1] = 0;
    _snprintf(Want, sizeof(Want) - 1, "ok %s", Name);
    Want[sizeof(Want) - 1] = 0;
    return Exchange(Text, Answer, sizeof(Answer)) && !strcmp(Answer, Want);
}

int
LabRequestCount(void)
{
    char Answer[96];
    int Count = -1;

    if (Exchange("stats", Answer, sizeof(Answer)) && sscanf(Answer, "ok count=%d", &Count) == 1)
        return Count;
    return -1;
}

void
LabCycle(const LAB_ADAPTER *Adapter, DWORD *ReleaseError, DWORD *AcquireError)
{
    WCHAR Name[64];

    wcscpy(Name, Adapter->WName);
    *ReleaseError = DhcpReleaseParameters(Name);
    Sleep(300);
    *AcquireError = DhcpAcquireParameters(Name);
}

BOOL
LabAddressNow(const LAB_ADAPTER *Adapter, CHAR *Address, DWORD Size)
{
    PIP_ADAPTER_INFO Info, Cur;
    ULONG Len = 0;
    BOOL Found = FALSE;

    Address[0] = 0;
    if (GetAdaptersInfo(NULL, &Len) != ERROR_BUFFER_OVERFLOW)
        return FALSE;
    Info = HeapAlloc(GetProcessHeap(), 0, Len);
    if (!Info)
        return FALSE;
    if (GetAdaptersInfo(Info, &Len) == NO_ERROR)
    {
        for (Cur = Info; Cur && !Found; Cur = Cur->Next)
        {
            if (!strcmp(Cur->AdapterName, Adapter->Name))
            {
                strncpy(Address, Cur->IpAddressList.IpAddress.String, Size - 1);
                Address[Size - 1] = 0;
                Found = TRUE;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return Found;
}

static BOOL
OpenKey(const LAB_ADAPTER *Adapter, REGSAM Access, HKEY *Key)
{
    CHAR Path[256];

    _snprintf(Path, sizeof(Path) - 1, "%s%s", INTERFACES_KEY, Adapter->Name);
    Path[sizeof(Path) - 1] = 0;
    return RegOpenKeyExA(HKEY_LOCAL_MACHINE, Path, 0, Access, Key) == ERROR_SUCCESS;
}

static void
ReadString(HKEY Key, const char *Name, CHAR *Out, DWORD Size)
{
    DWORD Type, Len = Size - 1;

    memset(Out, 0, Size);
    if (RegQueryValueExA(Key, Name, NULL, &Type, (LPBYTE)Out, &Len) != ERROR_SUCCESS || Type != REG_SZ)
        Out[0] = 0;
    Out[Size - 1] = 0;
}

static BOOL
ReadDword(HKEY Key, const char *Name, DWORD *Out)
{
    DWORD Type, Len = sizeof(*Out);

    *Out = 0;
    return RegQueryValueExA(Key, Name, NULL, &Type, (LPBYTE)Out, &Len) == ERROR_SUCCESS && Type == REG_DWORD;
}

void
LabReadLease(const LAB_ADAPTER *Adapter, LAB_LEASE *Lease)
{
    HKEY Key;
    BOOL A, B;

    memset(Lease, 0, sizeof(*Lease));
    if (!OpenKey(Adapter, KEY_READ, &Key))
        return;
    ReadString(Key, "DhcpIPAddress", Lease->Address, sizeof(Lease->Address));
    ReadString(Key, "DhcpSubnetMask", Lease->Mask, sizeof(Lease->Mask));
    ReadString(Key, "DhcpServer", Lease->Server, sizeof(Lease->Server));
    ReadString(Key, "DhcpDefaultGateway", Lease->Gateway, sizeof(Lease->Gateway));
    ReadString(Key, "DhcpNameServer", Lease->NameServer, sizeof(Lease->NameServer));
    ReadString(Key, "DhcpDomain", Lease->Domain, sizeof(Lease->Domain));
    A = ReadDword(Key, "Lease", &Lease->Lease);
    B = ReadDword(Key, "LeaseObtainedTime", &Lease->Obtained);
    ReadDword(Key, "T1", &Lease->T1);
    ReadDword(Key, "T2", &Lease->T2);
    Lease->HasLease = A && B;
    RegCloseKey(Key);
}

void
LabClearLeaseStrings(const LAB_ADAPTER *Adapter)
{
    HKEY Key;

    if (!OpenKey(Adapter, KEY_SET_VALUE, &Key))
        return;
    RegDeleteValueA(Key, "DhcpDefaultGateway");
    RegDeleteValueA(Key, "DhcpNameServer");
    RegDeleteValueA(Key, "DhcpDomain");
    RegCloseKey(Key);
}

BOOL
LabWaitLease(const LAB_ADAPTER *Adapter, DWORD Seconds, DWORD Since, LAB_LEASE *Lease)
{
    DWORD Try;
    CHAR Address[32];

    for (Try = 0; Try < Seconds * 4; Try++)
    {
        if (LabAddressNow(Adapter, Address, sizeof(Address)) && !strcmp(Address, LAB_ADDRESS))
        {
            LabReadLease(Adapter, Lease);
            if (Lease->HasLease && Lease->Obtained >= Since)
                return TRUE;
        }
        Sleep(250);
    }
    LabReadLease(Adapter, Lease);
    return FALSE;
}

BOOL
LabServiceRunning(DWORD *Pid)
{
    SC_HANDLE Manager, Service;
    SERVICE_STATUS_PROCESS Status;
    DWORD Needed;
    BOOL Running = FALSE;

    memset(&Status, 0, sizeof(Status));
    *Pid = 0;
    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!Manager)
        return FALSE;
    Service = OpenServiceW(Manager, L"Dhcp", SERVICE_QUERY_STATUS);
    if (Service)
    {
        if (QueryServiceStatusEx(Service, SC_STATUS_PROCESS_INFO, (LPBYTE)&Status, sizeof(Status), &Needed))
        {
            Running = Status.dwCurrentState == SERVICE_RUNNING;
            *Pid = Status.dwProcessId;
        }
        CloseServiceHandle(Service);
    }
    CloseServiceHandle(Manager);
    return Running;
}
