/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The guard page of a section view touched at a byte inside the page
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

VOID ViewGuardTilingRun(ULONG Offset);

START_TEST(ViewGuardTilingInterior)
{
    ViewGuardTilingRun(0x123);
    ViewGuardTilingRun(PAGE_SIZE - 1);
}
