/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Items of a tracked menu changed from the messages to its owner: the system stays up and no object is left
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "menuitemcallback.h"

static const char *const Rows[] =
{
    "initpopup_destroysub",
    "uninitpopup_destroysub",
    "drawitem_destroysub",
    "measureitem_destroysub",
    "menuselect_destroysub"
};

START_TEST(MenuItemCallback)
{
    RunTest("MenuItemCallback", Rows, ARRAYSIZE(Rows), NULL, 0, NULL);
}
