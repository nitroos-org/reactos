/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The result pane of one view: list items, columns, ActiveX view, verbs
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "hostpch.h"
#include "ResultPane.h"

#define MMC_MAX_RESULT_COLUMNS  256
#define MMC_MAX_VERBS           9
#define MMC_MAX_VIEW_TYPE_CHARS 256

typedef HRESULT (WINAPI *PFN_AtlAxCreateControlEx)(LPCOLESTR, HWND, IStream *, IUnknown **, IUnknown **, REFIID, IUnknown *);
typedef HRESULT (WINAPI *PFN_AtlAxAttachControl)(IUnknown *, HWND, IUnknown **);
typedef BOOL (WINAPI *PFN_AtlAxWinInit)(void);

static const WCHAR g_OcxHostClass[] = L"MMCResultControlHost";

/* ---- CVerbObj ---- */

CVerbObj::CVerbObj() : m_Ref(1), m_bConnected(TRUE), m_Default(MMC_VERB_NONE)
{
    memset(m_State, 0, sizeof(m_State));
}

void
CVerbObj::Reset()
{
    memset(m_State, 0, sizeof(m_State));
    m_Default = MMC_VERB_NONE;
}

int
CVerbObj::Index(MMC_CONSOLE_VERB Verb)
{
    int i = (int)Verb - (int)MMC_VERB_OPEN;
    return (i >= 0 && i < MMC_MAX_VERBS) ? i : -1;
}

BOOL
CVerbObj::IsEnabled(MMC_CONSOLE_VERB Verb) const
{
    int i = Index(Verb);
    return i >= 0 && (m_State[i] & ENABLED) && !(m_State[i] & HIDDEN);
}

BOOL
CVerbObj::IsHidden(MMC_CONSOLE_VERB Verb) const
{
    int i = Index(Verb);
    return i < 0 || (m_State[i] & HIDDEN);
}

STDMETHODIMP
CVerbObj::QueryInterface(REFIID riid, void **ppvObject)
{
    if (ppvObject == NULL)
        return E_POINTER;
    *ppvObject = NULL;
    if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_IConsoleVerb))
        return E_NOINTERFACE;
    *ppvObject = static_cast<IConsoleVerb *>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
CVerbObj::AddRef()
{
    return (ULONG)InterlockedIncrement(&m_Ref);
}

STDMETHODIMP_(ULONG)
CVerbObj::Release()
{
    LONG Ref = InterlockedDecrement(&m_Ref);
    if (Ref == 0)
        delete this;
    return (ULONG)Ref;
}

STDMETHODIMP
CVerbObj::GetVerbState(MMC_CONSOLE_VERB eCmdID, MMC_BUTTON_STATE nState, BOOL *pState)
{
    if (pState == NULL)
        return E_POINTER;
    *pState = FALSE;
    if (!m_bConnected)
        return E_UNEXPECTED;
    int i = Index(eCmdID);
    if (i < 0)
        return E_INVALIDARG;
    /* nState is one state bit */
    if (nState != ENABLED && nState != CHECKED && nState != HIDDEN && nState != INDETERMINATE && nState != BUTTONPRESSED)
        return E_INVALIDARG;
    *pState = (m_State[i] & nState) ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP
CVerbObj::SetVerbState(MMC_CONSOLE_VERB eCmdID, MMC_BUTTON_STATE nState, BOOL bState)
{
    if (!m_bConnected)
        return E_UNEXPECTED;
    int i = Index(eCmdID);
    if (i < 0)
        return E_INVALIDARG;
    if (nState != ENABLED && nState != CHECKED && nState != HIDDEN && nState != INDETERMINATE && nState != BUTTONPRESSED)
        return E_INVALIDARG;
    if (bState)
        m_State[i] |= (BYTE)nState;
    else
        m_State[i] &= (BYTE)~nState;
    return S_OK;
}

STDMETHODIMP
CVerbObj::SetDefaultVerb(MMC_CONSOLE_VERB eCmdID)
{
    if (!m_bConnected)
        return E_UNEXPECTED;
    if (eCmdID != MMC_VERB_NONE && Index(eCmdID) < 0)
        return E_INVALIDARG;
    m_Default = eCmdID;
    return S_OK;
}

STDMETHODIMP
CVerbObj::GetDefaultVerb(MMC_CONSOLE_VERB *peCmdID)
{
    if (peCmdID == NULL)
        return E_POINTER;
    *peCmdID = MMC_VERB_NONE;
    if (!m_bConnected)
        return E_UNEXPECTED;
    *peCmdID = m_Default;
    return S_OK;
}

/* ---- CResultImages ---- */

CResultImages::CResultImages(CSnapinInstance *pOwner, CResultPane *pPane) : m_Ref(1), m_pOwner(pOwner), m_pPane(pPane)
{
}

STDMETHODIMP
CResultImages::QueryInterface(REFIID riid, void **ppvObject)
{
    if (ppvObject == NULL)
        return E_POINTER;
    *ppvObject = NULL;
    if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_IImageList))
        return E_NOINTERFACE;
    *ppvObject = static_cast<IImageList *>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
CResultImages::AddRef()
{
    return (ULONG)InterlockedIncrement(&m_Ref);
}

STDMETHODIMP_(ULONG)
CResultImages::Release()
{
    LONG Ref = InterlockedDecrement(&m_Ref);
    if (Ref == 0)
        delete this;
    return (ULONG)Ref;
}

STDMETHODIMP
CResultImages::ImageListSetIcon(LONG_PTR *Icon, LONG nLoc)
{
    if (Icon == NULL)
        return E_POINTER;
    if (m_pPane == NULL || m_pOwner == NULL || m_pOwner->IsShutdown() || m_pPane->m_pCurOwner != m_pOwner)
        return E_UNEXPECTED;
    if (nLoc < 0 || nLoc > MMC_MAX_IMAGE_INDEX)
        return E_INVALIDARG;
    if (m_pPane->m_hSmall == NULL || m_pPane->m_hLarge == NULL)
        return E_UNEXPECTED;

    HICON hIcon = (HICON)Icon;
    ICONINFO Info;
    if (!GetIconInfo(hIcon, &Info))
        return E_INVALIDARG;
    DeleteObject(Info.hbmColor);
    DeleteObject(Info.hbmMask);

    HIMAGELIST Lists[2] = { m_pPane->m_hSmall, m_pPane->m_hLarge };
    for (int i = 0; i < 2; i++)
    {
        if (ImageList_GetImageCount(Lists[i]) <= nLoc)
            ImageList_SetImageCount(Lists[i], nLoc + 1);
        if (ImageList_ReplaceIcon(Lists[i], nLoc, hIcon) < 0)
            return E_FAIL;
    }
    return S_OK;
}

STDMETHODIMP
CResultImages::ImageListSetStrip(LONG_PTR *BMapSm, LONG_PTR *BMapLg, LONG nStartLoc, COLORREF cMask)
{
    if (BMapSm == NULL)
        return E_POINTER;
    if (m_pPane == NULL || m_pOwner == NULL || m_pOwner->IsShutdown() || m_pPane->m_pCurOwner != m_pOwner)
        return E_UNEXPECTED;
    if (nStartLoc < 0 || nStartLoc > MMC_MAX_IMAGE_INDEX)
        return E_INVALIDARG;
    if (m_pPane->m_hSmall == NULL || m_pPane->m_hLarge == NULL)
        return E_UNEXPECTED;

    HBITMAP Bitmaps[2] = { (HBITMAP)BMapSm, (HBITMAP)BMapLg };
    HIMAGELIST Lists[2] = { m_pPane->m_hSmall, m_pPane->m_hLarge };
    int Sizes[2] = { 16, 32 };

    for (int i = 0; i < 2; i++)
    {
        /* the large bitmap is optional: the small images are scaled up then */
        HBITMAP hBitmap = (i == 1 && BMapLg == NULL) ? Bitmaps[0] : Bitmaps[i];
        BITMAP Bm;
        if (GetObjectW(hBitmap, sizeof(Bm), &Bm) == 0 || Bm.bmHeight <= 0 || Bm.bmWidth <= 0)
            return E_INVALIDARG;

        int StripSize = (hBitmap == Bitmaps[0]) ? Bm.bmHeight : Sizes[i];
        if (i == 1 && BMapLg != NULL)
            StripSize = Bm.bmHeight;
        int Count = Bm.bmWidth / StripSize;
        if (Count <= 0 || Count > MMC_MAX_IMAGE_INDEX + 1 || nStartLoc + Count - 1 > MMC_MAX_IMAGE_INDEX)
            return E_INVALIDARG;

        HIMAGELIST hTemp = ImageList_Create(StripSize, Bm.bmHeight, ILC_COLOR32 | ILC_MASK, Count, 0);
        if (hTemp == NULL)
            return E_OUTOFMEMORY;
        if (ImageList_AddMasked(hTemp, hBitmap, cMask) < 0)
        {
            ImageList_Destroy(hTemp);
            return E_FAIL;
        }

        if (ImageList_GetImageCount(Lists[i]) < nStartLoc + Count)
            ImageList_SetImageCount(Lists[i], nStartLoc + Count);
        for (int j = 0; j < Count; j++)
        {
            HICON hIcon = ImageList_GetIcon(hTemp, j, ILD_NORMAL);
            if (hIcon)
            {
                ImageList_ReplaceIcon(Lists[i], nStartLoc + j, hIcon);
                DestroyIcon(hIcon);
            }
        }
        ImageList_Destroy(hTemp);
    }
    return S_OK;
}

/* ---- CViewConsoleObj ---- */

CViewConsoleObj::CViewConsoleObj(CSnapinInstance *pOwner, CResultPane *pPane)
    : CConsoleObj(pOwner)
    , m_pPane(pPane)
{
    m_Header.m_pView = this;
    m_Result.m_pView = this;
    pOwner->RegisterConsole(this);
}

CViewConsoleObj::~CViewConsoleObj()
{
}

CResultPane *
CViewConsoleObj::Pane() const
{
    CSnapinInstance *pOwner = Owner();
    if (m_pPane == NULL || pOwner == NULL || pOwner->IsShutdown() || m_pPane->CurrentOwner() != pOwner)
        return NULL;
    return m_pPane;
}

STDMETHODIMP
CViewConsoleObj::QueryInterface(REFIID riid, void **ppvObject)
{
    if (ppvObject == NULL)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IHeaderCtrl) || IsEqualIID(riid, IID_IHeaderCtrl2))
    {
        *ppvObject = static_cast<IHeaderCtrl2 *>(&m_Header);
        AddRef();
        return S_OK;
    }
    if (IsEqualIID(riid, IID_IResultData) || IsEqualIID(riid, IID_IResultData2))
    {
        *ppvObject = static_cast<IResultData2 *>(&m_Result);
        AddRef();
        return S_OK;
    }
    return CConsoleObj::QueryInterface(riid, ppvObject);
}

STDMETHODIMP
CViewConsoleObj::SetHeader(LPHEADERCTRL pHeader)
{
    /* the header of the list is the console's own; the interface that is handed in is not needed */
    if (Owner() == NULL)
        return E_UNEXPECTED;
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::SetToolbar(LPTOOLBAR pToolbar)
{
    if (Owner() == NULL)
        return E_UNEXPECTED;
    return E_NOTIMPL;
}

STDMETHODIMP
CViewConsoleObj::QueryResultView(LPUNKNOWN *pUnknown)
{
    if (pUnknown == NULL)
        return E_POINTER;
    *pUnknown = NULL;

    CResultPane *pPane = Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;

    if (pPane->m_pControl == NULL)
        return E_NOINTERFACE;       /* the view is the list, which has no COM object */

    pPane->m_pControl->AddRef();
    *pUnknown = pPane->m_pControl;
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::QueryResultImageList(LPIMAGELIST *ppImageList)
{
    if (ppImageList == NULL)
        return E_POINTER;
    *ppImageList = NULL;

    CResultPane *pPane = Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;

    CResultImages *pImages = new CResultImages(Owner(), pPane);
    *ppImageList = pImages;
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::QueryConsoleVerb(LPCONSOLEVERB *ppConsoleVerb)
{
    if (ppConsoleVerb == NULL)
        return E_POINTER;
    *ppConsoleVerb = NULL;

    CSnapinInstance *pOwner = Owner();
    if (m_pPane == NULL || pOwner == NULL || pOwner->IsShutdown())
        return E_UNEXPECTED;

    m_pPane->m_pVerb->AddRef();
    *ppConsoleVerb = m_pPane->m_pVerb;
    return S_OK;
}

/* IHeaderCtrl */

static int
ColumnWidthToList(int nWidth)
{
    if (nWidth == AUTO_WIDTH)
        return LVSCW_AUTOSIZE;
    if (nWidth == HIDE_COLUMN)
        return 0;
    return nWidth < 0 ? LVSCW_AUTOSIZE : nWidth;
}

STDMETHODIMP
CViewConsoleObj::CHeader::InsertColumn(int nCol, LPCWSTR title, int nFormat, int nWidth)
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    if (title == NULL)
        return E_POINTER;

    int Count = Header_GetItemCount(ListView_GetHeader(pPane->m_hList));
    if (nCol < 0 || nCol > Count || Count >= MMC_MAX_RESULT_COLUMNS)
        return E_INVALIDARG;

    WCHAR Text[MMC_MAX_NAME_CHARS + 1];
    wcsncpy(Text, title, MMC_MAX_NAME_CHARS);
    Text[MMC_MAX_NAME_CHARS] = 0;

    LVCOLUMNW Column;
    memset(&Column, 0, sizeof(Column));
    Column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
    Column.pszText = Text;
    Column.fmt = nFormat & LVCFMT_JUSTIFYMASK;
    Column.cx = ColumnWidthToList(nWidth);
    if (Column.cx == LVSCW_AUTOSIZE)
        Column.cx = 100;
    int Index = (int)SendMessageW(pPane->m_hList, LVM_INSERTCOLUMNW, nCol, (LPARAM)&Column);
    if (Index < 0)
        return E_FAIL;
    if (nWidth == AUTO_WIDTH)
        SendMessageW(pPane->m_hList, LVM_SETCOLUMNWIDTH, Index, LVSCW_AUTOSIZE);
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CHeader::DeleteColumn(int nCol)
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    int Count = Header_GetItemCount(ListView_GetHeader(pPane->m_hList));
    if (nCol < 0 || nCol >= Count)
        return E_INVALIDARG;
    return SendMessageW(pPane->m_hList, LVM_DELETECOLUMN, nCol, 0) ? S_OK : E_FAIL;
}

STDMETHODIMP
CViewConsoleObj::CHeader::SetColumnText(int nCol, LPCWSTR title)
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    if (title == NULL)
        return E_POINTER;
    int Count = Header_GetItemCount(ListView_GetHeader(pPane->m_hList));
    if (nCol < 0 || nCol >= Count)
        return E_INVALIDARG;

    WCHAR Text[MMC_MAX_NAME_CHARS + 1];
    wcsncpy(Text, title, MMC_MAX_NAME_CHARS);
    Text[MMC_MAX_NAME_CHARS] = 0;
    LVCOLUMNW Column;
    memset(&Column, 0, sizeof(Column));
    Column.mask = LVCF_TEXT;
    Column.pszText = Text;
    return SendMessageW(pPane->m_hList, LVM_SETCOLUMNW, nCol, (LPARAM)&Column) ? S_OK : E_FAIL;
}

STDMETHODIMP
CViewConsoleObj::CHeader::GetColumnText(int nCol, LPOLESTR *pText)
{
    if (pText == NULL)
        return E_POINTER;
    *pText = NULL;
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    int Count = Header_GetItemCount(ListView_GetHeader(pPane->m_hList));
    if (nCol < 0 || nCol >= Count)
        return E_INVALIDARG;

    WCHAR Text[MMC_MAX_NAME_CHARS + 1];
    Text[0] = 0;
    LVCOLUMNW Column;
    memset(&Column, 0, sizeof(Column));
    Column.mask = LVCF_TEXT;
    Column.pszText = Text;
    Column.cchTextMax = MMC_MAX_NAME_CHARS;
    if (!SendMessageW(pPane->m_hList, LVM_GETCOLUMNW, nCol, (LPARAM)&Column))
        return E_FAIL;
    Text[MMC_MAX_NAME_CHARS] = 0;

    SIZE_T Bytes = (wcslen(Text) + 1) * sizeof(WCHAR);
    LPOLESTR pOut = (LPOLESTR)CoTaskMemAlloc(Bytes);
    if (pOut == NULL)
        return E_OUTOFMEMORY;
    memcpy(pOut, Text, Bytes);
    *pText = pOut;
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CHeader::SetColumnWidth(int nCol, int nWidth)
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    int Count = Header_GetItemCount(ListView_GetHeader(pPane->m_hList));
    if (nCol < 0 || nCol >= Count)
        return E_INVALIDARG;
    return SendMessageW(pPane->m_hList, LVM_SETCOLUMNWIDTH, nCol, ColumnWidthToList(nWidth)) ? S_OK : E_FAIL;
}

STDMETHODIMP
CViewConsoleObj::CHeader::GetColumnWidth(int nCol, int *pWidth)
{
    if (pWidth == NULL)
        return E_POINTER;
    *pWidth = 0;
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    int Count = Header_GetItemCount(ListView_GetHeader(pPane->m_hList));
    if (nCol < 0 || nCol >= Count)
        return E_INVALIDARG;
    *pWidth = (int)SendMessageW(pPane->m_hList, LVM_GETCOLUMNWIDTH, nCol, 0);
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CHeader::SetChangeTimeOut(ULONG uTimeout)
{
    return m_pView->Pane() ? E_NOTIMPL : E_UNEXPECTED;     /* filter bars are not built */
}

STDMETHODIMP
CViewConsoleObj::CHeader::SetColumnFilter(UINT nColumn, DWORD dwType, MMC_FILTERDATA *pFilterData)
{
    return m_pView->Pane() ? E_NOTIMPL : E_UNEXPECTED;
}

STDMETHODIMP
CViewConsoleObj::CHeader::GetColumnFilter(UINT nColumn, LPDWORD pdwType, MMC_FILTERDATA *pFilterData)
{
    /* no filter: the caller gets defined values, not what its variables held */
    if (pdwType)
        *pdwType = 0;
    if (pFilterData)
        memset(pFilterData, 0, sizeof(*pFilterData));
    return m_pView->Pane() ? E_NOTIMPL : E_UNEXPECTED;
}

/* IResultData */

STDMETHODIMP
CViewConsoleObj::CResult::InsertItem(RESULTDATAITEM *item)
{
    if (item == NULL)
        return E_POINTER;
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    if (item->bScopeItem)
        return E_INVALIDARG;

    if (pPane->m_Items.Count() >= MMC_MAX_SCOPE_ITEMS)
        return E_OUTOFMEMORY;

    CResultItem *pItem = new CResultItem();
    pItem->lParam = (item->mask & RDI_PARAM) ? item->lParam : 0;
    pItem->Image = (item->mask & RDI_IMAGE) ? item->nImage : MMC_IMAGECALLBACK;
    pItem->State = (item->mask & RDI_STATE) ? item->nState : 0;

    if (item->mask & RDI_STR)
    {
        if (item->str == MMC_TEXTCALLBACK)
        {
            pItem->StrIsCallback = TRUE;
        }
        else if (item->str == NULL)
        {
            delete pItem;
            return E_POINTER;
        }
        else
        {
            SIZE_T Len = wcsnlen(item->str, MMC_MAX_NAME_CHARS);
            pItem->Str = CAtlStringW(item->str, (int)Len);
        }
    }
    else
    {
        pItem->StrIsCallback = TRUE;
    }

    if (pItem->Image != MMC_IMAGECALLBACK && (pItem->Image < 0 || pItem->Image > MMC_MAX_IMAGE_INDEX))
    {
        delete pItem;
        return E_INVALIDARG;
    }

    pItem->Handle = pPane->m_Items.Allocate(pItem);
    if (pItem->Handle == 0)
    {
        delete pItem;
        return E_OUTOFMEMORY;
    }

    LVITEMW Lv;
    memset(&Lv, 0, sizeof(Lv));
    Lv.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM | LVIF_STATE;
    Lv.iItem = ((item->mask & RDI_INDEX) && item->nIndex >= 0) ? item->nIndex : 0x7FFFFFFF;
    Lv.pszText = LPSTR_TEXTCALLBACKW;
    Lv.iImage = (pItem->Image == MMC_IMAGECALLBACK) ? I_IMAGECALLBACK : pItem->Image;
    Lv.lParam = (LPARAM)pItem->Handle;
    Lv.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
    Lv.state = pItem->State & (LVIS_SELECTED | LVIS_FOCUSED);
    int Index = (int)SendMessageW(pPane->m_hList, LVM_INSERTITEMW, 0, (LPARAM)&Lv);
    if (Index < 0)
    {
        pPane->m_Items.Free(pItem->Handle);
        delete pItem;
        return E_FAIL;
    }

    /* the other columns are asked for when they are drawn */
    int Columns = Header_GetItemCount(ListView_GetHeader(pPane->m_hList));
    for (int c = 1; c < Columns; c++)
    {
        LVITEMW Sub;
        memset(&Sub, 0, sizeof(Sub));
        Sub.mask = LVIF_TEXT;
        Sub.iItem = Index;
        Sub.iSubItem = c;
        Sub.pszText = LPSTR_TEXTCALLBACKW;
        SendMessageW(pPane->m_hList, LVM_SETITEMW, 0, (LPARAM)&Sub);
    }

    item->itemID = pItem->Handle;
    item->nIndex = Index;
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::DeleteItem(HRESULTITEM itemID, int nCol)
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    CResultItem *pItem = (CResultItem *)pPane->m_Items.Lookup(itemID);
    if (pItem == NULL || pItem->IsScope)
        return E_INVALIDARG;

    int Index = pPane->IndexOfItem(itemID);
    if (Index >= 0)
        SendMessageW(pPane->m_hList, LVM_DELETEITEM, Index, 0);
    pPane->FreeItem(pItem);
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::FindItemByLParam(LPARAM lParam, HRESULTITEM *pItemID)
{
    if (pItemID == NULL)
        return E_POINTER;
    *pItemID = 0;
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;

    int Count = (int)SendMessageW(pPane->m_hList, LVM_GETITEMCOUNT, 0, 0);
    for (int i = 0; i < Count; i++)
    {
        LVITEMW Lv;
        memset(&Lv, 0, sizeof(Lv));
        Lv.mask = LVIF_PARAM;
        Lv.iItem = i;
        if (!SendMessageW(pPane->m_hList, LVM_GETITEMW, 0, (LPARAM)&Lv))
            continue;
        CResultItem *pItem = pPane->ItemFromLParam(Lv.lParam);
        if (pItem && !pItem->IsScope && pItem->lParam == lParam)
        {
            *pItemID = pItem->Handle;
            return S_OK;
        }
    }
    return E_FAIL;      /* not found */
}

STDMETHODIMP
CViewConsoleObj::CResult::DeleteAllRsltItems()
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    pPane->ClearList();
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::SetItem(RESULTDATAITEM *item)
{
    if (item == NULL)
        return E_POINTER;
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    CResultItem *pItem = (CResultItem *)pPane->m_Items.Lookup(item->itemID);
    if (pItem == NULL || pItem->IsScope || item->bScopeItem)
        return E_INVALIDARG;

    if (item->mask & RDI_STR)
    {
        if (item->nCol != 0)
            return E_INVALIDARG;        /* the other columns come from GetDisplayInfo */
        if (item->str == MMC_TEXTCALLBACK)
        {
            pItem->StrIsCallback = TRUE;
            pItem->Str.Empty();
        }
        else if (item->str == NULL)
        {
            return E_POINTER;
        }
        else
        {
            pItem->StrIsCallback = FALSE;
            pItem->Str = CAtlStringW(item->str, (int)wcsnlen(item->str, MMC_MAX_NAME_CHARS));
        }
    }
    if (item->mask & RDI_IMAGE)
    {
        if (item->nImage != MMC_IMAGECALLBACK && (item->nImage < 0 || item->nImage > MMC_MAX_IMAGE_INDEX))
            return E_INVALIDARG;
        pItem->Image = item->nImage;
    }
    if (item->mask & RDI_PARAM)
        pItem->lParam = item->lParam;
    if (item->mask & RDI_STATE)
        pItem->State = item->nState;

    int Index = pPane->IndexOfItem(pItem->Handle);
    if (Index < 0)
        return E_FAIL;

    LVITEMW Lv;
    memset(&Lv, 0, sizeof(Lv));
    Lv.iItem = Index;
    Lv.mask = LVIF_IMAGE | LVIF_STATE;
    Lv.iImage = (pItem->Image == MMC_IMAGECALLBACK) ? I_IMAGECALLBACK : pItem->Image;
    Lv.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
    Lv.state = pItem->State & (LVIS_SELECTED | LVIS_FOCUSED);
    SendMessageW(pPane->m_hList, LVM_SETITEMW, 0, (LPARAM)&Lv);
    SendMessageW(pPane->m_hList, LVM_REDRAWITEMS, Index, Index);
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::GetItem(RESULTDATAITEM *item)
{
    if (item == NULL)
        return E_POINTER;
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;

    CResultItem *pItem = NULL;
    if (item->mask & RDI_INDEX)
    {
        LVITEMW Lv;
        memset(&Lv, 0, sizeof(Lv));
        Lv.mask = LVIF_PARAM;
        Lv.iItem = item->nIndex;
        if (!SendMessageW(pPane->m_hList, LVM_GETITEMW, 0, (LPARAM)&Lv))
            return E_INVALIDARG;
        pItem = pPane->ItemFromLParam(Lv.lParam);
    }
    else
    {
        pItem = (CResultItem *)pPane->m_Items.Lookup(item->itemID);
    }
    if (pItem == NULL)
        return E_INVALIDARG;

    item->itemID = pItem->Handle;
    item->bScopeItem = pItem->IsScope;
    item->nIndex = pPane->IndexOfItem(pItem->Handle);
    if (item->mask & RDI_PARAM)
        item->lParam = pItem->IsScope ? 0 : pItem->lParam;
    if (item->mask & RDI_IMAGE)
        item->nImage = pItem->Image;
    if (item->mask & RDI_STATE)
    {
        item->nState = pItem->State & ~(LVIS_SELECTED | LVIS_FOCUSED);
        UINT Live = (UINT)SendMessageW(pPane->m_hList, LVM_GETITEMSTATE, item->nIndex, LVIS_SELECTED | LVIS_FOCUSED);
        item->nState |= Live;
    }
    if (item->mask & RDI_STR)
    {
        /* only column 0 text stored by the snap-in; the buffer is the console's, valid until the next call */
        item->str = pItem->StrIsCallback ? MMC_TEXTCALLBACK : (LPOLESTR)pItem->Str.GetString();
    }
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::GetNextItem(RESULTDATAITEM *item)
{
    if (item == NULL)
        return E_POINTER;
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;

    /* nIndex is the item to start after (-1: from the top); nState selects: 0 = any item, else items with that state */
    UINT Flags = LVNI_ALL;
    if (item->nState & LVIS_SELECTED)
        Flags |= LVNI_SELECTED;
    if (item->nState & LVIS_FOCUSED)
        Flags |= LVNI_FOCUSED;

    int Start = (item->mask & RDI_INDEX) ? item->nIndex : -1;
    int Count = (int)SendMessageW(pPane->m_hList, LVM_GETITEMCOUNT, 0, 0);
    if (Start < -1 || Start >= Count)
        return E_INVALIDARG;

    int Next = (int)SendMessageW(pPane->m_hList, LVM_GETNEXTITEM, Start, Flags);
    if (Next < 0)
        return S_FALSE;

    LVITEMW Lv;
    memset(&Lv, 0, sizeof(Lv));
    Lv.mask = LVIF_PARAM;
    Lv.iItem = Next;
    if (!SendMessageW(pPane->m_hList, LVM_GETITEMW, 0, (LPARAM)&Lv))
        return E_FAIL;
    CResultItem *pItem = pPane->ItemFromLParam(Lv.lParam);
    if (pItem == NULL)
        return E_FAIL;

    item->itemID = pItem->Handle;
    item->nIndex = Next;
    item->bScopeItem = pItem->IsScope;
    if (item->mask & RDI_PARAM)
        item->lParam = pItem->IsScope ? 0 : pItem->lParam;
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::ModifyItemState(int nIndex, HRESULTITEM itemID, UINT uAdd, UINT uRemove)
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;

    int Index = nIndex;
    if (itemID != 0)
    {
        CResultItem *pItem = (CResultItem *)pPane->m_Items.Lookup(itemID);
        if (pItem == NULL)
            return E_INVALIDARG;
        Index = pPane->IndexOfItem(itemID);
    }
    int Count = (int)SendMessageW(pPane->m_hList, LVM_GETITEMCOUNT, 0, 0);
    if (Index < 0 || Index >= Count)
        return E_INVALIDARG;

    UINT Mask = LVIS_SELECTED | LVIS_FOCUSED;
    UINT Add = uAdd & Mask;
    UINT Remove = uRemove & Mask;
    if (Add)
        ListView_SetItemState(pPane->m_hList, Index, Add, Add);
    if (Remove)
        ListView_SetItemState(pPane->m_hList, Index, 0, Remove);
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::ModifyViewStyle(MMC_RESULT_VIEW_STYLE add, MMC_RESULT_VIEW_STYLE remove)
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;

    LONG_PTR Style = GetWindowLongPtrW(pPane->m_hList, GWL_STYLE);
    DWORD Bits[3][2] = { { MMC_SINGLESEL, LVS_SINGLESEL }, { MMC_SHOWSELALWAYS, LVS_SHOWSELALWAYS }, { MMC_NOSORTHEADER, LVS_NOSORTHEADER } };
    for (int i = 0; i < 3; i++)
    {
        if (remove & Bits[i][0])
            Style &= ~(LONG_PTR)Bits[i][1];
        if (add & Bits[i][0])
            Style |= (LONG_PTR)Bits[i][1];
    }
    SetWindowLongPtrW(pPane->m_hList, GWL_STYLE, Style);
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::SetViewMode(long lViewMode)
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;

    DWORD ListStyle;
    switch (lViewMode)
    {
        case MMCLV_VIEWSTYLE_ICON: ListStyle = LVS_ICON; break;
        case MMCLV_VIEWSTYLE_REPORT: ListStyle = LVS_REPORT; break;
        case MMCLV_VIEWSTYLE_SMALLICON: ListStyle = LVS_SMALLICON; break;
        case MMCLV_VIEWSTYLE_LIST: ListStyle = LVS_LIST; break;
        default: return E_INVALIDARG;
    }
    LONG_PTR Style = GetWindowLongPtrW(pPane->m_hList, GWL_STYLE);
    Style = (Style & ~(LONG_PTR)LVS_TYPEMASK) | ListStyle;
    SetWindowLongPtrW(pPane->m_hList, GWL_STYLE, Style);
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::GetViewMode(long *lViewMode)
{
    if (lViewMode == NULL)
        return E_POINTER;
    *lViewMode = MMCLV_VIEWSTYLE_REPORT;
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;

    switch (GetWindowLongPtrW(pPane->m_hList, GWL_STYLE) & LVS_TYPEMASK)
    {
        case LVS_ICON: *lViewMode = MMCLV_VIEWSTYLE_ICON; break;
        case LVS_SMALLICON: *lViewMode = MMCLV_VIEWSTYLE_SMALLICON; break;
        case LVS_LIST: *lViewMode = MMCLV_VIEWSTYLE_LIST; break;
        default: *lViewMode = MMCLV_VIEWSTYLE_REPORT; break;
    }
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::UpdateItem(HRESULTITEM itemID)
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    if (pPane->m_Items.Lookup(itemID) == NULL)
        return E_INVALIDARG;
    int Index = pPane->IndexOfItem(itemID);
    if (Index < 0)
        return E_FAIL;
    SendMessageW(pPane->m_hList, LVM_UPDATE, Index, 0);
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::Sort(int nColumn, DWORD dwSortOptions, LPARAM lUserParam)
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    int Columns = Header_GetItemCount(ListView_GetHeader(pPane->m_hList));
    if (nColumn < 0 || nColumn >= Columns)
        return E_INVALIDARG;

    pPane->m_SortColumn = nColumn;
    pPane->m_bSortDescending = (dwSortOptions & RSI_DESCENDING) ? TRUE : FALSE;
    /* Sorting by the text of the column; a snap-in specific comparison (IResultDataCompare) is not used */
    pPane->SortList();
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::SetDescBarText(LPOLESTR DescText)
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    /* the description bar belongs to the program; it is not wired to the snap-in yet */
    return S_OK;
}

STDMETHODIMP
CViewConsoleObj::CResult::SetItemCount(int nItemCount, DWORD dwOptions)
{
    return m_pView->Pane() ? E_NOTIMPL : E_UNEXPECTED;     /* virtual lists are not built */
}

STDMETHODIMP
CViewConsoleObj::CResult::RenameResultItem(HRESULTITEM itemID)
{
    CResultPane *pPane = m_pView->Pane();
    if (pPane == NULL)
        return E_UNEXPECTED;
    CResultItem *pItem = (CResultItem *)pPane->m_Items.Lookup(itemID);
    if (pItem == NULL || pItem->IsScope)
        return E_INVALIDARG;
    int Index = pPane->IndexOfItem(itemID);
    if (Index < 0)
        return E_FAIL;
    SendMessageW(pPane->m_hList, LVM_EDITLABELW, Index, 0);
    return S_OK;
}

/* ---- CResultPane ---- */

CResultPane::CResultPane(CScopeTree *pTree, IResultHost *pHost)
    : m_pTree(pTree)
    , m_pHost(pHost)
    , m_hList(NULL)
    , m_hParent(NULL)
    , m_hOcxHost(NULL)
    , m_hSmall(NULL)
    , m_hLarge(NULL)
    , m_Slots(NULL)
    , m_SlotCount(0)
    , m_pVerb(new CVerbObj())
    , m_CurrentNode(0)
    , m_pCurOwner(NULL)
    , m_pCurComponent(NULL)
    , m_pCurDataObject(NULL)
    , m_pControl(NULL)
    , m_pControlSite(NULL)
    , m_bShowing(FALSE)
    , m_SortColumn(0)
    , m_bSortDescending(FALSE)
    , m_hControlWnd(NULL)
    , m_hGuardedHost(NULL)
{
    SetRectEmpty(&m_Rect);
}

CResultPane::~CResultPane()
{
    Detach();
    m_pVerb->Disconnect();
    m_pVerb->Release();
}

BOOL
CResultPane::Attach(HWND hList, HWND hOcxParent, PCWSTR pszDefaultColumn)
{
    if (hList == NULL || !IsWindow(hList))
        return FALSE;

    m_hList = hList;
    m_hParent = hOcxParent;
    m_DefaultColumn = pszDefaultColumn ? pszDefaultColumn : L"";

    m_hSmall = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 8, 8);
    m_hLarge = ImageList_Create(32, 32, ILC_COLOR32 | ILC_MASK, 8, 8);
    if (m_hSmall && m_hLarge)
    {
        SendMessageW(m_hList, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)m_hSmall);
        SendMessageW(m_hList, LVM_SETIMAGELIST, LVSIL_NORMAL, (LPARAM)m_hLarge);
    }

    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = g_OcxHostClass;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&wc);        /* already registered is fine */

    return TRUE;
}

void
CResultPane::Detach()
{
    CBusyScope Busy;
    HideCurrent();

    /* every component of this view goes, in the order of the design: Destroy first */
    while (m_SlotCount != 0)
        DropSlot(&m_Slots[m_SlotCount - 1], TRUE);
    free(m_Slots);
    m_Slots = NULL;

    if (m_hList && IsWindow(m_hList))
    {
        SendMessageW(m_hList, LVM_SETIMAGELIST, LVSIL_SMALL, 0);
        SendMessageW(m_hList, LVM_SETIMAGELIST, LVSIL_NORMAL, 0);
    }
    if (m_hSmall)
        ImageList_Destroy(m_hSmall);
    if (m_hLarge)
        ImageList_Destroy(m_hLarge);
    m_hSmall = m_hLarge = NULL;
    m_hList = NULL;
    m_hParent = NULL;
}

void
CResultPane::SetRect(const RECT *pRect)
{
    m_Rect = *pRect;
    if (m_hList && IsWindow(m_hList))
        MoveWindow(m_hList, pRect->left, pRect->top, pRect->right - pRect->left, pRect->bottom - pRect->top, TRUE);
    LayoutControl();
}

void
CResultPane::LayoutControl()
{
    if (m_hOcxHost && IsWindow(m_hOcxHost))
        MoveWindow(m_hOcxHost, m_Rect.left, m_Rect.top, m_Rect.right - m_Rect.left, m_Rect.bottom - m_Rect.top, TRUE);
}

CResultPane::SLOT *
CResultPane::FindSlot(CSnapinInstance *pInstance)
{
    for (SIZE_T i = 0; i < m_SlotCount; i++)
    {
        if (m_Slots[i].pInstance == pInstance)
            return &m_Slots[i];
    }
    return NULL;
}

HRESULT
CResultPane::GetComponent(CSnapinInstance *pInstance, SLOT **ppSlot)
{
    CBusyScope Busy;
    *ppSlot = FindSlot(pInstance);
    if (*ppSlot)
        return S_OK;

    if (pInstance->IsShutdown())
        return E_UNEXPECTED;

    IComponent *pComponent = NULL;
    HRESULT hr = pInstance->CreateComponent(&pComponent);
    if (FAILED(hr))
        return hr;

    SLOT *pNew = (SLOT *)realloc(m_Slots, (m_SlotCount + 1) * sizeof(SLOT));
    if (pNew == NULL)
    {
        pInstance->RemoveComponent(pComponent);
        pComponent->Release();
        return E_OUTOFMEMORY;
    }
    m_Slots = pNew;

    CViewConsoleObj *pConsole = new CViewConsoleObj(pInstance, this);
    SLOT &Slot = m_Slots[m_SlotCount];
    Slot.pInstance = pInstance;
    Slot.pComponent = pComponent;
    Slot.pConsole = pConsole;
    Slot.bActive = FALSE;
    m_SlotCount++;
    pInstance->AddObserver(this);

    /* The slot exists before the snap-in is called: Initialize can call back */
    IConsole2 *pConsole2 = static_cast<IConsole2 *>(pConsole);
    hr = pComponent->Initialize(pConsole2);
    if (FAILED(hr))
    {
        SLOT *pFound = FindSlot(pInstance);
        if (pFound)
            DropSlot(pFound, TRUE);
        *ppSlot = NULL;
        return hr;
    }

    *ppSlot = FindSlot(pInstance);
    return *ppSlot ? S_OK : E_UNEXPECTED;
}

void
CResultPane::DropSlot(SLOT *pSlot, BOOL bCallSnapin)
{
    SLOT Copy = *pSlot;
    SIZE_T Index = (SIZE_T)(pSlot - m_Slots);
    for (SIZE_T i = Index + 1; i < m_SlotCount; i++)
        m_Slots[i - 1] = m_Slots[i];
    m_SlotCount--;

    if (m_pCurOwner == Copy.pInstance)
    {
        m_pCurOwner = NULL;
        m_pCurComponent = NULL;
    }

    Copy.pInstance->RemoveObserver(this);
    if (bCallSnapin && !Copy.pInstance->IsShutdown())
        Copy.pInstance->RemoveComponent(Copy.pComponent);

    Copy.pConsole->DetachPane();
    Copy.pConsole->Release();
    Copy.pComponent->Release();
}

void
CResultPane::InstanceShutdown(CSnapinInstance *pInstance)
{
    SLOT *pSlot = FindSlot(pInstance);
    if (pSlot == NULL)
        return;

    BOOL bCurrent = (m_pCurOwner == pInstance);
    if (bCurrent)
    {
        /* what the snap-in showed goes; nothing is sent to it */
        if (m_pCurDataObject)
        {
            m_pCurDataObject->Release();
            m_pCurDataObject = NULL;
        }
        DestroyControl();
        ClearList();
        m_CurrentNode = 0;
    }
    DropSlot(pSlot, FALSE);
}

HRESULT
CResultPane::Notify(IDataObject *pDataObject, MMC_NOTIFY_TYPE Event, LPARAM Arg, LPARAM Param)
{
    CBusyScope Busy;
    if (m_pCurOwner == NULL || m_pCurComponent == NULL || m_pCurOwner->IsShutdown())
        return E_UNEXPECTED;

    /* The call can end in something that drops the slot: keep the component alive while it runs */
    IComponent *pComponent = m_pCurComponent;
    pComponent->AddRef();
    HRESULT hr = pComponent->Notify(pDataObject, Event, Arg, Param);
    pComponent->Release();
    return hr;
}

void
CResultPane::Activate(BOOL bActivate)
{
    CBusyScope Busy;

    /* The window procedure can get WM_MDIACTIVATE twice for one change (measured here: two FALSE and two TRUE for one
       switch of windows). The snap-in hears each change once, and hears that the window is not active only after it was
       told that it is: what was told is kept for each component, not for the pane. */
    if (m_CurrentNode == 0 || m_pCurDataObject == NULL || m_pCurOwner == NULL)
        return;
    SLOT *pSlot = FindSlot(m_pCurOwner);
    if (pSlot == NULL || pSlot->bActive == bActivate)
        return;
    pSlot->bActive = bActivate;

    IDataObject *pDataObject = m_pCurDataObject;
    pDataObject->AddRef();
    Notify(pDataObject, MMCN_ACTIVATE, bActivate ? TRUE : FALSE, 0);
    pDataObject->Release();
}

int
CResultPane::IndexOfItem(LONG_PTR Handle) const
{
    LVFINDINFOW Find;
    memset(&Find, 0, sizeof(Find));
    Find.flags = LVFI_PARAM;
    Find.lParam = (LPARAM)Handle;
    return (int)SendMessageW(m_hList, LVM_FINDITEMW, (WPARAM)-1, (LPARAM)&Find);
}

int
CResultPane::ItemCount() const
{
    return m_hList ? (int)SendMessageW(m_hList, LVM_GETITEMCOUNT, 0, 0) : 0;
}

void
CResultPane::FreeItem(CResultItem *pItem)
{
    m_Items.Free(pItem->Handle);
    delete pItem;
}

void
CResultPane::ClearList()
{
    if (m_hList == NULL)
        return;

    /* the rows go first, then the records they point to */
    int Count = (int)SendMessageW(m_hList, LVM_GETITEMCOUNT, 0, 0);
    CPtrVec<CResultItem> Items;
    for (int i = 0; i < Count; i++)
    {
        LVITEMW Lv;
        memset(&Lv, 0, sizeof(Lv));
        Lv.mask = LVIF_PARAM;
        Lv.iItem = i;
        if (SendMessageW(m_hList, LVM_GETITEMW, 0, (LPARAM)&Lv))
        {
            CResultItem *pItem = ItemFromLParam(Lv.lParam);
            if (pItem)
                Items.Add(pItem);
        }
    }
    SendMessageW(m_hList, LVM_DELETEALLITEMS, 0, 0);
    for (SIZE_T i = 0; i < Items.Count(); i++)
        FreeItem(Items.At(i));
}

/*
 * The window of the control gets its messages from the message loop, not from the host: a handler of the control can
 * run a modal loop (a dialog, a popup menu). Its window procedure is wrapped, so that the time it runs counts as a
 * call into the snap-in's code.
 */
static const WCHAR g_GuardProp[] = L"MmcHostControlProc";

static LRESULT CALLBACK
ControlGuardProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    WNDPROC pOrig = (WNDPROC)GetPropW(hWnd, g_GuardProp);
    if (pOrig == NULL)
        return DefWindowProcW(hWnd, Msg, wParam, lParam);

    if (Msg == WM_NCDESTROY)
    {
        SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR)pOrig);
        RemovePropW(hWnd, g_GuardProp);
    }

    CBusyScope Busy;
    return CallWindowProcW(pOrig, hWnd, Msg, wParam, lParam);
}

static BOOL
GuardWindow(HWND hWnd)
{
    if (hWnd == NULL || !IsWindow(hWnd) || GetPropW(hWnd, g_GuardProp) != NULL)
        return FALSE;
    WNDPROC pOrig = (WNDPROC)GetWindowLongPtrW(hWnd, GWLP_WNDPROC);
    if (!SetPropW(hWnd, g_GuardProp, (HANDLE)pOrig))
        return FALSE;
    SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR)ControlGuardProc);
    return TRUE;
}

/* A window procedure put on top of ours in the meantime (or taken away again) is left alone. */
static void
UnguardWindow(HWND hWnd)
{
    if (hWnd == NULL || !IsWindow(hWnd))
        return;
    WNDPROC pOrig = (WNDPROC)GetPropW(hWnd, g_GuardProp);
    if (pOrig == NULL)
        return;
    if ((WNDPROC)GetWindowLongPtrW(hWnd, GWLP_WNDPROC) == ControlGuardProc)
    {
        SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR)pOrig);
        RemovePropW(hWnd, g_GuardProp);
    }
    /* else: another procedure sits on top of the wrapper and the wrapper stays in the chain; it needs its property to
       find the procedure below it, so both stay until the window goes (the wrapper takes the property off then) */
}

void
CResultPane::GuardControlWindow()
{
    IOleInPlaceObject *pInPlace = NULL;
    HWND hWnd = NULL;

    /* the window that holds the control: the layout of it reaches the control, and so do its other messages */
    if (GuardWindow(m_hOcxHost))
        m_hGuardedHost = m_hOcxHost;

    if (m_pControl == NULL || FAILED(m_pControl->QueryInterface(IID_IOleInPlaceObject, (void **)&pInPlace)))
        return;
    if (SUCCEEDED(pInPlace->GetWindow(&hWnd)) && GuardWindow(hWnd))
        m_hControlWnd = hWnd;
    pInPlace->Release();
}

void
CResultPane::UnguardControlWindow()
{
    UnguardWindow(m_hControlWnd);
    m_hControlWnd = NULL;
    UnguardWindow(m_hGuardedHost);
    m_hGuardedHost = NULL;
}

void
CResultPane::DeleteSafely(CResultPane *pPane)
{
    if (pPane == NULL)
        return;
    /* a pane whose window is closed under a call that it made is freed when the call has returned */
    CHostBusy::WhenIdle(DeleteThunk, pPane);
}

void
CResultPane::DeleteThunk(void *pArg)
{
    delete (CResultPane *)pArg;
}

void
CResultPane::DestroyControl()
{
    CBusyScope Busy;
    UnguardControlWindow();
    if (m_hOcxHost)
    {
        if (IsWindow(m_hOcxHost))
            DestroyWindow(m_hOcxHost);
        m_hOcxHost = NULL;
    }
    if (m_pControlSite)
    {
        m_pControlSite->Release();
        m_pControlSite = NULL;
    }
    if (m_pControl)
    {
        m_pControl->Release();
        m_pControl = NULL;
    }
}

HRESULT
CResultPane::CreateControl(PCWSTR pszClsid, IUnknown *pUnkControl, IDataObject *pDataObject)
{
    CBusyScope Busy;

    /* The class id comes from the snap-in: only a string that parses as one is handed on. */
    CLSID Clsid;
    WCHAR szCanonical[40];
    if (pUnkControl == NULL)
    {
        if (pszClsid == NULL || FAILED(CLSIDFromString((LPOLESTR)pszClsid, &Clsid)))
            return E_INVALIDARG;
        /* what ATL gets is the class id in the one written form, not the text the snap-in wrote (a program id, say) */
        if (StringFromGUID2(Clsid, szCanonical, ARRAYSIZE(szCanonical)) == 0)
            return E_INVALIDARG;
        pszClsid = szCanonical;
    }

    HMODULE hAtl = LoadLibraryW(L"atl.dll");
    if (hAtl == NULL)
        return HRESULT_FROM_WIN32(GetLastError());

    PFN_AtlAxCreateControlEx pCreate = (PFN_AtlAxCreateControlEx)GetProcAddress(hAtl, "AtlAxCreateControlEx");
    PFN_AtlAxAttachControl pAttach = (PFN_AtlAxAttachControl)GetProcAddress(hAtl, "AtlAxAttachControl");
    PFN_AtlAxWinInit pInit = (PFN_AtlAxWinInit)GetProcAddress(hAtl, "AtlAxWinInit");
    if (pCreate == NULL || pAttach == NULL || pInit == NULL)
        return E_NOTIMPL;
    pInit();

    m_hOcxHost = CreateWindowExW(0, g_OcxHostClass, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                 m_Rect.left, m_Rect.top, m_Rect.right - m_Rect.left, m_Rect.bottom - m_Rect.top,
                                 m_hParent, NULL, GetModuleHandleW(NULL), NULL);
    if (m_hOcxHost == NULL)
        return HRESULT_FROM_WIN32(GetLastError());

    IUnknown *pControl = NULL, *pSite = NULL;
    HRESULT hr;
    if (pUnkControl)
    {
        /* the snap-in made the control itself: the console only puts it into a site and shows it */
        pControl = pUnkControl;
        pControl->AddRef();
        hr = pAttach(pControl, m_hOcxHost, &pSite);
    }
    else
        hr = pCreate(pszClsid, m_hOcxHost, NULL, &pSite, &pControl, IID_NULL, NULL);
    if (FAILED(hr) || pControl == NULL)
    {
        if (pSite)
            pSite->Release();
        if (pControl)
            pControl->Release();
        DestroyWindow(m_hOcxHost);
        m_hOcxHost = NULL;
        return FAILED(hr) ? hr : E_FAIL;
    }

    m_pControl = pControl;
    m_pControlSite = pSite;
    GuardControlWindow();
    ShowWindow(m_hOcxHost, SW_SHOW);

    /* A control the console created from a class id is handed to the snap-in to set up. A control that the snap-in made
       itself is already set up, and gets no such message. */
    if (pUnkControl == NULL)
        Notify(pDataObject, MMCN_INITOCX, 0, (LPARAM)m_pControl);
    return S_OK;
}

void
CResultPane::HideCurrent()
{
    CBusyScope Busy;
    if (m_CurrentNode == 0)
        return;

    LONG_PTR Node = m_CurrentNode;
    IDataObject *pDataObject = m_pCurDataObject;
    m_pCurDataObject = NULL;
    m_CurrentNode = 0;

    if (m_pCurOwner && m_pCurComponent && !m_pCurOwner->IsShutdown())
    {
        /* selection first goes away, then the pane is hidden */
        m_pVerb->Reset();
        Notify(pDataObject, MMCN_SHOW, FALSE, (LPARAM)Node);
    }

    if (pDataObject)
        pDataObject->Release();

    DestroyControl();
    ClearList();
    ShowWindow(m_hList, SW_HIDE);
    m_pCurOwner = NULL;
    m_pCurComponent = NULL;
}

void
CResultPane::AddScopeRows(CScopeNode *pNode)
{
    CScopeNode *pChild = pNode->FirstChild;
    while (pChild)
    {
        LONG_PTR ChildHandle = pChild->Handle;
        CResultItem *pItem = new CResultItem();
        pItem->IsScope = TRUE;
        pItem->ScopeHandle = ChildHandle;
        pItem->Image = MMC_IMAGECALLBACK;
        pItem->Handle = m_Items.Allocate(pItem);
        if (pItem->Handle == 0)
        {
            delete pItem;
            return;
        }

        CAtlStringW Name;
        m_pTree->GetDisplayName(pChild, Name);

        LVITEMW Lv;
        memset(&Lv, 0, sizeof(Lv));
        Lv.mask = LVIF_TEXT | LVIF_PARAM;
        Lv.iItem = 0x7FFFFFFF;
        Lv.pszText = (LPWSTR)Name.GetString();
        Lv.lParam = (LPARAM)pItem->Handle;
        pItem->Str = Name;
        if (SendMessageW(m_hList, LVM_INSERTITEMW, 0, (LPARAM)&Lv) < 0)
            FreeItem(pItem);

        /* the tree may have changed while the snap-in answered for its name */
        pChild = m_pTree->Find(ChildHandle);
        if (pChild == NULL)
            return;
        pChild = pChild->Next;
    }
}

HRESULT
CResultPane::ShowNode(LONG_PTR Handle)
{
    CBusyScope Busy;
    if (m_hList == NULL)
        return E_UNEXPECTED;

    if (Handle == m_CurrentNode && Handle != 0)
        return S_OK;

    HideCurrent();
    if (Handle == 0)
        return S_OK;

    CScopeNode *pNode = m_pTree->Find(Handle);
    if (pNode == NULL)
        return E_INVALIDARG;

    CSnapinInstance *pOwner = pNode->Owner;
    if (pOwner == NULL)
    {
        /* a node without a snap-in: only its child nodes */
        m_CurrentNode = 0;
        ShowWindow(m_hList, SW_SHOW);
        AddScopeRows(pNode);
        return S_OK;
    }

    SLOT *pSlot = NULL;
    HRESULT hr = GetComponent(pOwner, &pSlot);
    if (FAILED(hr))
        return hr;

    MMC_COOKIE Cookie = pNode->Cookie;
    IComponent *pComponent = pSlot->pComponent;

    m_pCurOwner = pOwner;
    m_pCurComponent = pComponent;
    m_CurrentNode = Handle;
    m_pVerb->Reset();

    /* the data object of the scope item, kept until the pane is hidden again */
    IDataObject *pDataObject = NULL;
    hr = pComponent->QueryDataObject(Cookie, CCT_SCOPE, &pDataObject);
    if (FAILED(hr) || pDataObject == NULL)
    {
        m_pCurOwner = NULL;
        m_pCurComponent = NULL;
        m_CurrentNode = 0;
        return FAILED(hr) ? hr : E_FAIL;
    }
    m_pCurDataObject = pDataObject;

    /* what kind of view: the list, or a control */
    BOOL bControl = FALSE;
    WCHAR ControlId[MMC_MAX_VIEW_TYPE_CHARS + 1];
    ControlId[0] = 0;
    long ViewOptions = MMC_VIEW_OPTIONS_NONE;
    IUnknown *pUnkControl = NULL;   /* IComponent2: the control the snap-in made (we own this reference) */

    IComponent2 *pComponent2 = NULL;
    if (SUCCEEDED(pComponent->QueryInterface(IID_IComponent2, (void **)&pComponent2)))
    {
        RESULT_VIEW_TYPE_INFO Info;
        memset(&Info, 0, sizeof(Info));
        HRESULT hr2 = pComponent2->GetResultViewType2(Cookie, &Info);
        if (hr2 == S_OK)
        {
            ViewOptions = (long)Info.dwMiscOptions;
            /* For a control view of IComponent2 the snap-in creates the control itself and returns it in pUnkControl; the
               description string is no class id. See the public pages "RESULT_VIEW_TYPE_INFO structure (mmc.h)" and
               "MMCN_INITOCX message": the latter is for the IComponent view type string only. */
            if (Info.eViewType == MMC_VIEW_TYPE_OCX && Info.pUnkControl)
            {
                pUnkControl = Info.pUnkControl;
                Info.pUnkControl = NULL;
                bControl = TRUE;
            }
        }
        if (Info.pUnkControl)
            Info.pUnkControl->Release();
        if (Info.pstrPersistableViewDescription)
            CoTaskMemFree(Info.pstrPersistableViewDescription);
        pComponent2->Release();
    }
    else
    {
        LPOLESTR pszType = NULL;
        long Options = 0;
        HRESULT hr2 = pComponent->GetResultViewType(Cookie, &pszType, &Options);
        if (hr2 == S_OK && pszType)
        {
            ViewOptions = Options;
            if (pszType[0] == L'{')
            {
                wcsncpy(ControlId, pszType, MMC_MAX_VIEW_TYPE_CHARS);
                ControlId[MMC_MAX_VIEW_TYPE_CHARS] = 0;
                bControl = TRUE;
            }
        }
        if (pszType)
            CoTaskMemFree(pszType);
    }

    /* the node may have gone while the snap-in answered */
    if (m_CurrentNode != Handle || m_pCurOwner != pOwner)
    {
        if (pUnkControl)
            pUnkControl->Release();
        return E_UNEXPECTED;
    }

    ClearList();
    while (Header_GetItemCount(ListView_GetHeader(m_hList)) > 0)
    {
        if (!SendMessageW(m_hList, LVM_DELETECOLUMN, 0, 0))
            break;
    }

    /* images first, then the pane is shown */
    CResultImages *pImages = new CResultImages(pOwner, this);
    Notify(pDataObject, MMCN_ADD_IMAGES, (LPARAM)static_cast<IImageList *>(pImages), (LPARAM)Handle);
    pImages->Disconnect();
    pImages->Release();

    if (bControl)
    {
        ShowWindow(m_hList, SW_HIDE);
        hr = CreateControl(ControlId, pUnkControl, pDataObject);
        if (FAILED(hr))
        {
            /* the snap-in's control is not there: the pane shows an empty list instead */
            bControl = FALSE;
        }
    }
    if (pUnkControl)
        pUnkControl->Release();

    if (!bControl)
    {
        ShowWindow(m_hList, SW_SHOW);
        CScopeNode *pCurrent = m_pTree->Find(Handle);
        if (pCurrent && !(ViewOptions & MMC_VIEW_OPTIONS_EXCLUDE_SCOPE_ITEMS_FROM_LIST))
            AddScopeRows(pCurrent);
    }

    if (m_CurrentNode != Handle || m_pCurOwner != pOwner)
        return E_UNEXPECTED;

    m_bShowing = TRUE;
    Notify(pDataObject, MMCN_SHOW, TRUE, (LPARAM)Handle);
    m_bShowing = FALSE;

    if (m_CurrentNode != Handle || m_pCurOwner != pOwner)
        return E_UNEXPECTED;

    if (m_hOcxHost && IsWindow(m_hOcxHost))
        LayoutControl();

    if (!bControl && Header_GetItemCount(ListView_GetHeader(m_hList)) == 0)
    {
        LVCOLUMNW Column;
        memset(&Column, 0, sizeof(Column));
        Column.mask = LVCF_TEXT | LVCF_WIDTH;
        Column.pszText = (LPWSTR)m_DefaultColumn.GetString();
        Column.cx = 200;
        SendMessageW(m_hList, LVM_INSERTCOLUMNW, 0, (LPARAM)&Column);
    }

    /* the scope item is selected */
    m_pVerb->Reset();
    Notify(pDataObject, MMCN_SELECT, MAKELONG(TRUE, TRUE), 0);
    return S_OK;
}

void
CResultPane::NodeDeleting(LONG_PTR Handle)
{
    if (Handle != 0 && Handle == m_CurrentNode)
        HideCurrent();
}

HRESULT
CResultPane::ViewChange(IDataObject *pDataObject, LPARAM Data, LONG_PTR Hint)
{
    CBusyScope Busy;
    if (m_CurrentNode == 0 || m_pCurOwner == NULL)
        return S_FALSE;
    return Notify(pDataObject, MMCN_VIEW_CHANGE, Data, (LPARAM)Hint);
}

HRESULT
CResultPane::Refresh()
{
    CBusyScope Busy;
    if (m_CurrentNode == 0 || m_pCurOwner == NULL || m_pCurDataObject == NULL)
        return S_FALSE;
    return Notify(m_pCurDataObject, MMCN_REFRESH, 0, 0);
}

HRESULT
CResultPane::SendSelect(CResultItem *pItem, BOOL bSelect)
{
    CBusyScope Busy;
    if (m_pCurOwner == NULL || m_pCurComponent == NULL)
        return E_UNEXPECTED;

    IDataObject *pDataObject = NULL;
    HRESULT hr;
    if (pItem->IsScope)
    {
        hr = m_pCurComponent->QueryDataObject(0, CCT_SCOPE, &pDataObject);
    }
    else
    {
        hr = m_pCurComponent->QueryDataObject((MMC_COOKIE)pItem->lParam, CCT_RESULT, &pDataObject);
    }
    if (FAILED(hr) || pDataObject == NULL)
        return FAILED(hr) ? hr : E_FAIL;

    if (bSelect)
        m_pVerb->Reset();
    hr = Notify(pDataObject, MMCN_SELECT, MAKELONG(pItem->IsScope ? TRUE : FALSE, bSelect ? TRUE : FALSE), 0);
    pDataObject->Release();
    return hr;
}

HRESULT
CResultPane::ItemText(CResultItem *pItem, int nCol, CAtlStringW &Text)
{
    CBusyScope Busy;
    Text.Empty();

    if (pItem->IsScope)
    {
        if (nCol == 0)
            Text = pItem->Str;
        return S_OK;
    }

    if (nCol == 0 && !pItem->StrIsCallback)
    {
        Text = pItem->Str;
        return S_OK;
    }

    if (m_pCurOwner == NULL || m_pCurComponent == NULL || m_pCurOwner->IsShutdown())
        return E_UNEXPECTED;

    RESULTDATAITEM Rdi;
    memset(&Rdi, 0, sizeof(Rdi));
    Rdi.mask = RDI_STR;
    Rdi.itemID = pItem->Handle;
    Rdi.nCol = nCol;
    Rdi.lParam = pItem->lParam;
    Rdi.bScopeItem = FALSE;

    IComponent *pComponent = m_pCurComponent;
    pComponent->AddRef();
    HRESULT hr = pComponent->GetDisplayInfo(&Rdi);
    pComponent->Release();
    if (FAILED(hr))
        return hr;

    if (Rdi.str && Rdi.str != MMC_TEXTCALLBACK)
        Text = CAtlStringW(Rdi.str, (int)wcsnlen(Rdi.str, MMC_MAX_NAME_CHARS));
    return S_OK;
}

HRESULT
CResultPane::GetItemText(LONG_PTR ItemHandle, int nCol, CAtlStringW &Text)
{
    CResultItem *pItem = (CResultItem *)m_Items.Lookup(ItemHandle);
    if (pItem == NULL)
        return E_INVALIDARG;
    return ItemText(pItem, nCol, Text);
}

/* The texts of the sort column, collected before the list is sorted: the snap-in is asked for them one by one, and
   never from inside the comparison that the list view runs. */
struct SORT_ENTRY
{
    LPARAM Handle;
    WCHAR *Text;
};

struct SORT_CONTEXT
{
    SORT_ENTRY *Entries;
    int Count;
    BOOL Descending;
};

static int __cdecl
CompareSortHandle(const void *pA, const void *pB)
{
    LPARAM A = ((const SORT_ENTRY *)pA)->Handle, B = ((const SORT_ENTRY *)pB)->Handle;
    return A < B ? -1 : (A > B ? 1 : 0);
}

static const WCHAR *
SortTextOf(const SORT_CONTEXT *pCtx, LPARAM Handle)
{
    SORT_ENTRY Key;
    Key.Handle = Handle;
    Key.Text = NULL;
    SORT_ENTRY *pFound = (SORT_ENTRY *)bsearch(&Key, pCtx->Entries, pCtx->Count, sizeof(SORT_ENTRY), CompareSortHandle);
    return (pFound && pFound->Text) ? pFound->Text : L"";
}

int CALLBACK
CResultPane::CompareText(LPARAM lParam1, LPARAM lParam2, LPARAM lParamSort)
{
    /* LVM_SORTITEMS: the lParams are the item handles; the texts are in the context */
    const SORT_CONTEXT *pCtx = (const SORT_CONTEXT *)lParamSort;
    int Result = CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, SortTextOf(pCtx, lParam1), -1,
                                SortTextOf(pCtx, lParam2), -1) - CSTR_EQUAL;
    return pCtx->Descending ? -Result : Result;
}

void
CResultPane::SortList()
{
    CBusyScope Busy;
    SORT_CONTEXT Ctx;
    int Capacity = 0;
    Ctx.Entries = NULL;
    Ctx.Count = 0;
    Ctx.Descending = m_bSortDescending;

    /* the snap-in may add or remove items while it is asked: the count is read again each time */
    for (int i = 0; i < ListView_GetItemCount(m_hList); i++)
    {
        LVITEMW Lv;
        memset(&Lv, 0, sizeof(Lv));
        Lv.mask = LVIF_PARAM;
        Lv.iItem = i;
        if (!SendMessageW(m_hList, LVM_GETITEMW, 0, (LPARAM)&Lv))
            continue;

        if (Ctx.Count == Capacity)
        {
            int NewCapacity = Capacity ? Capacity * 2 : 64;
            SORT_ENTRY *pNew = (SORT_ENTRY *)realloc(Ctx.Entries, NewCapacity * sizeof(SORT_ENTRY));
            if (pNew == NULL)
                break;
            Ctx.Entries = pNew;
            Capacity = NewCapacity;
        }
        SORT_ENTRY &Entry = Ctx.Entries[Ctx.Count++];
        Entry.Handle = Lv.lParam;
        Entry.Text = NULL;

        CResultItem *pItem = ItemFromLParam(Lv.lParam);
        if (pItem)
        {
            CAtlStringW Text;
            ItemText(pItem, m_SortColumn, Text);
            Entry.Text = _wcsdup(Text.GetString());
        }
    }

    qsort(Ctx.Entries, Ctx.Count, sizeof(SORT_ENTRY), CompareSortHandle);
    SendMessageW(m_hList, LVM_SORTITEMS, (WPARAM)&Ctx, (LPARAM)CompareText);

    for (int i = 0; i < Ctx.Count; i++)
        free(Ctx.Entries[i].Text);
    free(Ctx.Entries);
}

BOOL
CResultPane::HandleNotify(NMHDR *pHdr, LRESULT *pResult)
{
    CBusyScope Busy;
    *pResult = 0;
    if (pHdr == NULL || m_hList == NULL || pHdr->hwndFrom != m_hList)
        return FALSE;

    switch (pHdr->code)
    {
        case LVN_GETDISPINFOW:
        {
            NMLVDISPINFOW *pInfo = (NMLVDISPINFOW *)pHdr;
            CResultItem *pItem = ItemFromLParam(pInfo->item.lParam);
            if (pItem == NULL)
            {
                LVITEMW Lv;
                memset(&Lv, 0, sizeof(Lv));
                Lv.mask = LVIF_PARAM;
                Lv.iItem = pInfo->item.iItem;
                if (SendMessageW(m_hList, LVM_GETITEMW, 0, (LPARAM)&Lv))
                    pItem = ItemFromLParam(Lv.lParam);
            }
            if (pItem == NULL)
                return TRUE;

            LONG_PTR Handle = pItem->Handle;
            if ((pInfo->item.mask & LVIF_TEXT) && pInfo->item.pszText && pInfo->item.cchTextMax > 0)
            {
                CAtlStringW Text;
                ItemText(pItem, pInfo->item.iSubItem, Text);
                wcsncpy(pInfo->item.pszText, Text.GetString(), pInfo->item.cchTextMax - 1);
                pInfo->item.pszText[pInfo->item.cchTextMax - 1] = 0;
            }
            /* the call into the snap-in can have deleted the row */
            pItem = (CResultItem *)m_Items.Lookup(Handle);
            if (pItem && (pInfo->item.mask & LVIF_IMAGE))
            {
                if (pItem->IsScope)
                {
                    CScopeNode *pNode = m_pTree->Find(pItem->ScopeHandle);
                    pInfo->item.iImage = pNode ? m_pTree->GetImageIndex(pNode, FALSE) : 0;
                }
                else if (pItem->Image == MMC_IMAGECALLBACK && m_pCurOwner && m_pCurComponent && !m_pCurOwner->IsShutdown())
                {
                    RESULTDATAITEM Rdi;
                    memset(&Rdi, 0, sizeof(Rdi));
                    Rdi.mask = RDI_IMAGE;
                    Rdi.itemID = pItem->Handle;
                    Rdi.lParam = pItem->lParam;
                    Rdi.nImage = 0;
                    IComponent *pComponent = m_pCurComponent;
                    pComponent->AddRef();
                    if (SUCCEEDED(pComponent->GetDisplayInfo(&Rdi)))
                        pInfo->item.iImage = Rdi.nImage;
                    pComponent->Release();
                }
                else
                {
                    pInfo->item.iImage = pItem->Image;
                }
            }
            return TRUE;
        }

        case LVN_ITEMCHANGED:
        {
            NMLISTVIEW *pNm = (NMLISTVIEW *)pHdr;
            if (!(pNm->uChanged & LVIF_STATE))
                return TRUE;
            BOOL bWas = (pNm->uOldState & LVIS_SELECTED) != 0;
            BOOL bIs = (pNm->uNewState & LVIS_SELECTED) != 0;
            if (bWas == bIs)
                return TRUE;

            LVITEMW Lv;
            memset(&Lv, 0, sizeof(Lv));
            Lv.mask = LVIF_PARAM;
            Lv.iItem = pNm->iItem;
            if (!SendMessageW(m_hList, LVM_GETITEMW, 0, (LPARAM)&Lv))
                return TRUE;
            CResultItem *pItem = ItemFromLParam(Lv.lParam);
            if (pItem)
                SendSelect(pItem, bIs);
            return TRUE;
        }

        case NM_DBLCLK:
        case NM_RETURN:
        {
            int Index = (int)SendMessageW(m_hList, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
            if (Index < 0)
                return TRUE;
            LVITEMW Lv;
            memset(&Lv, 0, sizeof(Lv));
            Lv.mask = LVIF_PARAM;
            Lv.iItem = Index;
            if (!SendMessageW(m_hList, LVM_GETITEMW, 0, (LPARAM)&Lv))
                return TRUE;
            CResultItem *pItem = ItemFromLParam(Lv.lParam);
            if (pItem == NULL)
                return TRUE;

            if (pItem->IsScope)
            {
                if (m_pHost)
                    m_pHost->SelectScopeNode(pItem->ScopeHandle);
                return TRUE;
            }

            if (m_pCurOwner && m_pCurComponent)
            {
                IDataObject *pDataObject = NULL;
                if (SUCCEEDED(m_pCurComponent->QueryDataObject((MMC_COOKIE)pItem->lParam, CCT_RESULT, &pDataObject)) && pDataObject)
                {
                    /* S_FALSE: the snap-in leaves it to the console, which runs the default verb (the snap-in handles verbs itself) */
                    Notify(pDataObject, MMCN_DBLCLICK, 0, 0);
                    pDataObject->Release();
                }
            }
            return TRUE;
        }

        case LVN_COLUMNCLICK:
        {
            NMLISTVIEW *pNm = (NMLISTVIEW *)pHdr;
            if (m_pCurOwner == NULL)
                return TRUE;
            HRESULT hr = Notify(m_pCurDataObject, MMCN_COLUMN_CLICK, pNm->iSubItem, 0);
            if (hr == S_FALSE || hr == E_NOTIMPL)
            {
                if (m_SortColumn == pNm->iSubItem)
                    m_bSortDescending = !m_bSortDescending;
                else
                    m_bSortDescending = FALSE;
                m_SortColumn = pNm->iSubItem;
                SortList();
            }
            return TRUE;
        }

        case LVN_BEGINLABELEDITW:
        {
            *pResult = TRUE;    /* renaming in the list is a verb of the snap-in, not done by the console yet */
            return TRUE;
        }
    }
    return FALSE;
}
