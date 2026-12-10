/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Long CNAME chains: DnsQuery_A returns every link, gethostbyname the first 8 aliases, and a truncated
 *              answer is asked again over TCP
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10.0.19045.2006 against a name server of its own (adapter DNS server 127.0.0.1) that answers
 * the whole chain in one reply (UDP truncated to 512 bytes with TC set, TCP complete): for a chain of 1, 5, 8, 16,
 * 17 and 40 links DnsQuery_A returns the links in order and the address record, gethostbyname has min(links, 8)
 * aliases and one address, and every truncated UDP reply is followed by one TCP query.
 *
 * The test starts that name server itself (UDP and TCP on 127.0.0.1:53; the name l<K>of<N>.chn.test is the link K of
 * a chain of N, the reply holds the links K+1 .. N and the address record of the end), points the adapters to it
 * (the NameServer value of every interface, restored afterwards) and skips without the rights or a free port.
 */

#include <winsock2.h>
#include <stdio.h>
#include <windns.h>
#include <apitest.h>

#define IFACES "SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces"

static volatile LONG g_Stop, g_TcpQueries, g_UdpTruncated;
static SOCKET g_Udp = INVALID_SOCKET, g_Tcp = INVALID_SOCKET;

static int ReadName(const unsigned char *b, int len, int p, char *out)
{
    int o = 0;

    while (p < len && b[p])
    {
        int l = b[p++];

        if (p + l > len || o + l + 2 > 250)
            return -1;
        memcpy(out + o, b + p, l);
        o += l;
        p += l;
        out[o++] = '.';
    }
    out[o ? o - 1 : 0] = 0;
    return p + 1;
}

static int WriteName(unsigned char *o, const char *n)
{
    int p = 0;
    const char *s = n;

    while (*s)
    {
        const char *d = strchr(s, '.');
        int l = d ? (int)(d - s) : (int)strlen(s);

        o[p++] = (unsigned char)l;
        memcpy(o + p, s, l);
        p += l;
        s += l;
        if (d)
            s++;
    }
    o[p++] = 0;
    return p;
}

/* The reply for the query Q; the length, or -1 */
static int Answer(const unsigned char *q, int qlen, unsigned char *r, BOOL Tcp, BOOL *Truncated)
{
    char name[256], cur[64], nxt[64];
    int p = ReadName(q, qlen, 12, name), k, n, j, rp, cap = Tcp ? 60000 : 512, count = 0, qtype;

    *Truncated = FALSE;
    if (p < 0 || p + 4 > qlen)
        return -1;
    qtype = (q[p] << 8) | q[p + 1];
    memset(r, 0, 12);
    r[0] = q[0];
    r[1] = q[1];
    r[2] = 0x81 | (q[2] & 1);
    r[3] = 0x80;
    r[5] = 1;
    memcpy(r + 12, q + 12, p + 4 - 12);
    rp = p + 4;
    if (sscanf(name, "l%dof%d.chn.test", &k, &n) != 2 || k < 0 || k > n)
    {
        r[3] = 0x83;
        return rp;
    }
    if (qtype != 1)
        return rp;
    for (j = k + 1; j <= n; j++)
    {
        int l;

        sprintf(cur, "l%dof%d.chn.test", j - 1, n);
        sprintf(nxt, "l%dof%d.chn.test", j, n);
        if (rp + 2 + 10 + 80 > cap)
        {
            *Truncated = TRUE;
            break;
        }
        rp += WriteName(r + rp, cur);
        r[rp++] = 0; r[rp++] = 5; r[rp++] = 0; r[rp++] = 1; r[rp++] = 0; r[rp++] = 0; r[rp++] = 0; r[rp++] = 60;
        l = rp;
        rp += 2;
        rp += WriteName(r + rp, nxt);
        r[l] = (unsigned char)((rp - l - 2) >> 8);
        r[l + 1] = (unsigned char)(rp - l - 2);
        count++;
    }
    if (!*Truncated)
    {
        sprintf(cur, "l%dof%d.chn.test", n, n);
        rp += WriteName(r + rp, cur);
        r[rp++] = 0; r[rp++] = 1; r[rp++] = 0; r[rp++] = 1; r[rp++] = 0; r[rp++] = 0; r[rp++] = 0; r[rp++] = 60;
        r[rp++] = 0; r[rp++] = 4; r[rp++] = 192; r[rp++] = 0; r[rp++] = 2; r[rp++] = 1;
        count++;
    }
    r[6] = (unsigned char)(count >> 8);
    r[7] = (unsigned char)count;
    if (*Truncated)
        r[2] |= 2;
    return rp;
}

static DWORD WINAPI ServerThread(LPVOID Arg)
{
    static unsigned char q[1200], r[65000];
    struct sockaddr_in from;
    fd_set fs;
    struct timeval tv;
    BOOL Tc;
    int n, fl, len;

    while (!g_Stop)
    {
        FD_ZERO(&fs);
        FD_SET(g_Udp, &fs);
        FD_SET(g_Tcp, &fs);
        tv.tv_sec = 0;
        tv.tv_usec = 100000;
        if (select(0, &fs, NULL, NULL, &tv) <= 0)
            continue;
        if (FD_ISSET(g_Udp, &fs))
        {
            fl = sizeof(from);
            n = recvfrom(g_Udp, (char *)q, sizeof(q), 0, (struct sockaddr *)&from, &fl);
            if (n > 12 && (len = Answer(q, n, r, FALSE, &Tc)) > 0)
            {
                if (Tc)
                    InterlockedIncrement(&g_UdpTruncated);
                sendto(g_Udp, (char *)r, len, 0, (struct sockaddr *)&from, fl);
            }
        }
        if (FD_ISSET(g_Tcp, &fs))
        {
            SOCKET c = accept(g_Tcp, NULL, NULL);
            DWORD tmo = 2000;

            if (c == INVALID_SOCKET)
                continue;
            setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (char *)&tmo, sizeof(tmo));
            for (;;)
            {
                unsigned char lb[2];
                int got = 0, ql;

                if (recv(c, (char *)lb, 2, MSG_WAITALL) != 2)
                    break;
                ql = (lb[0] << 8) | lb[1];
                if (ql > (int)sizeof(q))
                    break;
                while (got < ql)
                {
                    n = recv(c, (char *)q + got, ql - got, 0);
                    if (n <= 0)
                        break;
                    got += n;
                }
                if (got < ql)
                    break;
                if ((len = Answer(q, ql, r + 2, TRUE, &Tc)) > 0)
                {
                    InterlockedIncrement(&g_TcpQueries);
                    r[0] = (unsigned char)(len >> 8);
                    r[1] = (unsigned char)len;
                    send(c, (char *)r, len + 2, 0);
                }
                break; /* one query per connection: the server thread serves UDP and TCP in turn */
            }
            closesocket(c);
        }
    }
    return 0;
}

typedef struct
{
    char Name[80];
    BOOL Had;
    char Old[512];
    DWORD OldLen;
} SAVED;

static void CheckCase(int N)
{
    char name[64];
    PDNS_RECORD Rec = NULL, R;
    DNS_STATUS Status;
    int Cnames = 0, As = 0, InOrder = 1, i;
    PHOSTENT He;
    int Aliases = 0;

    sprintf(name, "l0of%d.chn.test", N);
    Status = DnsQuery_A(name, DNS_TYPE_A, DNS_QUERY_BYPASS_CACHE, NULL, &Rec, NULL);
    ok(Status == ERROR_SUCCESS, "DnsQuery_A(%s): %ld\n", name, (long)Status);
    for (R = (Status == ERROR_SUCCESS) ? Rec : NULL; R; R = R->pNext)
    {
        if (R->wType == DNS_TYPE_CNAME)
        {
            char Want[64];

            Cnames++;
            sprintf(Want, "l%dof%d.chn.test", Cnames - 1, N);
            if (lstrcmpiA(R->pName, Want) != 0)
                InOrder = 0;
        }
        else if (R->wType == DNS_TYPE_A)
            As++;
    }
    ok(Cnames == N && As == 1, "DnsQuery_A(%s): %d CNAME and %d A records, expected %d and 1\n", name, Cnames, As, N);
    ok(InOrder, "DnsQuery_A(%s): the links are not in the order of the chain\n", name);
    if (Rec)
        DnsRecordListFree(Rec, DnsFreeRecordList);

    He = gethostbyname(name);
    ok(He != NULL, "gethostbyname(%s) failed: %d\n", name, WSAGetLastError());
    if (He)
    {
        for (i = 0; He->h_aliases && He->h_aliases[i]; i++)
            Aliases++;
        ok(Aliases == (N < 8 ? N : 8), "gethostbyname(%s): %d aliases, expected %d\n", name, Aliases, N < 8 ? N : 8);
        ok(He->h_addr_list && He->h_addr_list[0] && !He->h_addr_list[1], "gethostbyname(%s): not one address\n", name);
    }
}

START_TEST(DnsQueryChain)
{
    static const int Ns[] = { 1, 5, 8, 16, 17, 40 };
    WSADATA Data;
    HKEY hIf, hKey;
    SAVED *Saved = NULL;
    DWORD i, nSaved = 0, nKeys = 0, Len;
    char KeyName[256];
    struct sockaddr_in a;
    HANDLE hThread;
    LONG Tcp0;
    DWORD Tid;

    WSAStartup(MAKEWORD(2, 2), &Data);
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, IFACES, 0, KEY_READ, &hIf) != ERROR_SUCCESS)
    {
        skip("no interface keys\n");
        return;
    }

    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(53);
    a.sin_addr.s_addr = inet_addr("127.0.0.1");
    g_Udp = socket(AF_INET, SOCK_DGRAM, 0);
    g_Tcp = socket(AF_INET, SOCK_STREAM, 0);
    if (g_Udp == INVALID_SOCKET || g_Tcp == INVALID_SOCKET ||
        bind(g_Udp, (struct sockaddr *)&a, sizeof(a)) || bind(g_Tcp, (struct sockaddr *)&a, sizeof(a)) ||
        listen(g_Tcp, 5))
    {
        skip("port 53 on 127.0.0.1 is not free\n");
        goto done;
    }

    for (;;)
    {
        Len = sizeof(KeyName);
        if (RegEnumKeyExA(hIf, nKeys, KeyName, &Len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        nKeys++;
    }
    Saved = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (nKeys + 1) * sizeof(*Saved));
    for (i = 0; i < nKeys; i++)
    {
        Len = sizeof(KeyName);
        if (RegEnumKeyExA(hIf, i, KeyName, &Len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExA(hIf, KeyName, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hKey) != ERROR_SUCCESS)
            continue;
        lstrcpyA(Saved[nSaved].Name, KeyName);
        Saved[nSaved].OldLen = sizeof(Saved[nSaved].Old);
        Saved[nSaved].Had = RegQueryValueExA(hKey, "NameServer", NULL, NULL, (BYTE *)Saved[nSaved].Old,
                                             &Saved[nSaved].OldLen) == ERROR_SUCCESS;
        if (RegSetValueExA(hKey, "NameServer", 0, REG_SZ, (const BYTE *)"127.0.0.1", 10) == ERROR_SUCCESS)
            nSaved++;
        RegCloseKey(hKey);
    }
    if (!nSaved)
    {
        skip("cannot set the name server of an interface\n");
        goto done;
    }

    hThread = CreateThread(NULL, 0, ServerThread, NULL, 0, &Tid);
    Tcp0 = g_TcpQueries;
    for (i = 0; i < ARRAYSIZE(Ns); i++)
        CheckCase(Ns[i]);
    ok(g_TcpQueries > Tcp0 && g_TcpQueries - Tcp0 >= g_UdpTruncated,
       "%ld truncated UDP replies but %ld TCP queries\n", (long)g_UdpTruncated, (long)(g_TcpQueries - Tcp0));
    g_Stop = 1;
    WaitForSingleObject(hThread, 5000);
    CloseHandle(hThread);

    for (i = 0; i < nSaved; i++)
    {
        if (RegOpenKeyExA(hIf, Saved[i].Name, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS)
            continue;
        if (Saved[i].Had)
            RegSetValueExA(hKey, "NameServer", 0, REG_SZ, (const BYTE *)Saved[i].Old, Saved[i].OldLen);
        else
            RegDeleteValueA(hKey, "NameServer");
        RegCloseKey(hKey);
    }

done:
    if (Saved)
        HeapFree(GetProcessHeap(), 0, Saved);
    if (g_Udp != INVALID_SOCKET)
        closesocket(g_Udp);
    if (g_Tcp != INVALID_SOCKET)
        closesocket(g_Tcp);
    RegCloseKey(hIf);
    WSACleanup();
}
