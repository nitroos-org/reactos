/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows file system backend of the transaction core (see nu_fs_win32.c)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#ifndef NU_FS_WIN32_H
#define NU_FS_WIN32_H

#include <windef.h>
#include "nu_txn.h"

typedef struct nu_w32fs nu_w32fs;

/* Refused (NU_E_FS) in a process that runs under WoW64: the system rewrites the system directory there. A native 64-bit program does the work. */
/* sysdir: the directory the release paths are relative to (e.g. C:\Windows). It is opened without following a reparse point; refused if it is one. */
int nu_fs_win32_open(const WCHAR *sysdir, nu_w32fs **fs, nu_fs **iface);
/* the same for a directory given as a native NT path (for the program that runs before the Win32 subsystem exists: L"\\SystemRoot"). The block size is
 * not available then (nothing to ask), so apply is refused on such a handle; recovery does not need it. */
int nu_fs_win32_open_nt(const WCHAR *ntpath, nu_w32fs **fs, nu_fs **iface);
void nu_fs_win32_close(nu_w32fs *fs);

/* the NTSTATUS behind the most recent failure of a backend call (not counting "not found"); 0 when there was none. For the log line of a refusal. */
LONG nu_fs_win32_last_status(void);

#endif
