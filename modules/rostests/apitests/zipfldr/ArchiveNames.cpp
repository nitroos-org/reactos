/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     "Extract all" writes nothing outside the chosen folder
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include "zipwizard.h"

START_TEST(ArchiveNames)
{
    static char Absolute[MAX_PATH], Drive[] = "C:drive.txt";
    static const char *Names[] =
    {
        "../up1.txt", "..\\up2.txt", "sub/../../up3.txt", "sub\\..\\..\\..\\up4.txt", ".. /up5.txt", "sub/.. ./..",
        "sub/..", "\\\\srv\\share\\unc.txt", "//srv2/share/unc2.txt", "good.txt", Absolute, Drive
    };
    static const WCHAR *const Expected[] =
    {
        L"good.txt", L"srv\\share\\unc.txt", L"srv2\\share\\unc2.txt"
    };
    WCHAR Temp[MAX_PATH];

    /* an absolute name inside the folder of this test */
    GetTempPathW(MAX_PATH, Temp);
    WideCharToMultiByte(CP_ACP, 0, Temp, -1, Absolute, MAX_PATH, NULL, NULL);
    strcat(Absolute, "rowzip-names\\absolute.txt");

    CoInitialize(NULL);
    CheckExtraction(L"rowzip-names", Names, _countof(Names), Expected, _countof(Expected));
    CoUninitialize();
}
