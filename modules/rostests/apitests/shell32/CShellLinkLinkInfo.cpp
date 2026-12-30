/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     IPersistStream::Load of a link with a LinkInfo block
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "shelltest.h"
#include "linkinfo.h"

START_TEST(CShellLinkLinkInfo)
{
    BYTE Link[256], Saved[1024];
    DWORD Size, SavedSize;
    HRESULT hr;
    CoInitialize(NULL);

    /* a volume with a label, and a local path */
    Size = BuildLink(Link, LINKINFO_SIZE, VOLUME_OFS, VOLUME_SIZE);
    hr = LoadLink(Link, Size, Saved, sizeof(Saved), &SavedSize);
    ok_hr(hr, S_OK);
    ok(FindBytes(Saved, SavedSize, "C:\\row\\file.txt"), "the path is not in the saved link\n");
    ok(FindBytes(Saved, SavedSize, "ROWDISK"), "the label is not in the saved link\n");

    CoUninitialize();
}
