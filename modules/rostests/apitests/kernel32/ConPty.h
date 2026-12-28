/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * What the pseudoconsole tests share. The functions are in ConPty.c.
 */

#pragma once

#include <ndk/pstypes.h>
#include <ndk/psfuncs.h>

#ifndef EXTENDED_STARTUPINFO_PRESENT
#define EXTENDED_STARTUPINFO_PRESENT 0x00080000
#endif

typedef HRESULT (WINAPI *CREATE_PTY)(COORD, HANDLE, HANDLE, DWORD, PVOID *);
typedef HRESULT (WINAPI *RESIZE_PTY)(PVOID, COORD);
typedef VOID (WINAPI *CLOSE_PTY)(PVOID);
typedef BOOL (WINAPI *INITIALIZE_LIST)(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD, PSIZE_T);
typedef BOOL (WINAPI *UPDATE_ATTRIBUTE)(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD_PTR,
                                        PVOID, SIZE_T, PVOID, PSIZE_T);

extern CREATE_PTY CreatePty;
extern RESIZE_PTY ResizePty;
extern CLOSE_PTY ClosePty;
extern INITIALIZE_LIST InitializeList;
extern UPDATE_ATTRIBUTE UpdateAttribute;

/* The longest wait for a text on the terminal: a busy computer takes several seconds to start a program */
#define TEXT_TIMEOUT    30000

#define WIDE_COLUMNS    80
#define WIDE_ROWS       25

BOOL LoadPtyFunctions(VOID);
VOID ConsoleSay(PCSTR Text);
BOOL WaitForText(HANDLE Output, PCSTR Expected, DWORD Timeout);
BOOL SpawnWithPty(PVOID Pty, PCWSTR CommandLine, BOOL InheritHandles, PPROCESS_INFORMATION Process);
VOID WideClearScreen(WCHAR Screen[WIDE_ROWS][WIDE_COLUMNS]);
VOID WideScreenFeed(WCHAR Screen[WIDE_ROWS][WIDE_COLUMNS], const UCHAR *Data, DWORD Size);
VOID WideCheckScreen(WCHAR Screen[WIDE_ROWS][WIDE_COLUMNS], const WCHAR *const *Expected, PCSTR Where);
