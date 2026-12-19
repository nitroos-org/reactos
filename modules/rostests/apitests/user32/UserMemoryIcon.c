/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GetIconInfo gives nothing of the system in the padding of the structure
 *
 * One child process per row (see usermemoryrow.h). The checks are "the call fails, or succeeds with consistent
 * data, and the system stays up". Nothing here asserts how Windows answers.
 */

#include "precomp.h"
#include "../include/usermemoryrow.h"
#define CHECK UM_CHECK
#define ROW_PASS UM_ROW_PASS


static int RowIconInfoPadding(void)
{
    ICONINFO ii;
    HICON hIcon;
    HBITMAP hMask, hColor;
    PBYTE p = (PBYTE)&ii;
    size_t i, From, To;

    hMask = CreateBitmap(16, 16, 1, 1, NULL);
    hColor = CreateBitmap(16, 16, 1, 32, NULL);
    CHECK(hMask && hColor);
    memset(&ii, 0, sizeof(ii));
    ii.fIcon = TRUE;
    ii.hbmMask = hMask;
    ii.hbmColor = hColor;
    hIcon = CreateIconIndirect(&ii);
    CHECK(hIcon != NULL);

    memset(&ii, 0xCC, sizeof(ii));
    CHECK(GetIconInfo(hIcon, &ii));
    From = FIELD_OFFSET(ICONINFO, yHotspot) + sizeof(ii.yHotspot);
    To = FIELD_OFFSET(ICONINFO, hbmMask);
    for (i = From; i < To; i++)
        CHECK(p[i] == 0);
    DeleteObject(ii.hbmMask);
    DeleteObject(ii.hbmColor);
    DeleteObject(hMask);
    DeleteObject(hColor);
    DestroyIcon(hIcon);
    return ROW_PASS;
}

static const USERMEMORY_ROW g_Rows[] =
{
    { "iconinfo_padding", RowIconInfoPadding },
};

USERMEMORY_MAIN(UserMemoryIcon)
