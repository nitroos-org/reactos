/*
 * PROJECT:     browseui
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A URL is an item of the Internet folder: it is not a path and not something to browse to
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/* TRUE if the item list is an item of the Internet folder (the item list of a URL) */
static inline BOOL IsInternetUrlItem(PCIDLIST_ABSOLUTE pidl)
{
    if (!pidl)
        return FALSE;
    CComPtr<IShellFolder> psf;
    if (FAILED(SHBindToParent(pidl, IID_PPV_ARG(IShellFolder, &psf), NULL)))
        return FALSE;
    CComPtr<IPersist> pPersist;
    CLSID clsid;
    return SUCCEEDED(psf->QueryInterface(IID_PPV_ARG(IPersist, &pPersist))) &&
           SUCCEEDED(pPersist->GetClassID(&clsid)) && IsEqualCLSID(clsid, CLSID_Internet);
}

/* ILCreateFromPathW as before URLs had items: NULL for text that is a URL */
static inline LPITEMIDLIST ILCreateFromPathNoUrlW(PCWSTR pszPath)
{
    LPITEMIDLIST pidl = ILCreateFromPathW(pszPath);
    if (pidl && IsInternetUrlItem(pidl))
    {
        ILFree(pidl);
        return NULL;
    }
    return pidl;
}
