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
    /* The same kinds behind separators, each with a file name of its own so that the list shows which got out */
    static const char *const Prefixes[] = { "/", "\\", "//", "\\\\", "\\/\\" };
    static char Behind[_countof(Prefixes) + 1][MAX_PATH];
    static const char *Names[] =
    {
        "../up1.txt", "..\\up2.txt", "sub/../../up3.txt", "sub\\..\\..\\..\\up4.txt", ".. /up5.txt", "sub/.. ./..",
        "sub/..", "\\\\srv\\share\\unc.txt", "//srv2/share/unc2.txt", "good.txt", Absolute, Drive,
        Behind[0], Behind[1], Behind[2], Behind[3], Behind[4], Behind[5],
        "/C:drive2.txt", "\\C:drive3.txt", "/1:digit.txt", "\\..\\up6.txt", "/../up7.txt"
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

    for (UINT i = 0; i < _countof(Prefixes); i++)
        sprintf(Behind[i], "%s%.*srowzip-names\\behind%u.txt", Prefixes[i],
                WideCharToMultiByte(CP_ACP, 0, Temp, -1, NULL, 0, NULL, NULL) - 1, Absolute, i);
    /* and with forward slashes throughout */
    sprintf(Behind[_countof(Prefixes)], "/%.*srowzip-names/behind-slash.txt",
            WideCharToMultiByte(CP_ACP, 0, Temp, -1, NULL, 0, NULL, NULL) - 1, Absolute);
    for (char *p = Behind[_countof(Prefixes)]; *p; p++)
        if (*p == '\\')
            *p = '/';

    CoInitialize(NULL);
    CheckExtraction(L"rowzip-names", Names, _countof(Names), Expected, _countof(Expected));
    CoUninitialize();
}
