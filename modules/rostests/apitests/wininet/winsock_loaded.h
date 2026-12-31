/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Winsock for the tests of this module, loaded when a test asks for it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/* InternetOpen checks that ws2_32 is not loaded when the program starts, so the program does not import it */

static int (WINAPI *pWSAStartup)(WORD, LPWSADATA);
static int (WINAPI *pWSACleanup)(void);
static int (WINAPI *pWSAGetLastError)(void);
static SOCKET (WINAPI *psocket)(int, int, int);
static int (WINAPI *pbind)(SOCKET, const struct sockaddr *, int);
static int (WINAPI *plisten)(SOCKET, int);
static SOCKET (WINAPI *paccept)(SOCKET, struct sockaddr *, int *);
static int (WINAPI *precv)(SOCKET, char *, int, int);
static int (WINAPI *psend)(SOCKET, const char *, int, int);
static int (WINAPI *pshutdown)(SOCKET, int);
static int (WINAPI *pclosesocket)(SOCKET);
static int (WINAPI *pgetsockname)(SOCKET, struct sockaddr *, int *);
static u_long (WINAPI *phtonl)(u_long);
static u_short (WINAPI *pntohs)(u_short);

static BOOL LoadWinsock(void)
{
    HMODULE Module = LoadLibraryW(L"ws2_32.dll");

#define GET_WS(name) if (!(p##name = (void *)GetProcAddress(Module, #name))) return FALSE
    GET_WS(WSAStartup);
    GET_WS(WSACleanup);
    GET_WS(WSAGetLastError);
    GET_WS(socket);
    GET_WS(bind);
    GET_WS(listen);
    GET_WS(accept);
    GET_WS(recv);
    GET_WS(send);
    GET_WS(shutdown);
    GET_WS(closesocket);
    GET_WS(getsockname);
    GET_WS(htonl);
    GET_WS(ntohs);
#undef GET_WS
    return TRUE;
}

#define WSAStartup pWSAStartup
#define WSACleanup pWSACleanup
#define WSAGetLastError pWSAGetLastError
#define socket psocket
#define bind pbind
#define listen plisten
#define accept paccept
#define recv precv
#define send psend
#define shutdown pshutdown
#define closesocket pclosesocket
#define getsockname pgetsockname
#define htonl phtonl
#define ntohs pntohs
