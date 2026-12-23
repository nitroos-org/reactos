/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A menu is removed from the messages sent while the menu code holds it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "menuheld.h"

static const HELD_ROW Rows[] =
{
    { "keyleft_uninit", FALSE, FALSE, TRUE, 0, 0, HookUninitRemoveMid, NULL },
    { "buttondown_uninit", FALSE, FALSE, FALSE, WM_LBUTTONDOWN, 0, HookUninitRemoveMid, NULL },
    { "mousemove_uninit", FALSE, FALSE, FALSE, WM_MOUSEMOVE, 0, HookUninitRemoveMid, NULL }
};

START_TEST(MenuHeld)
{
    RunTest("MenuHeld", Rows, ARRAYSIZE(Rows));
}
