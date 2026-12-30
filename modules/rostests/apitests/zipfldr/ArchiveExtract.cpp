/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     "Extract all" of a zip with ordinary names
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include "zipwizard.h"

START_TEST(ArchiveExtract)
{
    static const char *const Names[] =
    {
        "one.txt", "sub/", "sub/two.txt", "sub/deeper/three.txt", "/rooted.txt", "a..b.txt", "..start.txt", "./dot.txt"
    };
    static const WCHAR *const Expected[] =
    {
        L"one.txt", L"sub\\two.txt", L"sub\\deeper\\three.txt", L"rooted.txt", L"a..b.txt", L"..start.txt", L"dot.txt"
    };

    CoInitialize(NULL);
    CheckExtraction(L"rowzip-plain", Names, _countof(Names), Expected, _countof(Expected));
    CoUninitialize();
}
