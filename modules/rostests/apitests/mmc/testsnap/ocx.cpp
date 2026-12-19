/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     MMC test snap-in: a trivial windowed ActiveX control for the OCX result view
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The control is as small as an in-place activated control can be: IOleObject (client site, extent, DoVerb),
 * IOleInPlaceObject (rectangles, deactivate), IPersistStreamInit (nothing to persist) and the private
 * IMmcTestControl, which a host or a test uses to check that it received the right object. It creates one
 * child window of the container's window and draws a text in it.
 */

#include "testsnap.h"

#define WM_MMCTESTCONTROL_PING  (WM_USER + 100)
#define MMCTESTCONTROL_PONG     0x4D4D43
#define CONTROL_CLASS           L"NitroMmcTestControl"

static ATOM g_ControlAtom = 0;

static LRESULT CALLBACK ControlWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
        case WM_MMCTESTCONTROL_PING:
            return MMCTESTCONTROL_PONG;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, (HBRUSH)(COLOR_INFOBK + 1));
            SetBkMode(hdc, TRANSPARENT);
            DrawTextW(hdc, L"MMC test control", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static BOOL RegisterControlClass()
{
    if (g_ControlAtom)
        return TRUE;
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ControlWndProc;
    wc.hInstance = g_hInstance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = CONTROL_CLASS;
    g_ControlAtom = RegisterClassExW(&wc);
    return g_ControlAtom != 0;
}

void UnregisterControlClass()
{
    if (g_ControlAtom)
    {
        UnregisterClassW(CONTROL_CLASS, g_hInstance);
        g_ControlAtom = 0;
    }
}

class CTestControl : public IOleObject, public IOleInPlaceObject, public IPersistStreamInit, public IMmcTestControl
{
public:
    CTestControl()
        : m_cRef(1), m_pSite(NULL), m_hwnd(NULL), m_cPings(0)
    {
        m_extent.cx = m_extent.cy = 0;
        MmcModuleAddRef();
    }
    virtual ~CTestControl()
    {
        if (m_hwnd)
            DestroyWindow(m_hwnd);
        if (m_pSite)
            m_pSite->Release();
        MmcModuleRelease();
    }

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        *ppv = NULL;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IOleObject))
            *ppv = static_cast<IOleObject *>(this);
        else if (IsEqualIID(riid, IID_IOleInPlaceObject) || IsEqualIID(riid, IID_IOleWindow))
            *ppv = static_cast<IOleInPlaceObject *>(this);
        else if (IsEqualIID(riid, IID_IPersistStreamInit) || IsEqualIID(riid, IID_IPersistStream) || IsEqualIID(riid, IID_IPersist))
            *ppv = static_cast<IPersistStreamInit *>(this);
        else if (IsEqualIID(riid, IID_IMmcTestControl))
            *ppv = static_cast<IMmcTestControl *>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_cRef); }
    STDMETHODIMP_(ULONG) Release() { LONG c = InterlockedDecrement(&m_cRef); if (!c) delete this; return c; }

    /* IMmcTestControl */
    STDMETHODIMP GetState(UINT *pcPings, HWND *phwnd)
    {
        if (!pcPings || !phwnd)
            return E_POINTER;
        if (m_hwnd && SendMessageW(m_hwnd, WM_MMCTESTCONTROL_PING, 0, 0) == MMCTESTCONTROL_PONG)
            m_cPings++;
        *pcPings = m_cPings;
        *phwnd = m_hwnd;
        return S_OK;
    }

    /* IOleObject */
    STDMETHODIMP SetClientSite(IOleClientSite *pClientSite)
    {
        CLogScope ls(0, "IOleObject::SetClientSite", Fmt("site=%s", pClientSite ? "set" : "NULL"));
        if (m_pSite)
            m_pSite->Release();
        m_pSite = pClientSite;
        if (m_pSite)
            m_pSite->AddRef();
        return ls.Done(S_OK);
    }
    STDMETHODIMP GetClientSite(IOleClientSite **ppSite)
    {
        *ppSite = m_pSite;
        if (m_pSite)
            m_pSite->AddRef();
        return S_OK;
    }
    STDMETHODIMP SetHostNames(LPCOLESTR, LPCOLESTR) { return S_OK; }
    STDMETHODIMP Close(DWORD)
    {
        CLogScope ls(0, "IOleObject::Close", CAtlStringA(""));
        if (m_hwnd)
        {
            DestroyWindow(m_hwnd);
            m_hwnd = NULL;
        }
        return ls.Done(S_OK);
    }
    STDMETHODIMP SetMoniker(DWORD, IMoniker *) { return E_NOTIMPL; }
    STDMETHODIMP GetMoniker(DWORD, DWORD, IMoniker **) { return E_NOTIMPL; }
    STDMETHODIMP InitFromData(IDataObject *, BOOL, DWORD) { return E_NOTIMPL; }
    STDMETHODIMP GetClipboardData(DWORD, IDataObject **) { return E_NOTIMPL; }

    STDMETHODIMP DoVerb(LONG iVerb, LPMSG, IOleClientSite *pActiveSite, LONG, HWND, LPCRECT)
    {
        CLogScope ls(0, "IOleObject::DoVerb", Fmt("verb=%ld", iVerb));
        if (iVerb != OLEIVERB_INPLACEACTIVATE && iVerb != OLEIVERB_SHOW && iVerb != OLEIVERB_PRIMARY &&
            iVerb != OLEIVERB_UIACTIVATE)
            return ls.Done(OLEOBJ_S_INVALIDVERB);
        return ls.Done(Activate(pActiveSite ? pActiveSite : m_pSite));
    }

    STDMETHODIMP EnumVerbs(IEnumOLEVERB **) { return OLE_S_USEREG; }
    STDMETHODIMP Update() { return S_OK; }
    STDMETHODIMP IsUpToDate() { return S_OK; }
    STDMETHODIMP GetUserClassID(CLSID *pClsid) { *pClsid = CLSID_MmcTestControl; return S_OK; }
    STDMETHODIMP GetUserType(DWORD, LPOLESTR *) { return OLE_S_USEREG; }
    STDMETHODIMP SetExtent(DWORD, SIZEL *psizel)
    {
        m_extent = *psizel;
        return S_OK;
    }
    STDMETHODIMP GetExtent(DWORD, SIZEL *psizel)
    {
        *psizel = m_extent;
        return S_OK;
    }
    STDMETHODIMP Advise(IAdviseSink *, DWORD *) { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP Unadvise(DWORD) { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP EnumAdvise(IEnumSTATDATA **) { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP GetMiscStatus(DWORD, DWORD *pdwStatus) { *pdwStatus = 0; return S_OK; }
    STDMETHODIMP SetColorScheme(LOGPALETTE *) { return E_NOTIMPL; }

    /* IOleWindow, IOleInPlaceObject */
    STDMETHODIMP GetWindow(HWND *phwnd)
    {
        *phwnd = m_hwnd;
        return m_hwnd ? S_OK : E_FAIL;
    }
    STDMETHODIMP ContextSensitiveHelp(BOOL) { return E_NOTIMPL; }
    STDMETHODIMP InPlaceDeactivate()
    {
        CLogScope ls(0, "IOleInPlaceObject::InPlaceDeactivate", CAtlStringA(""));
        if (m_hwnd)
        {
            DestroyWindow(m_hwnd);
            m_hwnd = NULL;
        }
        return ls.Done(S_OK);
    }
    STDMETHODIMP UIDeactivate() { return S_OK; }
    STDMETHODIMP SetObjectRects(LPCRECT lprcPosRect, LPCRECT)
    {
        if (m_hwnd && lprcPosRect)
            MoveWindow(m_hwnd, lprcPosRect->left, lprcPosRect->top, lprcPosRect->right - lprcPosRect->left,
                       lprcPosRect->bottom - lprcPosRect->top, TRUE);
        return S_OK;
    }
    STDMETHODIMP ReactivateAndUndo() { return E_NOTIMPL; }

    /* IPersistStreamInit */
    STDMETHODIMP GetClassID(CLSID *pClassID) { *pClassID = CLSID_MmcTestControl; return S_OK; }
    STDMETHODIMP IsDirty() { return S_FALSE; }
    STDMETHODIMP Load(LPSTREAM) { return S_OK; }
    STDMETHODIMP Save(LPSTREAM, BOOL) { return S_OK; }
    STDMETHODIMP GetSizeMax(ULARGE_INTEGER *pcb) { pcb->QuadPart = 0; return S_OK; }
    STDMETHODIMP InitNew() { return S_OK; }

private:
    HRESULT Activate(IOleClientSite *pSite)
    {
        if (m_hwnd)
            return S_OK;
        if (!pSite || !RegisterControlClass())
            return E_FAIL;

        CComPtr<IOleInPlaceSite> pInPlace;
        HRESULT hr = pSite->QueryInterface(IID_IOleInPlaceSite, (void **)&pInPlace);
        if (FAILED(hr))
            return hr;
        HWND hwndParent = NULL;
        hr = pInPlace->GetWindow(&hwndParent);
        if (FAILED(hr) || !hwndParent)
            return FAILED(hr) ? hr : E_FAIL;
        if (pInPlace->CanInPlaceActivate() != S_OK)
            return E_FAIL;
        pInPlace->OnInPlaceActivate();

        RECT rcPos = { 0, 0, 100, 100 }, rcClip = rcPos;
        CComPtr<IOleInPlaceFrame> pFrame;
        CComPtr<IOleInPlaceUIWindow> pDoc;
        OLEINPLACEFRAMEINFO info;
        info.cb = sizeof(info);
        if (SUCCEEDED(pInPlace->GetWindowContext(&pFrame, &pDoc, &rcPos, &rcClip, &info)))
        {
            /* use the rectangle the site gave */
        }
        else
        {
            GetClientRect(hwndParent, &rcPos);
        }

        m_hwnd = CreateWindowExW(0, CONTROL_CLASS, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, rcPos.left, rcPos.top,
                                 rcPos.right - rcPos.left, rcPos.bottom - rcPos.top, hwndParent, NULL, g_hInstance, NULL);
        g_Log.Note(Fmt("control window %s (parent %s, %ldx%ld)", m_hwnd ? "created" : "NOT created",
                       hwndParent ? "set" : "none", (long)(rcPos.right - rcPos.left), (long)(rcPos.bottom - rcPos.top)));
        return m_hwnd ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }

    LONG            m_cRef;
    IOleClientSite *m_pSite;
    HWND            m_hwnd;
    SIZEL           m_extent;
    UINT            m_cPings;
};

HRESULT CreateTestControl(IUnknown *pOuter, REFIID riid, void **ppv)
{
    if (pOuter)
        return CLASS_E_NOAGGREGATION;
    CTestControl *p = new CTestControl();
    if (!p)
        return E_OUTOFMEMORY;
    HRESULT hr = p->QueryInterface(riid, ppv);
    p->Release();
    return hr;
}
