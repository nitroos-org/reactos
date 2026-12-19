/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A trivial windowed control for the result pane tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/* The control's class and the private interface it answers to (our own, only used by the tests) */
extern const CLSID CLSID_HostTestOcx;
extern const IID IID_IHostTestOcx;

struct IHostTestOcx : public IUnknown
{
    /* Returns the window the control created, NULL before in-place activation */
    virtual HWND STDMETHODCALLTYPE GetControlWindow() = 0;
    /* How many times the host gave the control a new rectangle */
    virtual int STDMETHODCALLTYPE GetRectCount() = 0;
};

/* A message the control's window answers by calling this function (once), from inside the window procedure */
#define HOST_TEST_OCX_HOOK_MSG (WM_APP + 0x31)
extern void (*g_OcxMessageHook)(HWND);

/* Called (once) from inside the control's SetObjectRects, that is, when the host gave the control a new rectangle */
extern void (*g_OcxRectsHook)(void);

/* How many times the host side took the control's client site away (ATL does that when its window goes) */
extern int g_OcxSiteCleared;

#define HOST_TEST_OCX_CLASS L"MmcHostTestOcx"

BOOL RegisterHostTestOcx(DWORD *pCookie);
void RevokeHostTestOcx(DWORD *pCookie);
