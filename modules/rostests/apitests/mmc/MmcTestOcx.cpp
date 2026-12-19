/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A trivial windowed control for the result pane tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The control does what any windowed control does on in-place activation: it asks its client site for the parent
 * window and the rectangle, creates a child window there, and moves it when it is given new rectangles.
 */

#include <apitest.h>
#include <objbase.h>
#include <ocidl.h>

#include "MmcTestOcx.h"

/* {6EFF80F5-578C-49FA-A003-111B40A23E23} and {C255A9B2-DB25-46B4-AF2A-F9DD097C6AE1}: made up for the tests */
const CLSID CLSID_HostTestOcx = { 0x6EFF80F5, 0x578C, 0x49FA, { 0xA0, 0x03, 0x11, 0x1B, 0x40, 0xA2, 0x3E, 0x23 } };
const IID IID_IHostTestOcx = { 0xC255A9B2, 0xDB25, 0x46B4, { 0xAF, 0x2A, 0xF9, 0xDD, 0x09, 0x7C, 0x6A, 0xE1 } };

void (*g_OcxMessageHook)(HWND) = NULL;
void (*g_OcxRectsHook)(void) = NULL;
int g_OcxSiteCleared = 0;

class CTestOcx : public IOleObject, public IOleInPlaceObject, public IHostTestOcx
{
    LONG m_Ref;
    IOleClientSite *m_pSite;
    IOleInPlaceSite *m_pInPlace;
    HWND m_hWnd;
    int m_RectCount;
    SIZEL m_Extent;

    static LRESULT CALLBACK WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
    {
        if (Msg == HOST_TEST_OCX_HOOK_MSG && g_OcxMessageHook)
        {
            void (*Hook)(HWND) = g_OcxMessageHook;
            g_OcxMessageHook = NULL;
            Hook(hWnd);
            return 0;
        }
        return DefWindowProcW(hWnd, Msg, wParam, lParam);
    }

    static void EnsureClass()
    {
        WNDCLASSW wc = { 0 };
        wc.lpfnWndProc = WndProc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = HOST_TEST_OCX_CLASS;
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        RegisterClassW(&wc);    /* already registered is fine */
    }

public:
    CTestOcx() : m_Ref(1), m_pSite(NULL), m_pInPlace(NULL), m_hWnd(NULL), m_RectCount(0)
    {
        m_Extent.cx = m_Extent.cy = 0;
    }

    virtual ~CTestOcx()
    {
        if (m_hWnd)
            DestroyWindow(m_hWnd);
        if (m_pInPlace)
            m_pInPlace->Release();
        if (m_pSite)
            m_pSite->Release();
    }

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        *ppv = NULL;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IOleObject))
            *ppv = static_cast<IOleObject *>(this);
        else if (IsEqualIID(riid, IID_IOleWindow) || IsEqualIID(riid, IID_IOleInPlaceObject))
            *ppv = static_cast<IOleInPlaceObject *>(this);
        else if (IsEqualIID(riid, IID_IHostTestOcx))
            *ppv = static_cast<IHostTestOcx *>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_Ref); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG r = InterlockedDecrement(&m_Ref);
        if (r == 0)
            delete this;
        return r;
    }

    /* IHostTestOcx */
    HWND STDMETHODCALLTYPE GetControlWindow() { return m_hWnd; }
    int STDMETHODCALLTYPE GetRectCount() { return m_RectCount; }

    /* IOleObject */
    STDMETHODIMP SetClientSite(IOleClientSite *pSite)
    {
        if (pSite)
            pSite->AddRef();
        if (pSite == NULL)
            g_OcxSiteCleared++;
        if (m_pSite)
            m_pSite->Release();
        m_pSite = pSite;
        return S_OK;
    }
    STDMETHODIMP GetClientSite(IOleClientSite **ppSite)
    {
        *ppSite = m_pSite;
        if (m_pSite)
            m_pSite->AddRef();
        return S_OK;
    }
    STDMETHODIMP SetHostNames(LPCOLESTR, LPCOLESTR) { return S_OK; }
    STDMETHODIMP Close(DWORD) { return InPlaceDeactivate(); }
    STDMETHODIMP SetMoniker(DWORD, IMoniker *) { return E_NOTIMPL; }
    STDMETHODIMP GetMoniker(DWORD, DWORD, IMoniker **) { return E_NOTIMPL; }
    STDMETHODIMP InitFromData(IDataObject *, BOOL, DWORD) { return E_NOTIMPL; }
    STDMETHODIMP GetClipboardData(DWORD, IDataObject **) { return E_NOTIMPL; }
    STDMETHODIMP DoVerb(LONG iVerb, LPMSG, IOleClientSite *pActiveSite, LONG, HWND, LPCRECT)
    {
        if (iVerb != OLEIVERB_INPLACEACTIVATE && iVerb != OLEIVERB_SHOW && iVerb != OLEIVERB_PRIMARY)
            return OLEOBJ_S_INVALIDVERB;

        IOleClientSite *pUse = pActiveSite ? pActiveSite : m_pSite;
        if (!pUse || m_hWnd)
            return pUse ? S_OK : E_UNEXPECTED;

        HRESULT hr = pUse->QueryInterface(IID_IOleInPlaceSite, (void **)&m_pInPlace);
        if (FAILED(hr))
            return hr;

        HWND hParent;
        hr = m_pInPlace->GetWindow(&hParent);
        if (FAILED(hr))
            return hr;

        IOleInPlaceFrame *pFrame = NULL;
        IOleInPlaceUIWindow *pDoc = NULL;
        RECT rcPos = { 0 }, rcClip = { 0 };
        OLEINPLACEFRAMEINFO Info;
        Info.cb = sizeof(Info);
        hr = m_pInPlace->GetWindowContext(&pFrame, &pDoc, &rcPos, &rcClip, &Info);
        if (pFrame)
            pFrame->Release();
        if (pDoc)
            pDoc->Release();
        if (FAILED(hr))
            return hr;

        EnsureClass();
        m_hWnd = CreateWindowExW(0, HOST_TEST_OCX_CLASS, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                 rcPos.left, rcPos.top, rcPos.right - rcPos.left, rcPos.bottom - rcPos.top,
                                 hParent, NULL, GetModuleHandleW(NULL), NULL);
        if (!m_hWnd)
            return E_FAIL;

        m_pInPlace->OnInPlaceActivate();
        return S_OK;
    }
    STDMETHODIMP EnumVerbs(IEnumOLEVERB **) { return OLE_S_USEREG; }
    STDMETHODIMP Update() { return S_OK; }
    STDMETHODIMP IsUpToDate() { return S_OK; }
    STDMETHODIMP GetUserClassID(CLSID *pClsid) { *pClsid = CLSID_HostTestOcx; return S_OK; }
    STDMETHODIMP GetUserType(DWORD, LPOLESTR *) { return OLE_S_USEREG; }
    STDMETHODIMP SetExtent(DWORD, SIZEL *pSize) { m_Extent = *pSize; return S_OK; }
    STDMETHODIMP GetExtent(DWORD, SIZEL *pSize) { *pSize = m_Extent; return S_OK; }
    STDMETHODIMP Advise(IAdviseSink *, DWORD *) { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP Unadvise(DWORD) { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP EnumAdvise(IEnumSTATDATA **) { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP GetMiscStatus(DWORD, DWORD *pStatus) { *pStatus = 0; return S_OK; }
    STDMETHODIMP SetColorScheme(LOGPALETTE *) { return E_NOTIMPL; }

    /* IOleWindow / IOleInPlaceObject */
    STDMETHODIMP GetWindow(HWND *phwnd) { *phwnd = m_hWnd; return m_hWnd ? S_OK : E_FAIL; }
    STDMETHODIMP ContextSensitiveHelp(BOOL) { return E_NOTIMPL; }
    STDMETHODIMP InPlaceDeactivate()
    {
        if (m_hWnd)
        {
            DestroyWindow(m_hWnd);
            m_hWnd = NULL;
            if (m_pInPlace)
                m_pInPlace->OnInPlaceDeactivate();
        }
        if (m_pInPlace)
        {
            m_pInPlace->Release();
            m_pInPlace = NULL;
        }
        return S_OK;
    }
    STDMETHODIMP UIDeactivate() { return S_OK; }
    STDMETHODIMP SetObjectRects(LPCRECT pPos, LPCRECT)
    {
        m_RectCount++;
        if (g_OcxRectsHook)
        {
            void (*Hook)(void) = g_OcxRectsHook;
            g_OcxRectsHook = NULL;
            Hook();
        }
        if (m_hWnd)
            MoveWindow(m_hWnd, pPos->left, pPos->top, pPos->right - pPos->left, pPos->bottom - pPos->top, TRUE);
        return S_OK;
    }
    STDMETHODIMP ReactivateAndUndo() { return E_NOTIMPL; }
};

class CTestOcxFactory : public IClassFactory
{
public:
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory))
        {
            *ppv = static_cast<IClassFactory *>(this);
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return 2; }
    STDMETHODIMP_(ULONG) Release() { return 1; }
    STDMETHODIMP CreateInstance(IUnknown *pOuter, REFIID riid, void **ppv)
    {
        *ppv = NULL;
        if (pOuter)
            return CLASS_E_NOAGGREGATION;
        CTestOcx *pOcx = new CTestOcx();
        HRESULT hr = pOcx->QueryInterface(riid, ppv);
        pOcx->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL) { return S_OK; }
};

static CTestOcxFactory g_OcxFactory;

BOOL
RegisterHostTestOcx(DWORD *pCookie)
{
    *pCookie = 0;
    return SUCCEEDED(CoRegisterClassObject(CLSID_HostTestOcx, &g_OcxFactory, CLSCTX_INPROC_SERVER,
                                           REGCLS_MULTIPLEUSE, pCookie));
}

void
RevokeHostTestOcx(DWORD *pCookie)
{
    if (*pCookie)
        CoRevokeClassObject(*pCookie);
    *pCookie = 0;
}
