/*
 * PROJECT:     ReactOS MMC snap-in support library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Adapter from a menu table to IContextMenuCallback / IContextMenuCallback2
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "mmcsnapin.h"

#define MAX_MENU_TEXT 128
#define MAX_SKIPPED_SUBMENUS 32

/* The bit of CCM_INSERTIONALLOWED_* that covers an insertion point, or 0 for a point that is not one of
 * the four primary points. */
static long AllowedBitOf(LONG lInsertionPointID)
{
    switch ((ULONG)lInsertionPointID)
    {
        case CCM_INSERTIONPOINTID_PRIMARY_TOP:
            return CCM_INSERTIONALLOWED_TOP;
        case CCM_INSERTIONPOINTID_PRIMARY_NEW:
            return CCM_INSERTIONALLOWED_NEW;
        case CCM_INSERTIONPOINTID_PRIMARY_TASK:
            return CCM_INSERTIONALLOWED_TASK;
        case CCM_INSERTIONPOINTID_PRIMARY_VIEW:
            return CCM_INSERTIONALLOWED_VIEW;
    }
    return 0;
}

static BOOL IsPrimaryPoint(LONG lInsertionPointID)
{
    return ((ULONG)lInsertionPointID & CCM_INSERTIONPOINTID_MASK_SPECIAL) != 0;
}

static BOOL LoadText(HINSTANCE hInstance, UINT id, LPCWSTR pszLiteral, WCHAR *pszOut, UINT cchOut)
{
    pszOut[0] = L'\0';
    if (id)
        return hInstance && LoadStringW(hInstance, id, pszOut, cchOut) > 0;
    if (pszLiteral)
    {
        lstrcpynW(pszOut, pszLiteral, cchOut);
        return TRUE;
    }
    return TRUE;
}

HRESULT MmcAddMenuEntries(HINSTANCE hInstance, IContextMenuCallback *pCallback, const MMCMENUENTRY *pTable,
                          UINT cEntries, const long *plInsertionAllowed, UINT *pcAdded)
{
    if (pcAdded)
        *pcAdded = 0;
    if (!pCallback || (cEntries && !pTable))
        return E_INVALIDARG;

    IContextMenuCallback2 *pCallback2 = NULL;
    pCallback->QueryInterface(IID_IContextMenuCallback2, (void **)&pCallback2);

    LONG aSkipped[MAX_SKIPPED_SUBMENUS];
    UINT cSkipped = 0;
    UINT cAdded = 0;
    HRESULT hr = S_OK;

    for (UINT i = 0; i < cEntries && SUCCEEDED(hr); i++)
    {
        const MMCMENUENTRY &e = pTable[i];
        BOOL bSkip = FALSE;

        if (IsPrimaryPoint(e.lInsertionPointID))
        {
            long bit = AllowedBitOf(e.lInsertionPointID);
            /* one of the four points that the host does not allow is skipped; other special points
             * (third-party points, the root menu) are the host's business */
            if (bit && plInsertionAllowed && !(*plInsertionAllowed & bit))
                bSkip = TRUE;
        }
        else
        {
            for (UINT k = 0; k < cSkipped; k++)
            {
                if (aSkipped[k] == e.lInsertionPointID)
                    bSkip = TRUE;
            }
        }

        if (bSkip)
        {
            if ((e.fSpecialFlags & CCM_SPECIAL_SUBMENU) && cSkipped < MAX_SKIPPED_SUBMENUS)
                aSkipped[cSkipped++] = e.lCommandID;
            continue;
        }

        WCHAR szName[MAX_MENU_TEXT], szStatus[MAX_MENU_TEXT], szLang[MAX_MENU_TEXT];
        if (!(e.fSpecialFlags & CCM_SPECIAL_SEPARATOR))
        {
            if (!LoadText(hInstance, e.idName, e.pszName, szName, _countof(szName)) || !szName[0])
            {
                hr = E_INVALIDARG;
                break;
            }
        }
        else
        {
            szName[0] = L'\0';
        }
        LoadText(hInstance, e.idStatus, e.pszStatus, szStatus, _countof(szStatus));
        lstrcpynW(szLang, e.pszLanguageIndependentName ? e.pszLanguageIndependentName : szName, _countof(szLang));

        if (pCallback2)
        {
            CONTEXTMENUITEM2 item;
            ZeroMemory(&item, sizeof(item));
            item.strName = szName;
            item.strStatusBarText = szStatus;
            item.lCommandID = e.lCommandID;
            item.lInsertionPointID = e.lInsertionPointID;
            item.fFlags = e.fFlags;
            item.fSpecialFlags = e.fSpecialFlags;
            item.strLanguageIndependentName = szLang;
            hr = pCallback2->AddItem(&item);
        }
        else
        {
            CONTEXTMENUITEM item;
            ZeroMemory(&item, sizeof(item));
            item.strName = szName;
            item.strStatusBarText = szStatus;
            item.lCommandID = e.lCommandID;
            item.lInsertionPointID = e.lInsertionPointID;
            item.fFlags = e.fFlags;
            item.fSpecialFlags = e.fSpecialFlags;
            hr = pCallback->AddItem(&item);
        }

        if (SUCCEEDED(hr))
            cAdded++;
    }

    if (pCallback2)
        pCallback2->Release();
    if (pcAdded)
        *pcAdded = cAdded;
    return hr;
}

const MMCMENUENTRY *MmcFindMenuEntry(const MMCMENUENTRY *pTable, UINT cEntries, LONG lCommandID)
{
    for (UINT i = 0; i < cEntries; i++)
    {
        if (!(pTable[i].fSpecialFlags & CCM_SPECIAL_SEPARATOR) && pTable[i].lCommandID == lCommandID)
            return &pTable[i];
    }
    return NULL;
}
