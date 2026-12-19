/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The result pane of one view: list items, columns, ActiveX view, verbs
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

class CResultPane;
class CViewConsoleObj;

/* One row of the result list. Only the pane allocates and frees these. */
struct CResultItem
{
    LONG_PTR Handle;            /* the HRESULTITEM that snap-ins see */
    BOOL IsScope;               /* a child scope node shown in the list; not touchable by the snap-in */
    LONG_PTR ScopeHandle;
    LPARAM lParam;
    BOOL StrIsCallback;
    CAtlStringW Str;
    int Image;                  /* MMC_IMAGECALLBACK or an index of the result image list */
    UINT State;

    CResultItem() : Handle(0), IsScope(FALSE), ScopeHandle(0), lParam(0), StrIsCallback(FALSE), Image(0), State(0) { }
};

/* IConsoleVerb. One per pane; the host resets it before every selection notification. */
class CVerbObj : public IConsoleVerb
{
public:
    CVerbObj();
    void Disconnect() { m_bConnected = FALSE; }
    void Reset();

    /* what the menus use */
    BOOL IsEnabled(MMC_CONSOLE_VERB Verb) const;
    BOOL IsHidden(MMC_CONSOLE_VERB Verb) const;
    MMC_CONSOLE_VERB DefaultVerb() const { return m_Default; }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppvObject);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();
    STDMETHODIMP GetVerbState(MMC_CONSOLE_VERB eCmdID, MMC_BUTTON_STATE nState, BOOL *pState);
    STDMETHODIMP SetVerbState(MMC_CONSOLE_VERB eCmdID, MMC_BUTTON_STATE nState, BOOL bState);
    STDMETHODIMP SetDefaultVerb(MMC_CONSOLE_VERB eCmdID);
    STDMETHODIMP GetDefaultVerb(MMC_CONSOLE_VERB *peCmdID);

private:
    virtual ~CVerbObj() { }
    static int Index(MMC_CONSOLE_VERB Verb);

    LONG m_Ref;
    BOOL m_bConnected;
    BYTE m_State[9];            /* per verb: ENABLED | CHECKED | HIDDEN | INDETERMINATE | BUTTONPRESSED bits */
    MMC_CONSOLE_VERB m_Default;
};

/* IConsole2 + IConsoleNameSpace2 (the scope side comes from CConsoleObj) and the result side of one snap-in in one view */
class CViewConsoleObj : public CConsoleObj
{
public:
    CViewConsoleObj(CSnapinInstance *pOwner, CResultPane *pPane);
    void DetachPane() { m_pPane = NULL; }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppvObject);

    // IConsole, the parts that belong to the view
    STDMETHODIMP SetHeader(LPHEADERCTRL pHeader);
    STDMETHODIMP SetToolbar(LPTOOLBAR pToolbar);
    STDMETHODIMP QueryResultView(LPUNKNOWN *pUnknown);
    STDMETHODIMP QueryResultImageList(LPIMAGELIST *ppImageList);
    STDMETHODIMP QueryConsoleVerb(LPCONSOLEVERB *ppConsoleVerb);

private:
    virtual ~CViewConsoleObj();

    /* NULL unless the snap-in may use the result pane now: not shut down, and it is the one being shown */
    CResultPane *Pane() const;

    class CHeader : public IHeaderCtrl2
    {
    public:
        CViewConsoleObj *m_pView;
        STDMETHODIMP QueryInterface(REFIID riid, void **ppvObject) { return m_pView->QueryInterface(riid, ppvObject); }
        STDMETHODIMP_(ULONG) AddRef() { return m_pView->AddRef(); }
        STDMETHODIMP_(ULONG) Release() { return m_pView->Release(); }
        STDMETHODIMP InsertColumn(int nCol, LPCWSTR title, int nFormat, int nWidth);
        STDMETHODIMP DeleteColumn(int nCol);
        STDMETHODIMP SetColumnText(int nCol, LPCWSTR title);
        STDMETHODIMP GetColumnText(int nCol, LPOLESTR *pText);
        STDMETHODIMP SetColumnWidth(int nCol, int nWidth);
        STDMETHODIMP GetColumnWidth(int nCol, int *pWidth);
        STDMETHODIMP SetChangeTimeOut(ULONG uTimeout);
        STDMETHODIMP SetColumnFilter(UINT nColumn, DWORD dwType, MMC_FILTERDATA *pFilterData);
        STDMETHODIMP GetColumnFilter(UINT nColumn, LPDWORD pdwType, MMC_FILTERDATA *pFilterData);
    };

    class CResult : public IResultData2
    {
    public:
        CViewConsoleObj *m_pView;
        STDMETHODIMP QueryInterface(REFIID riid, void **ppvObject) { return m_pView->QueryInterface(riid, ppvObject); }
        STDMETHODIMP_(ULONG) AddRef() { return m_pView->AddRef(); }
        STDMETHODIMP_(ULONG) Release() { return m_pView->Release(); }
        STDMETHODIMP InsertItem(RESULTDATAITEM *item);
        STDMETHODIMP DeleteItem(HRESULTITEM itemID, int nCol);
        STDMETHODIMP FindItemByLParam(LPARAM lParam, HRESULTITEM *pItemID);
        STDMETHODIMP DeleteAllRsltItems();
        STDMETHODIMP SetItem(RESULTDATAITEM *item);
        STDMETHODIMP GetItem(RESULTDATAITEM *item);
        STDMETHODIMP GetNextItem(RESULTDATAITEM *item);
        STDMETHODIMP ModifyItemState(int nIndex, HRESULTITEM itemID, UINT uAdd, UINT uRemove);
        STDMETHODIMP ModifyViewStyle(MMC_RESULT_VIEW_STYLE add, MMC_RESULT_VIEW_STYLE remove);
        STDMETHODIMP SetViewMode(long lViewMode);
        STDMETHODIMP GetViewMode(long *lViewMode);
        STDMETHODIMP UpdateItem(HRESULTITEM itemID);
        STDMETHODIMP Sort(int nColumn, DWORD dwSortOptions, LPARAM lUserParam);
        STDMETHODIMP SetDescBarText(LPOLESTR DescText);
        STDMETHODIMP SetItemCount(int nItemCount, DWORD dwOptions);
        STDMETHODIMP RenameResultItem(HRESULTITEM itemID);
    };

    CHeader m_Header;
    CResult m_Result;
    CResultPane *m_pPane;           /* NULL after the pane is gone */
};

/* IImageList of the result pane */
class CResultImages : public IImageList
{
public:
    CResultImages(CSnapinInstance *pOwner, CResultPane *pPane);
    void Disconnect() { m_pPane = NULL; }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppvObject);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();
    STDMETHODIMP ImageListSetIcon(LONG_PTR *Icon, LONG nLoc);
    STDMETHODIMP ImageListSetStrip(LONG_PTR *BMapSm, LONG_PTR *BMapLg, LONG nStartLoc, COLORREF cMask);

private:
    virtual ~CResultImages() { }
    LONG m_Ref;
    CSnapinInstance *m_pOwner;
    CResultPane *m_pPane;
};

/* What the console program answers when the pane needs the console */
class IResultHost
{
public:
    virtual ~IResultHost() { }
    /* The pane asks to show a child scope node (double click on a scope row) */
    virtual void SelectScopeNode(LONG_PTR Handle) { }
};

/*
 * The result pane of one view. It owns neither the list view window nor the window that parents the ActiveX
 * control: the program gives them (Attach). One IComponent per snap-in is created lazily, when a node of that
 * snap-in is shown.
 */
class CResultPane : public IInstanceObserver
{
public:
    CResultPane(CScopeTree *pTree, IResultHost *pHost);
    virtual ~CResultPane();

    /* hList: a list view (report style); hOcxParent: parent window for the ActiveX host window; pszDefaultColumn: shown when a snap-in sets no column */
    BOOL Attach(HWND hList, HWND hOcxParent, PCWSTR pszDefaultColumn);
    /* Hides what is shown (MMCN_SHOW FALSE) and releases every component */
    void Detach();

    /* Where the pane sits in its parent's client area; sizes the list view and the ActiveX window */
    void SetRect(const RECT *pRect);

    /* Show the result pane of a scope node (0 = show nothing) */
    HRESULT ShowNode(LONG_PTR Handle);
    LONG_PTR CurrentNode() const { return m_CurrentNode; }
    /* The node is about to go; the pane stops showing it if it is the current one */
    void NodeDeleting(LONG_PTR Handle);
    CSnapinInstance *CurrentOwner() const { return m_pCurOwner; }
    BOOL IsControlView() const { return m_pControl != NULL; }

    /*
     * Frees a pane that the window of a view has finished with. When a call into a snap-in is on the stack (it may be
     * the pane's own, in a modal loop), the pane is freed when the last such call has returned.
     */
    static void DeleteSafely(CResultPane *pPane);

    /* IConsole::UpdateAllViews and F5 */
    HRESULT ViewChange(IDataObject *pDataObject, LPARAM Data, LONG_PTR Hint);
    HRESULT Refresh();

    /* WM_NOTIFY of the list view. Returns TRUE if handled; the answer goes to *pResult. */
    BOOL HandleNotify(NMHDR *pHdr, LRESULT *pResult);
    /* The window of this pane gains or loses the activation: MMCN_ACTIVATE to the component, with the data object of the
       selected scope item */
    void Activate(BOOL bActivate);

    /* What a view menu needs */
    CVerbObj *Verbs() const { return m_pVerb; }
    HWND ListWindow() const { return m_hList; }
    HWND ControlHostWindow() const { return m_hOcxHost; }
    int ItemCount() const;
    HRESULT GetItemText(LONG_PTR ItemHandle, int nCol, CAtlStringW &Text);

    // IInstanceObserver
    void InstanceShutdown(CSnapinInstance *pInstance);

private:
    friend class CViewConsoleObj;
    friend class CResultImages;

    struct SLOT
    {
        CSnapinInstance *pInstance;
        IComponent *pComponent;
        CViewConsoleObj *pConsole;
        BOOL bActive;                   /* the snap-in was told that the window is active */
    };

    CScopeTree *m_pTree;
    IResultHost *m_pHost;
    HWND m_hList;
    HWND m_hParent;
    HWND m_hOcxHost;
    HIMAGELIST m_hSmall;
    HIMAGELIST m_hLarge;
    CAtlStringW m_DefaultColumn;
    RECT m_Rect;

    SLOT *m_Slots;
    SIZE_T m_SlotCount;
    CHandleTable m_Items;
    CVerbObj *m_pVerb;

    LONG_PTR m_CurrentNode;
    CSnapinInstance *m_pCurOwner;
    IComponent *m_pCurComponent;     /* valid while m_pCurOwner is */
    IDataObject *m_pCurDataObject;   /* of the shown scope node, kept for the MMCN_SHOW(FALSE) */
    IUnknown *m_pControl;
    IUnknown *m_pControlSite;
    BOOL m_bShowing;                 /* inside MMCN_SHOW */
    int m_SortColumn;
    BOOL m_bSortDescending;

    SLOT *FindSlot(CSnapinInstance *pInstance);
    HRESULT GetComponent(CSnapinInstance *pInstance, SLOT **ppSlot);
    void DropSlot(SLOT *pSlot, BOOL bCallSnapin);
    HRESULT Notify(IDataObject *pDataObject, MMC_NOTIFY_TYPE Event, LPARAM Arg, LPARAM Param);
    void HideCurrent();
    void ClearList();
    void AddScopeRows(CScopeNode *pNode);
    HRESULT CreateControl(PCWSTR pszClsid, IUnknown *pUnkControl, IDataObject *pDataObject);
    void DestroyControl();
    void LayoutControl();
    CResultItem *ItemFromLParam(LPARAM lParam) const { return (CResultItem *)m_Items.Lookup((LONG_PTR)lParam); }
    int IndexOfItem(LONG_PTR Handle) const;
    HRESULT SendSelect(CResultItem *pItem, BOOL bSelect);
    HRESULT ItemText(CResultItem *pItem, int nCol, CAtlStringW &Text);
    void FreeItem(CResultItem *pItem);
    static int CALLBACK CompareText(LPARAM lParam1, LPARAM lParam2, LPARAM lParamSort);
    void SortList();
    static void DeleteThunk(void *pArg);
    void GuardControlWindow();
    void UnguardControlWindow();
    HWND m_hControlWnd;
    HWND m_hGuardedHost;
};
