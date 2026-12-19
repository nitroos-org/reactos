/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A strict in-process MMC host ("mini-host") for testing snap-ins without mmc.exe
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Written from the public MMC reference documentation. It is not a model of Windows' mmc.exe:
 * where the documentation does not fix a behaviour, the mini-host makes a choice and says so in README.
 *
 * The mini-host records every call in both directions and checks the arguments and the call order
 * that the documentation fixes. A broken rule is recorded as a violation and the call fails (E_INVALIDARG,
 * E_UNEXPECTED, RPC_E_WRONG_THREAD); tests assert that CFakeHost::ViolationCount() is 0.
 */

#pragma once

#include <windows.h>
#include <ole2.h>
#include <atlbase.h>
#include <atlstr.h>
#include "tvec.h"
#include <mmc.h>

class CFakeHost;
class CFakeView;
class CFakeConsole;

/* ---- the call record -------------------------------------------------------------------------- */

struct FAKECALL
{
    UINT      seq;
    BOOL      toHost;       /* TRUE: the snap-in called the host; FALSE: the host called the snap-in */
    CAtlStringA iface;      /* "IConsoleNameSpace" */
    CAtlStringA method;     /* "InsertItem" */
    CAtlStringA args;       /* free text, key=value pairs */
    HRESULT   hr;
    BOOL      hasHr;
};

/* ---- menus ------------------------------------------------------------------------------------ */

struct FAKEMENUITEM
{
    CAtlStringW name;
    CAtlStringW status;
    CAtlStringW langIndependent;
    LONG       cmd;
    LONG       insertionPoint;
    LONG       flags;
    LONG       special;
    BOOL       v2;          /* added through IContextMenuCallback2 */
};

/* ---- result pane model ------------------------------------------------------------------------ */

struct FAKECOLUMN
{
    CAtlStringW title;
    int        format;
    int        width;
};

struct FAKERESULTITEM
{
    BOOL       inUse;
    UINT       gen;
    CAtlStringW str;
    BOOL       strCallback;
    int        image;
    BOOL       imageCallback;
    UINT       state;
    LPARAM     lParam;
    int        indent;
};

enum FAKEVIEWKIND { FakeViewList, FakeViewHtml, FakeViewOcx };

/* ---- one view (one IComponent in one console window) ------------------------------------------- */

class CFakeView
{
public:
    /* the snap-in's IComponent */
    IComponent *Component() { return m_pComponent; }
    CFakeConsole *Console() { return m_pConsole; }

    /* Selecting a scope item, in this order: QueryDataObject(CCT_SCOPE), GetResultViewType(2),
     * MMCN_SHOW(FALSE) for the item shown before (and the result items are dropped host-side),
     * MMCN_SHOW(TRUE) with param = the HSCOPEITEM, MMCN_SELECT(scope, selected). */
    HRESULT SelectScope(HSCOPEITEM hItem);
    HSCOPEITEM SelectedScope() const { return m_hShown; }

    /* what GetResultViewType(2) returned for the selected scope item */
    FAKEVIEWKIND ViewKind() const { return m_ViewKind; }
    const CAtlStringW &ViewString() const { return m_ViewString; }   /* the CLSID string or URL */
    DWORD ViewOptions() const { return m_ViewOptions; }

    /* columns and items as the snap-in filled them */
    UINT ColumnCount() const { return m_Columns.GetCount(); }
    const FAKECOLUMN &Column(UINT i) const { return m_Columns[i]; }
    UINT ItemCount() const;                         /* items in use */
    BOOL ItemAt(UINT index, UINT *pSlot) const;     /* the index-th item in use */
    const FAKERESULTITEM &Item(UINT slot) const { return m_Items[slot]; }
    /* text of a cell: the stored text or, for MMC_CALLBACK, what IComponent::GetDisplayInfo answers */
    HRESULT ItemText(UINT slot, int col, CAtlStringW &text);
    HRESULT FindItemByParam(LPARAM lParam, UINT *pSlot) const;
    const CAtlStringW &DescBarText() const { return m_DescBar; }
    long ViewMode() const { return m_ViewMode; }
    int SortColumn() const { return m_SortColumn; }
    DWORD SortOptions() const { return m_SortOptions; }

    /* MMCN_* to the component, recorded. lpDataObject may be NULL. */
    HRESULT Notify(IDataObject *pDataObject, MMC_NOTIFY_TYPE event, LPARAM arg, LPARAM param);

    /* Result item selection: MMCN_SELECT with the data object of the result item. */
    HRESULT SelectResultItem(UINT slot, BOOL bSelect);

    /* IComponent::QueryDataObject, checked like the host checks it (see CFakeHost::CheckDataObject). */
    HRESULT QueryDataObject(MMC_COOKIE cookie, DATA_OBJECT_TYPES type, IDataObject **ppDataObject);

    /* The Action menu or a context menu of one object: IExtendContextMenu::AddMenuItems of the
     * IComponentData (bScope) or of the IComponent. allowed = CCM_INSERTIONALLOWED_* bits. */
    HRESULT GetMenu(IDataObject *pDataObject, BOOL bScope, long allowed, TVec<FAKEMENUITEM> &items);
    HRESULT InvokeCommand(IDataObject *pDataObject, BOOL bScope, LONG lCommandID);

    /* Console verbs of this view (IConsoleVerb as the snap-in set them). */
    BOOL VerbEnabled(MMC_CONSOLE_VERB verb) const;
    BOOL VerbHidden(MMC_CONSOLE_VERB verb) const;
    MMC_CONSOLE_VERB DefaultVerb() const { return m_DefaultVerb; }

    /* the OCX of an OCX view, when CreateOcxView made one */
    IUnknown *OcxControl() { return m_pOcx; }
    HWND OcxWindow() const { return m_hwndOcx; }

private:
    friend class CFakeHost;
    friend class CFakeConsole;
    friend class CFakeVerb;

    CFakeView(CFakeHost *pHost);
    ~CFakeView();

    CFakeHost             *m_pHost;
    CComPtr<IComponent>    m_pComponent;
    CFakeConsole          *m_pConsole;
    BOOL                   m_bDestroyed;

    HSCOPEITEM             m_hShown;
    FAKEVIEWKIND           m_ViewKind;
    CAtlStringW             m_ViewString;
    DWORD                  m_ViewOptions;

    TVec<FAKECOLUMN>       m_Columns;
    TVec<FAKERESULTITEM>   m_Items;
    CAtlStringW                  m_DescBar;
    long                        m_ViewMode;
    int                         m_SortColumn;
    DWORD                       m_SortOptions;
    UINT                        m_Verbs[16];            /* state bits per verb, see .cpp */
    MMC_CONSOLE_VERB            m_DefaultVerb;
    BOOL                        m_bHeaderSet;
    BOOL                        m_bToolbarSet;
    CComPtr<IUnknown>           m_pOcx;
    HWND                        m_hwndOcx;
    BOOL                        m_bInMenu;
    UINT                        m_InNotify;
    class CFakeVerb            *m_pVerb;
    class CFakeImageList       *m_pImages;
};

/* ---- the host ---------------------------------------------------------------------------------- */

class CFakeHost
{
public:
    CFakeHost();
    ~CFakeHost();           /* Close() when still open */

    /* ---- recording and strictness */
    UINT CallCount() const { return m_Calls.GetCount(); }
    const FAKECALL &Call(UINT i) const { return m_Calls[i]; }
    /* calls of "Interface::Method" in one direction; NULL = both directions */
    UINT CountCalls(const char *pszIfaceMethod, int toHost = -1) const;
    /* index of the n-th (0-based) call of "Interface::Method", or -1 */
    int FindCall(const char *pszIfaceMethod, UINT nth = 0, int toHost = -1) const;
    UINT ViolationCount() const { return m_Violations.GetCount(); }
    const CAtlStringA &Violation(UINT i) const { return m_Violations[i]; }
    void ClearViolations() { m_Violations.RemoveAll(); }
    BOOL WriteLog(LPCWSTR pszPath) const;
    CAtlStringA ViolationText() const;      /* all violations, one per line, for ok() messages */

    /* ---- the snap-in */
    HRESULT CreateSnapin(REFCLSID clsid);                                    /* CoCreateInstance, registered class */
    HRESULT CreateSnapinFromModule(LPCWSTR pszDll, REFCLSID clsid);          /* DllGetClassObject of the module */
    HRESULT AttachSnapin(IComponentData *pComponentData);
    IComponentData *ComponentData() { return m_pComponentData; }

    /* ---- lifecycle, in the order of the documentation where it fixes one */
    /* Open = Initialize, then Load (bytes given) or InitNew (no bytes). This order is the mini-host's choice;
     * a test that wants another order calls the single steps itself. */
    HRESULT Open(const BYTE *pbSaved, ULONG cbSaved);
    HRESULT Initialize();                                       /* IComponentData::Initialize */
    HRESULT InitNew();                                          /* IPersistStreamInit::InitNew */
    HRESULT LoadBytes(const void *pv, ULONG cb);                /* IPersistStreamInit/IPersistStream::Load */
    HRESULT SaveBytes(TVec<BYTE> &data, BOOL bClearDirty); /* ::Save */
    HRESULT IsDirty();                                          /* S_OK dirty, S_FALSE clean */
    HRESULT Preload();                                          /* MMCN_PRELOAD for the static node */
    HRESULT Close();                                            /* views, then the component data, then disconnect */
    BOOL IsOpen() const { return m_bOpen; }

    /* ---- scope tree */
    HSCOPEITEM RootItem() const { return m_hRoot; }
    BOOL IsValidScopeItem(HSCOPEITEM h) const;
    UINT ScopeChildCount(HSCOPEITEM h) const;
    HSCOPEITEM ScopeChild(HSCOPEITEM h, UINT index) const;
    HSCOPEITEM ScopeParent(HSCOPEITEM h) const;
    MMC_COOKIE ScopeCookie(HSCOPEITEM h) const;
    /* the name; MMC_CALLBACK names are resolved through IComponentData::GetDisplayInfo */
    HRESULT ScopeName(HSCOPEITEM h, CAtlStringW &name);
    int ScopeChildrenHint(HSCOPEITEM h) const;                  /* cChildren as the snap-in set it */
    /* MMCN_EXPAND(TRUE) the first time a node is expanded, S_FALSE (nothing sent) afterwards */
    HRESULT Expand(HSCOPEITEM h);
    BOOL WasExpanded(HSCOPEITEM h) const;
    /* MMCN_REMOVE_CHILDREN, then the children are removed host-side */
    HRESULT RemoveChildren(HSCOPEITEM h);
    HRESULT QueryScopeDataObject(HSCOPEITEM h, IDataObject **ppDataObject);
    /* requests the snap-in made with IConsole::SelectScopeItem / IConsole2::Expand, in order; the test
     * decides when to carry them out (the mini-host never calls back into the snap-in from inside its own call) */
    UINT PendingRequestCount() const { return m_Requests.GetCount(); }
    HRESULT RunPendingRequests(CFakeView *pView);

    /* ---- views */
    CFakeView *NewView();                       /* CreateComponent, IComponent::Initialize */
    HRESULT DestroyView(CFakeView *pView);      /* IComponent::Destroy(0), Release */
    UINT ViewCount() const { return m_Views.GetCount(); }
    CFakeView *View(UINT i) { return m_Views[i]; }

    /* OCX view of a view whose snap-in answered a control: creates the control with atl.dll's container
     * in a child of hwndParent and sends MMCN_INITOCX(IUnknown of the control). */
    HRESULT CreateOcxView(CFakeView *pView, HWND hwndParent, const RECT *prc);

    /* ---- host state the snap-in can set */
    const CAtlStringW &StatusText() const { return m_StatusText; }
    BOOL CloseRequested() const { return m_bCloseRequested; }
    HWND MainWindow();                          /* a hidden top-level window, created on first use */
    void SetMessageBoxResult(int result) { m_MessageBoxResult = result; }
    UINT UpdateAllViewsCount() const { return m_UpdateCount; }
    void OfferMenuCallback2(BOOL b) { m_bOfferCallback2 = b; }
    UINT MessageBoxCount() const { return m_MbCount; }
    const CAtlStringW &LastMessageBoxText() const { return m_MbText; }
    UINT LastMessageBoxStyle() const { return m_MbStyle; }

private:
    friend class CFakeConsole;
    friend class CFakeView;
    friend class CFakeVerb;
    friend class CFakeImageList;
    friend class CFakeMenuCallback;
    friend class CCallScope;

    struct SCOPENODE
    {
        BOOL       inUse;
        UINT       gen;
        int        parent;          /* slot or -1 */
        int        firstChild, lastChild, next, prev;
        CAtlStringW name;
        BOOL       nameCallback;
        int        image, openImage;
        UINT       state;
        int        cChildren;
        MMC_COOKIE cookie;
        BOOL       expandedOnce;
    };

    enum REQUEST_KIND { RequestSelect, RequestExpand };
    struct REQUEST { REQUEST_KIND kind; HSCOPEITEM item; BOOL bExpand; };

    /* recording */
    void Record(BOOL toHost, const char *iface, const char *method, const CAtlStringA &args, const HRESULT *phr);
    void Violate(const char *fmt, ...);
    BOOL CheckThread(const char *what);

    /* handle table */
    HSCOPEITEM MakeHandle(UINT slot) const;
    BOOL SlotOf(HSCOPEITEM h, UINT *pSlot) const;
    UINT NewNode();
    void FreeSubtree(UINT slot, BOOL bFreeSelf);
    void Unlink(UINT slot);

    HRESULT CheckDataObject(IDataObject *pDataObject, const char *where);
    HRESULT DoNotify(IDataObject *pDataObject, MMC_NOTIFY_TYPE event, LPARAM arg, LPARAM param);

    /* result model helpers used by CFakeConsole */
    int FindNodeByCookie(MMC_COOKIE cookie) const;

    CComPtr<IComponentData>    m_pComponentData;
    HMODULE                    m_hModule;
    CFakeConsole              *m_pConsole;          /* the IConsole of IComponentData::Initialize */
    TVec<CFakeView *>     m_Views;
    TVec<SCOPENODE>       m_Nodes;
    HSCOPEITEM                 m_hRoot;
    TVec<REQUEST>         m_Requests;

    TVec<FAKECALL>        m_Calls;
    TVec<CAtlStringA>     m_Violations;
    DWORD                      m_dwThread;
    BOOL                       m_bOpen;
    BOOL                       m_bInitialized;
    BOOL                       m_bClosing;

    CAtlStringW                 m_StatusText;
    BOOL                       m_bCloseRequested;
    HWND                       m_hwndMain;
    int                        m_MessageBoxResult;
    UINT                       m_UpdateCount;
    UINT                       m_Seq;
    BOOL                       m_bOfferCallback2;
    UINT                       m_MbCount;
    CAtlStringW                 m_MbText;
    UINT                       m_MbStyle;
    GUID                       m_SnapinClsid;
    BOOL                       m_bClsidKnown;

    struct PENDINGNOTIFY
    {
        CFakeView          *pView;
        IDataObject        *pDataObject;       /* referenced */
        MMC_NOTIFY_TYPE     event;
        LPARAM              arg;
        LPARAM              param;
    };
    TVec<PENDINGNOTIFY>        m_Pending;
};
