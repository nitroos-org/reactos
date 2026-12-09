/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS System Libraries
 * FILE:            dll/win32/kernel32/include/console.h
 * PURPOSE:         Console API Client Definitions
 * PROGRAMMERS:     Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

#pragma once

/* CONSTANTS ******************************************************************/

#define HANDLE_DETACHED_PROCESS     (HANDLE)-1
#define HANDLE_CREATE_NEW_CONSOLE   (HANDLE)-2
#define HANDLE_CREATE_NO_WINDOW     (HANDLE)-3


/* FUNCTION PROTOTYPES ********************************************************/

BOOLEAN
WINAPI
ConDllInitialize(IN ULONG Reason,
                 IN PWSTR SessionDir);

VOID
InitializeCtrlHandling(VOID);

DWORD
WINAPI
ConsoleControlDispatcher(IN LPVOID lpThreadParameter);

LPTHREAD_START_ROUTINE
ConsoleGetCtrlRoutine(VOID);

DWORD
WINAPI
PropDialogHandler(IN LPVOID lpThreadParameter);

BOOL WINAPI
GetConsoleHandleInformation(IN HANDLE hHandle,
                            OUT LPDWORD lpdwFlags);

BOOL WINAPI
SetConsoleHandleInformation(IN HANDLE hHandle,
                            IN DWORD dwMask,
                            IN DWORD dwFlags);

HANDLE
TranslateStdHandle(HANDLE hHandle);

VOID
SetTEBLangID(VOID);

VOID
SetUpConsoleInfo(IN BOOLEAN CaptureTitle,
                 IN OUT LPDWORD pTitleLength,
                 IN OUT LPWSTR* lpTitle OPTIONAL,
                 IN OUT LPDWORD pDesktopLength,
                 IN OUT LPWSTR* lpDesktop OPTIONAL,
                 IN OUT PCONSOLE_START_INFO ConsoleStartInfo);

VOID
SetUpHandles(IN PCONSOLE_START_INFO ConsoleStartInfo);

VOID
InitExeName(VOID);

VOID
SetUpAppName(IN BOOLEAN CaptureStrings,
             IN OUT LPDWORD CurDirLength,
             IN OUT LPWSTR* CurDir,
             IN OUT LPDWORD AppNameLength,
             IN OUT LPWSTR* AppName);

USHORT
GetCurrentExeName(OUT PWCHAR ExeName,
                  IN USHORT BufferSize);

LPCWSTR
IntCheckForConsoleFileName(IN LPCWSTR pszName,
                           IN DWORD dwDesiredAccess);

/* Consoles served through \Device\ConDrv (condrv.c) */
extern BOOLEAN ConDrvAttached;

BOOLEAN
ConDrvIsConsoleFile(_In_opt_ HANDLE Handle);

NTSTATUS
ConDrvConnect(_In_ HANDLE Reference,
              _In_ BOOLEAN IsConsoleApp);

HANDLE
ConDrvCreateChildReference(VOID);

NTSTATUS
NTAPI
ConsoleCallServer(_Inout_ PCSR_API_MESSAGE ApiMessage,
                  _Inout_opt_ PCSR_CAPTURE_BUFFER CaptureBuffer,
                  _In_ CSR_API_NUMBER ApiNumber,
                  _In_ ULONG DataLength);

/* EOF */
