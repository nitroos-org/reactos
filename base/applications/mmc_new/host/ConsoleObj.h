/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The console interfaces a snap-in gets for its IComponentData
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

class CScopeImageList;

/*
 * IConsole2 and IConsoleNameSpace2 of one snap-in. A separate COM object with its own reference count: after
 * Disconnect() every method returns E_UNEXPECTED, whatever the snap-in still holds.
 */
class CConsoleObj :
    public IConsole2,
    public IConsoleNameSpace2
{
public:
    CConsoleObj(CSnapinInstance *pOwner);

    void Disconnect();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void **ppvObject);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();

    // IConsole
    STDMETHODIMP SetHeader(LPHEADERCTRL pHeader);
    STDMETHODIMP SetToolbar(LPTOOLBAR pToolbar);
    STDMETHODIMP QueryResultView(LPUNKNOWN *pUnknown);
    STDMETHODIMP QueryScopeImageList(LPIMAGELIST *ppImageList);
    STDMETHODIMP QueryResultImageList(LPIMAGELIST *ppImageList);
    STDMETHODIMP UpdateAllViews(LPDATAOBJECT lpDataObject, LPARAM data, LONG_PTR hint);
    STDMETHODIMP MessageBox(LPCWSTR lpszText, LPCWSTR lpszTitle, UINT fuStyle, int *piRetval);
    STDMETHODIMP QueryConsoleVerb(LPCONSOLEVERB *ppConsoleVerb);
    STDMETHODIMP SelectScopeItem(HSCOPEITEM hScopeItem);
    STDMETHODIMP GetMainWindow(HWND *phwnd);
    STDMETHODIMP NewWindow(HSCOPEITEM hScopeItem, ULONG lOptions);

    // IConsole2
    STDMETHODIMP Expand(HSCOPEITEM hItem, BOOL bExpand);
    STDMETHODIMP IsTaskpadViewPreferred();
    STDMETHODIMP SetStatusText(LPOLESTR pszStatusText);

    // IConsoleNameSpace
    STDMETHODIMP InsertItem(LPSCOPEDATAITEM item);
    STDMETHODIMP DeleteItem(HSCOPEITEM hItem, LONG fDeleteThis);
    STDMETHODIMP SetItem(LPSCOPEDATAITEM item);
    STDMETHODIMP GetItem(LPSCOPEDATAITEM item);
    STDMETHODIMP GetChildItem(HSCOPEITEM item, HSCOPEITEM *pItemChild, MMC_COOKIE *plCookie);
    STDMETHODIMP GetNextItem(HSCOPEITEM item, HSCOPEITEM *pItemNext, MMC_COOKIE *plCookie);
    STDMETHODIMP GetParentItem(HSCOPEITEM item, HSCOPEITEM *pItemParent, MMC_COOKIE *plCookie);

    // IConsoleNameSpace2
    STDMETHODIMP Expand(HSCOPEITEM hItem);
    STDMETHODIMP AddExtension(HSCOPEITEM hItem, LPCLSID lpClsid);

    CSnapinInstance *Owner() const { return m_pOwner; }

protected:
    virtual ~CConsoleObj();

private:
    LONG m_Ref;
    CSnapinInstance *m_pOwner;      /* NULL after Disconnect */
    CScopeImageList *m_pImageList;
};

/* The scope tree image list of a snap-in (IConsole::QueryScopeImageList) */
class CScopeImageList : public IImageList
{
public:
    CScopeImageList(CSnapinInstance *pOwner);

    void Disconnect();

    STDMETHODIMP QueryInterface(REFIID riid, void **ppvObject);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();

    STDMETHODIMP ImageListSetIcon(LONG_PTR *Icon, LONG nLoc);
    STDMETHODIMP ImageListSetStrip(LONG_PTR *BMapSm, LONG_PTR *BMapLg, LONG nStartLoc, COLORREF cMask);

private:
    virtual ~CScopeImageList();

    LONG m_Ref;
    CSnapinInstance *m_pOwner;
};
