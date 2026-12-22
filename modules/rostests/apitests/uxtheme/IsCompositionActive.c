/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for IsCompositionActive in a process that loaded dwmapi.dll first
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windows.h>

typedef BOOL (WINAPI *FN_IsCompositionActive)(void);
typedef HRESULT (WINAPI *FN_DwmIsCompositionEnabled)(BOOL *);

START_TEST(IsCompositionActive)
{
    HMODULE hDwmapi, hUxtheme;
    FN_IsCompositionActive pIsCompositionActive;
    FN_DwmIsCompositionEnabled pDwmIsCompositionEnabled;
    BOOL Enabled = -1, Active;
    HRESULT hr;
    int i;

    /* dwmapi.dll is loaded before uxtheme asks for it */
    hDwmapi = LoadLibraryW(L"dwmapi.dll");
    if (!hDwmapi)
    {
        skip("dwmapi.dll not available\n");
        return;
    }
    pDwmIsCompositionEnabled = (FN_DwmIsCompositionEnabled)GetProcAddress(hDwmapi, "DwmIsCompositionEnabled");
    ok(pDwmIsCompositionEnabled != NULL, "DwmIsCompositionEnabled is not exported\n");

    hUxtheme = LoadLibraryW(L"uxtheme.dll");
    ok(hUxtheme != NULL, "LoadLibraryW(uxtheme.dll) failed: %lu\n", GetLastError());
    pIsCompositionActive = hUxtheme ? (FN_IsCompositionActive)GetProcAddress(hUxtheme, "IsCompositionActive") : NULL;
    if (!pIsCompositionActive || !pDwmIsCompositionEnabled)
    {
        skip("IsCompositionActive is not exported\n");
        FreeLibrary(hDwmapi);
        return;
    }

    hr = pDwmIsCompositionEnabled(&Enabled);
    ok(hr == S_OK, "DwmIsCompositionEnabled returned 0x%lx\n", hr);

    /* Twice: the answer does not depend on which call loaded the entry */
    for (i = 0; i < 2; i++)
    {
        Active = pIsCompositionActive();
        ok(Active == Enabled, "call %d: IsCompositionActive returned %d, DwmIsCompositionEnabled reports %d\n",
           i + 1, Active, Enabled);
    }

    FreeLibrary(hUxtheme);
    FreeLibrary(hDwmapi);
}
