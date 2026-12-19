/*
 * PROJECT:     Disk Management snap-in
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Declarations shared by the files of the snap-in
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _DMSNAPIN_H_
#define _DMSNAPIN_H_

#include <windows.h>
#include <ole2.h>
#include <mmc.h>
#include <mmcsnapin.h>

#include "dmviewapi.h"

extern HINSTANCE g_hModule;

/* the windowed control that wraps one DiskMgmtView */
HRESULT CreateDiskMgmtControl(IUnknown *pOuter, REFIID riid, void **ppv);

/* The view window of a control the console handed back to us (MMCN_INITOCX), or NULL. */
HWND ControlGetViewWindow(IUnknown *pControl);

/* the context menu of one view, shared by the scope node and the result view */
HRESULT SnapinAddMenus(HWND hView, IContextMenuCallback *pCallback, LONG *pInsertionAllowed);
HRESULT SnapinCommand(HWND hView, LONG CommandId);

#endif /* _DMSNAPIN_H_ */
