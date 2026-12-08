/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for GetProcessDEPPolicy and SetProcessDEPPolicy
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * In a 64-bit process data execution prevention is always on and permanent. SetProcessDEPPolicy fails with
 * ERROR_NOT_SUPPORTED and leaves the policy as it was. In a 32-bit process the call is not made: it would turn on
 * a permanent policy for the test process.
 */

#include "precomp.h"

START_TEST(DepPolicy)
{
    DWORD Flags = 0xdeadbeef;
    BOOL Permanent = 0xdeadbeef, Ret;
#ifdef _WIN64
    DWORD Flags2 = 0xdeadbeef;
    BOOL Permanent2 = 0xdeadbeef;
#endif

    Ret = GetProcessDEPPolicy(GetCurrentProcess(), &Flags, &Permanent);
    ok(Ret, "GetProcessDEPPolicy failed: %lu\n", GetLastError());

#ifdef _WIN64
    ok(Ret && (Flags & PROCESS_DEP_ENABLE), "flags %lx, expected DEP enabled\n", Flags);
    ok(Ret && Permanent == TRUE, "permanent %d, expected TRUE\n", Permanent);

    SetLastError(0xdeadbeef);
    Ret = SetProcessDEPPolicy(PROCESS_DEP_ENABLE);
    ok(!Ret, "SetProcessDEPPolicy succeeded in a 64-bit process\n");
    ok(GetLastError() == ERROR_NOT_SUPPORTED, "error %lu, expected %u\n", GetLastError(), ERROR_NOT_SUPPORTED);

    Ret = GetProcessDEPPolicy(GetCurrentProcess(), &Flags2, &Permanent2);
    ok(Ret, "GetProcessDEPPolicy failed: %lu\n", GetLastError());
    ok(Flags2 == Flags, "flags changed from %lx to %lx\n", Flags, Flags2);
    ok(Permanent2 == Permanent, "permanent changed from %d to %d\n", Permanent, Permanent2);
#endif
}
