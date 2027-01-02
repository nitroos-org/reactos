/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Test for ChangeDisplaySettingsEx with a DEVMODE that is shorter than the current one
 *
 * A short structure gets the answer of a full one whose members beyond the short size are 0. Not measured on Windows.
 */

#include "precomp.h"

#define END_OF(field) (FIELD_OFFSET(DEVMODEW, field) + sizeof(((DEVMODEW *)0)->field))

START_TEST(ChangeDisplaySettingsSize)
{
    static const WORD Sizes[] =
    {
        0, 4, FIELD_OFFSET(DEVMODEW, dmFields), END_OF(dmFields), FIELD_OFFSET(DEVMODEW, dmBitsPerPel),
        END_OF(dmBitsPerPel), END_OF(dmPelsWidth), END_OF(dmPelsHeight), END_OF(dmDisplayFlags),
        END_OF(dmDisplayFrequency), 212, sizeof(DEVMODEW)
    };
    static const DWORD Fields[] =
    {
        DM_PELSWIDTH | DM_PELSHEIGHT,
        DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL,
        DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY,
        DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY
    };
    DWORD Rates[2], i, j, k;
    DEVMODEW Current, Short, Full;
    LONG ShortResult, FullResult;

    ZeroMemory(&Current, sizeof(Current));
    Current.dmSize = sizeof(Current);
    if (!EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &Current))
    {
        skip("No current display settings\n");
        return;
    }
    Rates[0] = Current.dmDisplayFrequency;
    Rates[1] = 97;

    for (i = 0; i < _countof(Sizes); i++)
    {
        for (j = 0; j < _countof(Fields); j++)
        {
            for (k = 0; k < _countof(Rates); k++)
            {
                ZeroMemory(&Short, sizeof(Short));
                Short.dmFields = Fields[j];
                Short.dmPelsWidth = Current.dmPelsWidth;
                Short.dmPelsHeight = Current.dmPelsHeight;
                Short.dmBitsPerPel = Current.dmBitsPerPel;
                Short.dmDisplayFrequency = Rates[k];

                /* The caller's members beyond the size are not 0 but do not count */
                ZeroMemory(&Full, sizeof(Full));
                CopyMemory(&Full, &Short, Sizes[i]);
                Full.dmSize = sizeof(Full);
                Short.dmSize = Sizes[i];

                ShortResult = ChangeDisplaySettingsExW(NULL, &Short, NULL, CDS_TEST, NULL);
                FullResult = ChangeDisplaySettingsExW(NULL, &Full, NULL, CDS_TEST, NULL);
                ok(ShortResult == FullResult, "Size %u, fields %lx, rate %lu: %ld, with the full size %ld\n",
                   Sizes[i], Fields[j], Rates[k], ShortResult, FullResult);
            }
        }
    }
}
