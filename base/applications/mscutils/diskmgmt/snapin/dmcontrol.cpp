/*
 * PROJECT:     Disk Management snap-in
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The windowed control that shows a DiskMgmtView inside a container (the console result pane)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <ole2.h>
#include <olectl.h>
#include <mmc.h>

#include "dmsnapin.h"
#include "dmguids.h"

#define CONTROL_VIEW_ID     1

class CDiskMgmtCtl final :
    public IOleObject,
    public IOleInPlaceObject,
    public IOleInPlaceActiveObject,
    public IOleControl,
    public IPersistStreamInit
{
    LONG m_Ref;
    IOleClientSite *m_pSite;
    IOleInPlaceSite *m_pInPlaceSite;
    HWND m_hView;
    SIZEL m_Extent;             /* in HIMETRIC */
    BOOL m_Dirty;

    static LONG PixelsToHimetric(int Pixels, int Axis)
    {
        HDC hdc = GetDC(NULL);
        int Dpi = GetDeviceCaps(hdc, Axis);

        ReleaseDC(NULL, hdc);
        return MulDiv(Pixels, 2540, Dpi ? Dpi : 96);
    }

    void Place(const RECT *prc)
    {
        if (m_hView && prc)
            MoveWindow(m_hView, prc->left, prc->top, prc->right - prc->left, prc->bottom - prc->top, TRUE);
    }

    HRESULT Activate(HWND hParentFallback, const RECT *prcFallback)
    {
        RECT rc = { 0, 0, 0, 0 };
        HWND hParent = NULL;

        if (m_hView)
            return S_OK;
        if (prcFallback)
            rc = *prcFallback;

        if (m_pSite && !m_pInPlaceSite)
            m_pSite->QueryInterface(IID_IOleInPlaceSite, (void **)&m_pInPlaceSite);
        if (m_pInPlaceSite)
        {
            IOleInPlaceFrame *pFrame = NULL;
            IOleInPlaceUIWindow *pDoc = NULL;
            RECT rcClip;
            OLEINPLACEFRAMEINFO Info;
            RECT rcPos;

            Info.cb = sizeof(Info);
            if (m_pInPlaceSite->CanInPlaceActivate() != S_OK)
                return OLE_E_CANT_BINDTOSOURCE;
            if (FAILED(m_pInPlaceSite->GetWindow(&hParent)))
                hParent = NULL;
            if (SUCCEEDED(m_pInPlaceSite->GetWindowContext(&pFrame, &pDoc, &rcPos, &rcClip, &Info)))
                rc = rcPos;
            if (pFrame)
                pFrame->Release();
            if (pDoc)
                pDoc->Release();
        }
        if (hParent == NULL)
            hParent = hParentFallback;
        if (hParent == NULL)
            return E_FAIL;

        /* only now, in the process that hosts the control: never in DllMain */
        if (!DmUiInit(g_hModule))
            return E_FAIL;
        if (m_pInPlaceSite)
            m_pInPlaceSite->OnInPlaceActivate();
        m_hView = DmViewCreate(hParent, CONTROL_VIEW_ID);
        if (m_hView == NULL)
            return HRESULT_FROM_WIN32(GetLastError());
        Place(&rc);
        DmViewRefresh(m_hView);
        return S_OK;
    }

    void Deactivate()
    {
        if (m_hView)
        {
            DestroyWindow(m_hView);
            m_hView = NULL;
            if (m_pInPlaceSite)
                m_pInPlaceSite->OnInPlaceDeactivate();
        }
    }

public:
    CDiskMgmtCtl() : m_Ref(1), m_pSite(NULL), m_pInPlaceSite(NULL), m_hView(NULL), m_Dirty(FALSE)
    {
        m_Extent.cx = PixelsToHimetric(640, LOGPIXELSX);
        m_Extent.cy = PixelsToHimetric(480, LOGPIXELSY);
        MmcModuleAddRef();
    }
    ~CDiskMgmtCtl()
    {
        Deactivate();
        if (m_pInPlaceSite)
            m_pInPlaceSite->Release();
        if (m_pSite)
            m_pSite->Release();
        MmcModuleRelease();
    }

    HWND View() { return m_hView; }

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IOleObject)
            *ppv = static_cast<IOleObject *>(this);
        else if (riid == IID_IOleWindow || riid == IID_IOleInPlaceObject)
            *ppv = static_cast<IOleInPlaceObject *>(this);
        else if (riid == IID_IOleInPlaceActiveObject)
            *ppv = static_cast<IOleInPlaceActiveObject *>(this);
        else if (riid == IID_IOleControl)
            *ppv = static_cast<IOleControl *>(this);
        else if (riid == IID_IPersist || riid == IID_IPersistStreamInit || riid == IID_IPersistStream)
            *ppv = static_cast<IPersistStreamInit *>(this);
        else
        {
            *ppv = NULL;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_Ref); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG Ref = InterlockedDecrement(&m_Ref);
        if (Ref == 0)
            delete this;
        return Ref;
    }

    /* IOleObject */
    STDMETHODIMP SetClientSite(IOleClientSite *pSite)
    {
        if (m_pInPlaceSite)
        {
            m_pInPlaceSite->Release();
            m_pInPlaceSite = NULL;
        }
        if (pSite)
            pSite->AddRef();
        if (m_pSite)
            m_pSite->Release();
        m_pSite = pSite;
        return S_OK;
    }
    STDMETHODIMP GetClientSite(IOleClientSite **ppSite)
    {
        if (ppSite == NULL)
            return E_POINTER;
        *ppSite = m_pSite;
        if (m_pSite)
            m_pSite->AddRef();
        return S_OK;
    }
    STDMETHODIMP SetHostNames(LPCOLESTR, LPCOLESTR) { return S_OK; }
    STDMETHODIMP Close(DWORD)
    {
        Deactivate();
        return S_OK;
    }
    STDMETHODIMP SetMoniker(DWORD, IMoniker *) { return E_NOTIMPL; }
    STDMETHODIMP GetMoniker(DWORD, DWORD, IMoniker **) { return E_NOTIMPL; }
    STDMETHODIMP InitFromData(IDataObject *, BOOL, DWORD) { return E_NOTIMPL; }
    STDMETHODIMP GetClipboardData(DWORD, IDataObject **) { return E_NOTIMPL; }
    STDMETHODIMP DoVerb(LONG Verb, LPMSG, IOleClientSite *, LONG, HWND hParent, LPCRECT prc)
    {
        switch (Verb)
        {
            case OLEIVERB_PRIMARY:
            case OLEIVERB_SHOW:
            case OLEIVERB_INPLACEACTIVATE:
            case OLEIVERB_UIACTIVATE:
                return Activate(hParent, prc);
            case OLEIVERB_HIDE:
                if (m_hView)
                    ShowWindow(m_hView, SW_HIDE);
                return S_OK;
            default:
                return OLEOBJ_S_INVALIDVERB;
        }
    }
    STDMETHODIMP EnumVerbs(IEnumOLEVERB **ppEnum)
    {
        return OleRegEnumVerbs(CLSID_DiskMgmtControl, ppEnum);
    }
    STDMETHODIMP Update() { return S_OK; }
    STDMETHODIMP IsUpToDate() { return S_OK; }
    STDMETHODIMP GetUserClassID(CLSID *pClsid)
    {
        if (pClsid == NULL)
            return E_POINTER;
        *pClsid = CLSID_DiskMgmtControl;
        return S_OK;
    }
    STDMETHODIMP GetUserType(DWORD, LPOLESTR *ppType) { return OleRegGetUserType(CLSID_DiskMgmtControl, USERCLASSTYPE_FULL, ppType); }
    STDMETHODIMP SetExtent(DWORD Aspect, SIZEL *pSize)
    {
        if (Aspect != DVASPECT_CONTENT)
            return DV_E_DVASPECT;
        if (pSize == NULL)
            return E_POINTER;
        m_Extent = *pSize;
        return S_OK;
    }
    STDMETHODIMP GetExtent(DWORD Aspect, SIZEL *pSize)
    {
        if (Aspect != DVASPECT_CONTENT)
            return DV_E_DVASPECT;
        if (pSize == NULL)
            return E_POINTER;
        *pSize = m_Extent;
        return S_OK;
    }
    STDMETHODIMP Advise(IAdviseSink *, DWORD *) { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP Unadvise(DWORD) { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP EnumAdvise(IEnumSTATDATA **) { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP GetMiscStatus(DWORD Aspect, DWORD *pStatus)
    {
        if (pStatus == NULL)
            return E_POINTER;
        *pStatus = OLEMISC_RECOMPOSEONRESIZE | OLEMISC_CANTLINKINSIDE | OLEMISC_INSIDEOUT |
                   OLEMISC_ACTIVATEWHENVISIBLE | OLEMISC_SETCLIENTSITEFIRST;
        return S_OK;
    }
    STDMETHODIMP SetColorScheme(LOGPALETTE *) { return E_NOTIMPL; }

    /* IOleWindow (one GetWindow answers for IOleInPlaceObject and IOleInPlaceActiveObject) */
    STDMETHODIMP GetWindow(HWND *phwnd)
    {
        if (phwnd == NULL)
            return E_POINTER;
        *phwnd = m_hView;
        return m_hView ? S_OK : E_FAIL;
    }
    STDMETHODIMP ContextSensitiveHelp(BOOL) { return E_NOTIMPL; }

    /* IOleInPlaceObject */
    STDMETHODIMP InPlaceDeactivate()
    {
        Deactivate();
        return S_OK;
    }
    STDMETHODIMP UIDeactivate() { return S_OK; }
    STDMETHODIMP SetObjectRects(LPCRECT prcPos, LPCRECT)
    {
        Place(prcPos);
        return S_OK;
    }
    STDMETHODIMP ReactivateAndUndo() { return E_NOTIMPL; }

    /* IOleInPlaceActiveObject */
    STDMETHODIMP TranslateAccelerator(LPMSG pMsg)
    {
        if (m_hView && pMsg && pMsg->message == WM_KEYDOWN && pMsg->wParam == VK_TAB &&
            !(GetKeyState(VK_CONTROL) & 0x8000) && IsChild(m_hView, pMsg->hwnd))
        {
            DmViewCycleFocus(m_hView, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            return S_OK;
        }
        return S_FALSE;
    }
    STDMETHODIMP OnFrameWindowActivate(BOOL) { return S_OK; }
    STDMETHODIMP OnDocWindowActivate(BOOL) { return S_OK; }
    STDMETHODIMP ResizeBorder(LPCRECT, IOleInPlaceUIWindow *, BOOL) { return S_OK; }
    STDMETHODIMP EnableModeless(BOOL) { return S_OK; }

    /* IOleControl */
    STDMETHODIMP GetControlInfo(CONTROLINFO *pInfo)
    {
        if (pInfo == NULL)
            return E_POINTER;
        ZeroMemory(pInfo, sizeof(*pInfo));
        pInfo->cb = sizeof(*pInfo);
        return S_OK;
    }
    STDMETHODIMP OnMnemonic(LPMSG) { return S_OK; }
    STDMETHODIMP OnAmbientPropertyChange(DISPID) { return S_OK; }
    STDMETHODIMP FreezeEvents(BOOL) { return S_OK; }

    /* IPersistStreamInit: the control has no state to keep */
    STDMETHODIMP GetClassID(CLSID *pClsid)
    {
        if (pClsid == NULL)
            return E_POINTER;
        *pClsid = CLSID_DiskMgmtControl;
        return S_OK;
    }
    STDMETHODIMP IsDirty() { return m_Dirty ? S_OK : S_FALSE; }
    STDMETHODIMP Load(IStream *) { return S_OK; }
    STDMETHODIMP Save(IStream *, BOOL) { return S_OK; }
    STDMETHODIMP GetSizeMax(ULARGE_INTEGER *pSize)
    {
        if (pSize == NULL)
            return E_POINTER;
        pSize->QuadPart = 0;
        return S_OK;
    }
    STDMETHODIMP InitNew() { return S_OK; }
};

HRESULT
CreateDiskMgmtControl(IUnknown *pOuter, REFIID riid, void **ppv)
{
    CDiskMgmtCtl *p;
    HRESULT hr;

    if (pOuter)
        return CLASS_E_NOAGGREGATION;
    p = new CDiskMgmtCtl;
    if (p == NULL)
        return E_OUTOFMEMORY;
    hr = p->QueryInterface(riid, ppv);
    p->Release();
    return hr;
}

HWND
ControlGetViewWindow(IUnknown *pControl)
{
    IOleWindow *pWindow = NULL;
    HWND hView = NULL;

    if (pControl && SUCCEEDED(pControl->QueryInterface(IID_IOleWindow, (void **)&pWindow)))
    {
        if (FAILED(pWindow->GetWindow(&hView)))
            hView = NULL;
        pWindow->Release();
    }
    return hView;
}
