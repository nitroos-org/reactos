/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A listener with a version resource for fwquestion_apitest fwnames: "listen PORT" listens on all
 *              interfaces on TCP PORT for 30 s. Built with four version resources (fwqdesc.rc, fwqbar.rc, and
 *              fwqnoterm.rc, fwqlong.rc whose lengths do not fit).
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include <winsock2.h>
#include <stdlib.h>
#include <string.h>

int
main(int argc, char **argv)
{
    struct sockaddr_in Address;
    WSADATA Data;
    SOCKET Socket;

    if (argc < 3 || strcmp(argv[1], "listen"))
        return 2;
    WSAStartup(MAKEWORD(2, 2), &Data);
    Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_port = htons((u_short)atoi(argv[2]));
    if (Socket == INVALID_SOCKET || bind(Socket, (struct sockaddr *)&Address, sizeof(Address)) || listen(Socket, 1))
        return 1;
    Sleep(30000);
    return 0;
}
