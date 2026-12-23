/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Rows for NtUserCallOneParam (default layout of the process): the values that are stored
 */

#include "umrows.h"

static void
row_layout_roundtrip(void)
{
    DWORD layout = 0xcccccccc;

    TEST(NtUserCallOneParam(LAYOUT_RTL, ONEPARAM_ROUTINE_SETPROCDEFLAYOUT) == TRUE);
    TEST(NtUserCallOneParam((DWORD_PTR)&layout, ONEPARAM_ROUTINE_GETPROCDEFLAYOUT) == TRUE);
    ok(layout == LAYOUT_RTL, "layout %#lx\n", layout);

    TEST(NtUserCallOneParam(LAYOUT_LTR, ONEPARAM_ROUTINE_SETPROCDEFLAYOUT) == TRUE);
    TEST(NtUserCallOneParam((DWORD_PTR)&layout, ONEPARAM_ROUTINE_GETPROCDEFLAYOUT) == TRUE);
    ok(layout == LAYOUT_LTR, "layout %#lx\n", layout);
}

static const UM_ROW rows[] =
{
    { "layout_roundtrip", row_layout_roundtrip },
};

START_TEST(NtUserUmSimpleCall)
{
    um_run_rows("NtUserUmSimpleCall", rows, ARRAYSIZE(rows));
}
