/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The list of visual styles on the theme page of the setup wizard
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

VOID
ThemeListInit(
    _In_ HWND hListView)
{
    /* The page shows through the list */
    ListView_SetBkColor(hListView, CLR_NONE);
    ListView_SetTextBkColor(hListView, CLR_NONE);
    /* Reduce the size between the items */
    ListView_SetIconSpacing(hListView, 190, 173);
}

/*
 * The list view fills the background of a label only when it has a text background colour, and draws the
 * label of the selected, focused item in the highlight text colour either way. So the labels get the face
 * colour of the page and the text colour that goes with it; the highlight replaces both on the selected
 * item. The colours are asked for at every paint: they change with the visual style the page applies.
 */
static LRESULT
ThemeListCustomDraw(
    _Inout_ LPNMLVCUSTOMDRAW CustomDraw)
{
    switch (CustomDraw->nmcd.dwDrawStage)
    {
        case CDDS_PREPAINT:
            return CDRF_NOTIFYITEMDRAW;

        case CDDS_ITEMPREPAINT:
            CustomDraw->clrText = GetSysColor(COLOR_BTNTEXT);
            CustomDraw->clrTextBk = GetSysColor(COLOR_BTNFACE);
            return CDRF_DODEFAULT;

        default:
            return CDRF_DODEFAULT;
    }
}

/* The part of the page's dialog procedure that draws the list; returns whether it handled the notification */
BOOL
ThemeListNotify(
    _In_ HWND hwndDlg,
    _In_ LPNMHDR Header)
{
    if (Header->idFrom != IDC_THEMEPICKER || Header->code != NM_CUSTOMDRAW)
        return FALSE;

    SetWindowLongPtr(hwndDlg, DWLP_MSGRESULT, ThemeListCustomDraw((LPNMLVCUSTOMDRAW)Header));
    return TRUE;
}
