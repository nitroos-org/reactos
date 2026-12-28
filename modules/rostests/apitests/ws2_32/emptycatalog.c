/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for a process that starts Winsock before any protocol or name space is installed
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "ws2_32.h"
#include <winreg.h>
#include <shlwapi.h>

/* The headers do not have it */
LONG WINAPI RegOverridePredefKey(HKEY Key, HKEY NewKey);

/*
 * A service process can call WSAStartup before TCP/IP is installed (the first start of a live CD). Its catalogs are
 * empty then, and sockets have to work in it once the catalogs are filled.
 * HKEY_LOCAL_MACHINE of this process points to a key of the test while WSAStartup runs, so ws2_32 makes its two empty
 * catalogs there. The Winsock configuration of the machine is only read: nothing is left behind for another process,
 * however this one ends.
 */

#define TEST_ROOT   L"Software\\ws2_32_apitest_emptycatalog"
#define PARAMETERS  L"SYSTEM\\CurrentControlSet\\Services\\WinSock2\\Parameters"
#define SERIAL      L"Serial_Access_Num"

static const PCWSTR CatalogNames[2] = { L"Protocol_Catalog9", L"NameSpace_Catalog5" };

static void Test_Use(BOOL Filled)
{
    SOCKET Socket;
    DWORD Length = 0;
    INT Ret;

    SetLastError(0xdeadbeef);
    Socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (Filled)
        ok(Socket != INVALID_SOCKET, "socket failed with %d\n", WSAGetLastError());
    else
        ok(Socket == INVALID_SOCKET, "socket worked with an empty catalog\n");
    if (Socket != INVALID_SOCKET)
        closesocket(Socket);

    SetLastError(0xdeadbeef);
    Ret = WSAEnumNameSpaceProvidersW(&Length, NULL);
    if (Filled)
    {
        ok(Ret == SOCKET_ERROR && WSAGetLastError() == WSAEFAULT && Length != 0,
           "name spaces: %d, error %d, length %lu\n", Ret, WSAGetLastError(), Length);
    }
    else
    {
        ok(Length == 0, "name spaces with an empty catalog: length %lu\n", Length);
    }
}

/* Fills an empty catalog with the entries of the machine's. The serial number stays the one ws2_32 gave it */
static void Fill_Catalog(HKEY Machine, HKEY Test, PCWSTR Name)
{
    HKEY Key;
    DWORD Serial = 0, Size = sizeof(Serial);
    LONG Error;

    Error = RegOpenKeyExW(Test, Name, 0, KEY_ALL_ACCESS, &Key);
    ok(Error == ERROR_SUCCESS, "%S was not made: %ld\n", Name, Error);
    if (Error != ERROR_SUCCESS)
        return;

    Error = RegQueryValueExW(Key, SERIAL, NULL, NULL, (BYTE *)&Serial, &Size);
    ok(Error == ERROR_SUCCESS, "Serial number of %S: %ld\n", Name, Error);
    Error = SHCopyKeyW(Machine, Name, Key, 0);
    ok(Error == ERROR_SUCCESS, "Copy of %S: %ld\n", Name, Error);
    Error = RegSetValueExW(Key, SERIAL, 0, REG_DWORD, (const BYTE *)&Serial, sizeof(Serial));
    ok(Error == ERROR_SUCCESS, "Serial number of %S: %ld\n", Name, Error);
    RegCloseKey(Key);
}

START_TEST(emptycatalog)
{
    WSADATA WsaData;
    HKEY Machine, Root, Test;
    LONG Error;
    INT Startup;

    if (!is_reactos())
    {
        skip("Not measured on Windows\n");
        return;
    }

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, PARAMETERS, 0, KEY_READ, &Machine);
    ok(Error == ERROR_SUCCESS, "Winsock parameters: %ld\n", Error);
    if (Error != ERROR_SUCCESS)
        return;

    SHDeleteKeyW(HKEY_CURRENT_USER, TEST_ROOT);
    Error = RegCreateKeyExW(HKEY_CURRENT_USER, TEST_ROOT, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Root, NULL);
    ok(Error == ERROR_SUCCESS, "Test key: %ld\n", Error);
    if (Error != ERROR_SUCCESS)
    {
        RegCloseKey(Machine);
        return;
    }

    /* The end of the override closes Root */
    Error = RegOverridePredefKey(HKEY_LOCAL_MACHINE, Root);
    ok(Error == ERROR_SUCCESS, "RegOverridePredefKey: %ld\n", Error);
    if (Error == ERROR_SUCCESS)
    {
        Startup = WSAStartup(MAKEWORD(2, 2), &WsaData);
        Error = RegOverridePredefKey(HKEY_LOCAL_MACHINE, NULL);
        ok(Error == ERROR_SUCCESS, "RegOverridePredefKey(NULL): %ld\n", Error);
        ok(Startup == 0, "WSAStartup returned %d\n", Startup);

        Error = RegOpenKeyExW(HKEY_CURRENT_USER, TEST_ROOT L"\\" PARAMETERS, 0, KEY_ALL_ACCESS, &Test);
        ok(Error == ERROR_SUCCESS, "The catalogs are not in the test key: %ld\n", Error);
        if (Startup == 0 && Error == ERROR_SUCCESS)
        {
            Test_Use(FALSE);

            /* Now the protocols and the name spaces are installed */
            Fill_Catalog(Machine, Test, CatalogNames[0]);
            Fill_Catalog(Machine, Test, CatalogNames[1]);
            Test_Use(TRUE);
        }
        if (Error == ERROR_SUCCESS)
            RegCloseKey(Test);
        if (Startup == 0)
            WSACleanup();
    }

    SHDeleteKeyW(HKEY_CURRENT_USER, TEST_ROOT);
    RegCloseKey(Machine);
}
