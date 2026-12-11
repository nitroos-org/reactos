/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     KeDetachStress: data shared by the user-mode and the kernel-mode part
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#pragma once

/*
 * Mode 0: stress for Seconds. Modes 1-4 each make one detach meet an APC that cannot be delivered there (a row that is
 * expected to stop the system or to hang, never run in a normal test pass):
 *  1  critical region at APC_LEVEL, special kernel APC pending
 *  2  guarded region at PASSIVE_LEVEL, special kernel APC pending
 *  3  critical region at PASSIVE_LEVEL, normal kernel APC pending
 *  4  APC_LEVEL without a region, special kernel APC pending
 */
typedef struct _KE_DETACH_STRESS_DATA
{
    ULONG Seconds;
    ULONG Mode;
} KE_DETACH_STRESS_DATA, *PKE_DETACH_STRESS_DATA;
