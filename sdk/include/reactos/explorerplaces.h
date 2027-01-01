/*
 * PROJECT:     ReactOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Private interface of the explorer browser: folders a host adds to the navigation pane
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/* Implemented by the ExplorerBrowser object of explorerframe, used by the item dialog of comdlg32 for AddPlace. */
static const IID IID_IExplorerBrowserPlaces =
    { 0x61557622, 0xe5b5, 0x4e46, { 0xb8, 0xcc, 0x49, 0x23, 0xf2, 0x94, 0x5c, 0x54 } };

#undef INTERFACE
#define INTERFACE IExplorerBrowserPlaces
DECLARE_INTERFACE_(IExplorerBrowserPlaces, IUnknown)
{
    STDMETHOD(QueryInterface)(THIS_ REFIID riid, void **ppv) PURE;
    STDMETHOD_(ULONG, AddRef)(THIS) PURE;
    STDMETHOD_(ULONG, Release)(THIS) PURE;

    /* The folders share a node of their own in the pane: those added with FDAP_TOP first, then the others,
     * each in the order added. Fails while the browser has no navigation pane. */
    STDMETHOD(AddPlace)(THIS_ IShellItem *item, FDAP place) PURE;
};
#undef INTERFACE
