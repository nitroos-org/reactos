/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     One engine at a time on a machine: the named mutex that every command that changes or finishes a transaction holds
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#ifndef NU_LOCK_H
#define NU_LOCK_H

#include <windef.h>

typedef struct nu_lock nu_lock;

enum { NU_LOCK_OK = 0, NU_LOCK_BUSY = 1, NU_LOCK_ERROR = 2 };

/* Takes the machine-wide engine lock, waiting at most timeout_ms. The mutex is created with a descriptor for the system and the administrators
 * only, so that a program of an ordinary user can neither hold it nor squat the name; when the name exists and cannot be opened the answer is
 * NU_LOCK_ERROR, not BUSY. A holder that died (its process ended without releasing) hands the lock on: the transaction it left is finished by
 * recovery, which the next holder runs first. */
int nu_lock_acquire(nu_lock **out, DWORD timeout_ms);
void nu_lock_release(nu_lock *l);

#define NU_LOCK_NAME L"Global\\NitroUpdateEngine"

#endif
