/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     One engine at a time on a machine: the lock that every command that changes or finishes a transaction holds
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#ifndef NU_LOCK_H
#define NU_LOCK_H

#include <windef.h>
#include "nu_fs_win32.h"

typedef struct nu_lock nu_lock;

enum { NU_LOCK_OK = 0, NU_LOCK_BUSY = 1, NU_LOCK_ERROR = 2, NU_LOCK_NONE = 3 };

/* The lock is a file in the engine directory (system32\nitro\lock), opened with no sharing and held open: the one that has it open holds the
 * lock, and a program that ends releases it, so a holder that died hands the lock on (the transaction it left is finished by recovery, which the
 * next holder runs first). The file is created with a descriptor for the system and the administrators only and lives in a directory only they can
 * write in (checked before the file is touched), so a program of an ordinary user can neither hold it nor take its name. An untrusted or unreadable
 * engine directory is NU_LOCK_ERROR.
 * create = 0: a system without an engine directory has nothing to protect and nothing is created: NU_LOCK_NONE (no lock held, *out NULL).
 * create = 1: the directory is created when absent (a command that starts an update).
 * Waits at most timeout_ms for a holder to let go. */
int nu_lock_acquire(nu_w32fs *w, nu_lock **out, DWORD timeout_ms, int create);
void nu_lock_release(nu_lock *l);

#endif
