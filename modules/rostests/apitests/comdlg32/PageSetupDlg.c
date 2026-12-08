/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for PageSetupDlgW: paper size of the default printer, opening and closing the dialog
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winspool.h>
#include <commdlg.h>
#include <cderr.h>

static BOOL
HaveDefaultPrinter(void)
{
    WCHAR name[MAX_PATH];
    DWORD cch = ARRAYSIZE(name);

    return GetDefaultPrinterW(name, &cch);
}

static void
FreeDevHandles(PAGESETUPDLGW *psd)
{
    if (psd->hDevMode)
        GlobalFree(psd->hDevMode);
    if (psd->hDevNames)
        GlobalFree(psd->hDevNames);
    psd->hDevMode = NULL;
    psd->hDevNames = NULL;
}

static void
TestReturnDefault(void)
{
    PAGESETUPDLGW psd;
    BOOL ret;

    ZeroMemory(&psd, sizeof(psd));
    psd.lStructSize = sizeof(psd);
    psd.Flags = PSD_RETURNDEFAULT;
    SetLastError(0xdeadbeef);
    ret = PageSetupDlgW(&psd);
    ok(ret, "PageSetupDlgW(PSD_RETURNDEFAULT) failed with extended error 0x%lx\n", CommDlgExtendedError());
    if (ret)
    {
        /* Every printer has a page: the size must never come back as 0 x 0 */
        ok(psd.ptPaperSize.x > 0, "ptPaperSize.x is %ld\n", psd.ptPaperSize.x);
        ok(psd.ptPaperSize.y > 0, "ptPaperSize.y is %ld\n", psd.ptPaperSize.y);
        ok(psd.hDevMode != NULL, "hDevMode is NULL\n");
        ok(psd.hDevNames != NULL, "hDevNames is NULL\n");
    }
    FreeDevHandles(&psd);
}

static UINT_PTR CALLBACK
CloseHook(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_INITDIALOG)
    {
        PAGESETUPDLGW *psd = (PAGESETUPDLGW *)lParam;

        /* The dialog is closed as soon as it has been created: the crash was inside the creation */
        PostMessageW(hDlg, WM_COMMAND, MAKEWPARAM((psd->lCustData ? IDOK : IDCANCEL), BN_CLICKED),
                     (LPARAM)GetDlgItem(hDlg, psd->lCustData ? IDOK : IDCANCEL));
    }
    return FALSE;
}

static void
TestOpenClose(BOOL fOK, DWORD dwFlags)
{
    PAGESETUPDLGW psd;
    BOOL ret;

    ZeroMemory(&psd, sizeof(psd));
    psd.lStructSize = sizeof(psd);
    psd.Flags = PSD_ENABLEPAGESETUPHOOK | dwFlags;
    psd.lpfnPageSetupHook = CloseHook;
    psd.lCustData = fOK;
    if (dwFlags & PSD_MARGINS)
        SetRect(&psd.rtMargin, 750, 1000, 750, 1000);
    SetLastError(0xdeadbeef);
    ret = PageSetupDlgW(&psd);
    ok(ret == fOK, "flags 0x%lx, %s: PageSetupDlgW returned %d, extended error 0x%lx\n",
       dwFlags, fOK ? "OK" : "Cancel", ret, CommDlgExtendedError());
    ok(CommDlgExtendedError() == 0, "flags 0x%lx: extended error 0x%lx\n", dwFlags, CommDlgExtendedError());
    if (fOK)
    {
        ok(psd.ptPaperSize.x > 0 && psd.ptPaperSize.y > 0, "flags 0x%lx: paper size %ld x %ld\n",
           dwFlags, psd.ptPaperSize.x, psd.ptPaperSize.y);
    }
    FreeDevHandles(&psd);
}

START_TEST(PageSetupDlg)
{
    if (!HaveDefaultPrinter())
    {
        skip("No default printer\n");
        return;
    }

    TestReturnDefault();
    TestOpenClose(FALSE, 0);
    TestOpenClose(TRUE, 0);
    TestOpenClose(FALSE, PSD_MARGINS);
    TestOpenClose(TRUE, PSD_MARGINS);
}
