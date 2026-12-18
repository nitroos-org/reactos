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

#define HOST_TEST_OCX_CLASS L"MmcHostTestOcx"

BOOL RegisterHostTestOcx(DWORD *pCookie);
void RevokeHostTestOcx(DWORD *pCookie);
