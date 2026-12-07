/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Bands whose windows cannot be created fail their SetSite and close without a crash
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * When USER objects cannot be made (the desktop heap or the process's USER handle quota is used up),
 * CreateWindowEx fails. The address band then has no edit box, and the menu band has no toolbar: SetSite must
 * fail and CloseDW must still work. The test uses up the handle quota of its own process with accelerator
 * tables (they live in pool, not in the desktop heap) so that only this process is short of USER objects.
 */

#define _UNICODE
#define UNICODE
#include <apitest.h>
#include <shlobj.h>
#include <atlbase.h>
#include <tchar.h>
#include <atlcom.h>
#include <atlwin.h>
#include <shellutils.h>
#include <reactos/shlguid_undoc.h>

#define MAX_TABLES 20000

/* The window a band puts its own windows into */
class CTestDockSite : public IDockingWindowSite
{
    LONG m_cRef = 1;
    HWND m_hwnd;

public:
    CTestDockSite(HWND hwnd) : m_hwnd(hwnd) { }
    virtual ~CTestDockSite() { }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (riid == IID_IUnknown || riid == IID_IOleWindow || riid == IID_IDockingWindowSite)
        {
            *ppv = static_cast<IDockingWindowSite *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
    STDMETHODIMP_(ULONG) Release() override
    {
        ULONG ref = InterlockedDecrement(&m_cRef);
        if (!ref)
            delete this;
        return ref;
    }
    STDMETHODIMP GetWindow(HWND *phwnd) override { *phwnd = m_hwnd; return S_OK; }
    STDMETHODIMP ContextSensitiveHelp(BOOL) override { return E_NOTIMPL; }
    STDMETHODIMP GetBorderDW(IUnknown *, LPRECT prc) override { SetRectEmpty(prc); return S_OK; }
    STDMETHODIMP RequestBorderSpaceDW(IUnknown *, LPCBORDERWIDTHS) override { return S_OK; }
    STDMETHODIMP SetBorderSpaceDW(IUnknown *, LPCBORDERWIDTHS) override { return S_OK; }
};

static HACCEL g_Tables[MAX_TABLES];
static UINT g_TableCount;

/* Uses up the USER handle quota of this process; TRUE when a window can no longer be created */
static BOOL UseUpUserHandles(HWND hwndParent)
{
    /* On a 4-byte boundary: CreateAcceleratorTable refuses another alignment on ReactOS */
    static union { ACCEL Accel; ULONG Align; } Table = { { FVIRTKEY | FCONTROL, 'A', 1 } };
    HWND hwnd;

    for (g_TableCount = 0; g_TableCount < MAX_TABLES; g_TableCount++)
    {
        g_Tables[g_TableCount] = CreateAcceleratorTableW(&Table.Accel, 1);
        if (!g_Tables[g_TableCount])
            break;
    }
    hwnd = CreateWindowExW(0, L"STATIC", L"probe", WS_CHILD, 0, 0, 10, 10, hwndParent, NULL, NULL, NULL);
    if (hwnd)
    {
        DestroyWindow(hwnd);
        return FALSE;
    }
    return TRUE;
}

static void GiveBackUserHandles(void)
{
    while (g_TableCount)
        DestroyAcceleratorTable(g_Tables[--g_TableCount]);
}

static void TestAddressBand(HWND hwnd, BOOL bShort)
{
    CComPtr<IObjectWithSite> band;
    CComPtr<IDockingWindow> dock;
    CTestDockSite *site;
    HRESULT hr;

    hr = CoCreateInstance(CLSID_SH_AddressBand, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARG(IObjectWithSite, &band));
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return;
    hr = band->QueryInterface(IID_PPV_ARG(IDockingWindow, &dock));
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return;

    /* This site is no shell browser, so the edit box refuses it at its end (E_NOINTERFACE) even when the
       windows exist; without window memory SetSite fails before it makes the edit box */
    site = new CTestDockSite(hwnd);
    hr = band->SetSite(static_cast<IDockingWindowSite *>(site));
    if (bShort)
        ok(FAILED(hr), "address band: SetSite without window memory returned 0x%08lx\n", hr);
    else
        trace("address band: SetSite with window memory returned 0x%08lx\n", hr);

    /* An address band whose SetSite failed early has no edit box: closing it must not dereference one */
    hr = dock->CloseDW(0);
    ok_hr(hr, S_OK);
    band->SetSite(NULL);
    site->Release();
}

static void TestMenuBand(HWND hwnd, HMENU hMenu, BOOL bShort)
{
    CComPtr<IShellMenu> menu;
    CComPtr<IObjectWithSite> band;
    CComPtr<IDockingWindow> dock;
    CTestDockSite *site;
    HRESULT hr;

    hr = CoCreateInstance(CLSID_MenuBand, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARG(IShellMenu, &menu));
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return;
    hr = menu->Initialize(NULL, 0, ANCESTORDEFAULT, SMINIT_VERTICAL);
    ok_hr(hr, S_OK);
    hr = menu->SetMenu(hMenu, hwnd, SMSET_TOP);
    ok_hr(hr, S_OK);
    hr = menu->QueryInterface(IID_PPV_ARG(IObjectWithSite, &band));
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return;

    /* A menu band whose toolbar cannot be created fails, before anything uses the missing toolbar */
    site = new CTestDockSite(hwnd);
    hr = band->SetSite(static_cast<IDockingWindowSite *>(site));
    if (bShort)
        ok(FAILED(hr), "menu band: SetSite without window memory returned 0x%08lx\n", hr);
    else
        ok_hr(hr, S_OK);

    if (SUCCEEDED(menu->QueryInterface(IID_PPV_ARG(IDockingWindow, &dock))))
        dock->CloseDW(0);
    band->SetSite(NULL);
    site->Release();
}

START_TEST(BandWindowFailure)
{
    HWND hwnd;
    HMENU hMenu;
    BOOL bShort;

    CoInitialize(NULL);
    hwnd = CreateWindowExW(0, L"STATIC", L"BandWindowFailure", WS_OVERLAPPEDWINDOW, 0, 0, 300, 200, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed, error %lu\n", GetLastError());
    hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING, 1, L"item");
    if (!hwnd || !hMenu)
        return;

    /* Both bands work while there is room */
    TestAddressBand(hwnd, FALSE);
    TestMenuBand(hwnd, hMenu, FALSE);

    bShort = UseUpUserHandles(hwnd);
    trace("%u accelerator tables made, a window can%s be created\n", g_TableCount, bShort ? "not" : "");
    if (!bShort)
    {
        skip("the USER handle quota could not be used up\n");
    }
    else
    {
        TestMenuBand(hwnd, hMenu, TRUE);
        TestAddressBand(hwnd, TRUE);
    }
    GiveBackUserHandles();

    /* And work again afterwards */
    TestAddressBand(hwnd, FALSE);

    DestroyMenu(hMenu);
    DestroyWindow(hwnd);
    CoUninitialize();
}
