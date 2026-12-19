/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A small snap-in for the host tests: it records every call and does what the test asks of it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <stdio.h>
#include <string.h>
#include <objbase.h>
#include <ocidl.h>
#include <commctrl.h>
#include <mmc.h>
#include "MmcHostSnapin.h"
#include "MmcTestOcx.h"

/* Fixed ids made up for these tests */
const CLSID CLSID_HostTestSnapin = { 0x0085bdc7, 0xf9b3, 0x43a2, { 0x95, 0xac, 0x0a, 0xbd, 0xd5, 0x88, 0xc4, 0x49 } };
const CLSID CLSID_HostTestUnregistered = { 0xbb844f7c, 0x1c4e, 0x4b5a, { 0x97, 0x1d, 0x74, 0xa0, 0x6b, 0x16, 0x1c, 0xea } };
const CLSID CLSID_HostTestNoStandAlone = { 0xd9746abf, 0xbf46, 0x4329, { 0xb2, 0x8f, 0xa1, 0x32, 0xb1, 0xf2, 0x1c, 0x03 } };

HOST_TEST_STATE g_Test;

static const WCHAR g_ChildA[] = L"Child A";
static const WCHAR g_ChildB[] = L"Child B";

void
Log(const char *Text)
{
    size_t Used = strlen(g_Test.Log);
    if (Used + strlen(Text) + 2 < sizeof(g_Test.Log))
    {
        strcpy(g_Test.Log + Used, Text);
        strcat(g_Test.Log, ";");
    }
}

BOOL
LogContains(const char *Text)
{
    return strstr(g_Test.Log, Text) != NULL;
}

int
LogPos(const char *Text)
{
    const char *p = strstr(g_Test.Log, Text);
    return p ? (int)(p - g_Test.Log) : -1;
}

int
LogCount(const char *Text)
{
    int Count = 0;
    const char *p = g_Test.Log;
    while ((p = strstr(p, Text)) != NULL)
    {
        Count++;
        p += strlen(Text);
    }
    return Count;
}

void
ResetHostTest(void)
{
    for (int i = 0; i < 4; i++)
    {
        if (g_Test.Console[i])
            g_Test.Console[i]->Release();
        if (g_Test.NameSpace[i])
            g_Test.NameSpace[i]->Release();
        if (g_Test.ImageList[i])
            g_Test.ImageList[i]->Release();
    }
    if (g_Test.ViewConsole)
        g_Test.ViewConsole->Release();
    if (g_Test.Header)
        g_Test.Header->Release();
    if (g_Test.Result)
        g_Test.Result->Release();
    if (g_Test.Verb)
        g_Test.Verb->Release();
    if (g_Test.ResultImages)
        g_Test.ResultImages->Release();
    if (g_Test.Ocx)
        g_Test.Ocx->Release();
    memset(&g_Test, 0, sizeof(g_Test));
}

/* An IDataObject that only knows its cookie */
class CTestDataObject : public IDataObject
{
    LONG m_Ref;
public:
    MMC_COOKIE m_Cookie;

    CTestDataObject(MMC_COOKIE Cookie) : m_Ref(1), m_Cookie(Cookie) { }
    virtual ~CTestDataObject() { }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IDataObject)
        {
            *ppv = static_cast<IDataObject *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_Ref); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG Ref = InterlockedDecrement(&m_Ref);
        if (Ref == 0)
            delete this;
        return Ref;
    }
    STDMETHODIMP GetData(FORMATETC *, STGMEDIUM *) { return E_NOTIMPL; }
    STDMETHODIMP GetDataHere(FORMATETC *, STGMEDIUM *) { return E_NOTIMPL; }
    STDMETHODIMP QueryGetData(FORMATETC *) { return E_NOTIMPL; }
    STDMETHODIMP GetCanonicalFormatEtc(FORMATETC *, FORMATETC *) { return E_NOTIMPL; }
    STDMETHODIMP SetData(FORMATETC *, STGMEDIUM *, BOOL) { return E_NOTIMPL; }
    STDMETHODIMP EnumFormatEtc(DWORD, IEnumFORMATETC **) { return E_NOTIMPL; }
    STDMETHODIMP DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) { return E_NOTIMPL; }
    STDMETHODIMP DUnadvise(DWORD) { return E_NOTIMPL; }
    STDMETHODIMP EnumDAdvise(IEnumSTATDATA **) { return E_NOTIMPL; }
};

class CTestComponent : public IComponent2
{
    LONG m_Ref;
    int m_Id;                       /* the order the components were made in, from 1 */
    IConsole2 *m_pConsole;
    IHeaderCtrl2 *m_pHeader;
    IResultData2 *m_pResult;
    IConsoleVerb *m_pVerb;

    static void KeepOne(IUnknown **ppSlot, IUnknown *pNew)
    {
        if (*ppSlot)
            (*ppSlot)->Release();
        *ppSlot = pNew;
        if (pNew)
            pNew->AddRef();
    }

    void ShowList()
    {
        if (!g_Test.NoColumns)
        {
            m_pHeader->InsertColumn(0, L"Name", LVCFMT_LEFT, 120);
            m_pHeader->InsertColumn(1, L"Size", LVCFMT_LEFT, 60);
        }

        RESULTDATAITEM Item;
        memset(&Item, 0, sizeof(Item));
        Item.mask = RDI_STR | RDI_PARAM | RDI_IMAGE;
        Item.str = (LPOLESTR)L"beta";
        Item.lParam = 1;
        Item.nImage = 0;
        if (SUCCEEDED(m_pResult->InsertItem(&Item)))
            g_Test.ItemIds[0] = Item.itemID;

        Item.str = (LPOLESTR)L"alpha";
        Item.lParam = 2;
        if (SUCCEEDED(m_pResult->InsertItem(&Item)))
            g_Test.ItemIds[1] = Item.itemID;

        Item.str = MMC_TEXTCALLBACK;
        Item.lParam = 3;
        Item.nImage = MMC_IMAGECALLBACK;
        if (SUCCEEDED(m_pResult->InsertItem(&Item)))
            g_Test.ItemIds[2] = Item.itemID;
    }

public:
    CTestComponent() : m_Ref(1), m_pConsole(NULL), m_pHeader(NULL), m_pResult(NULL), m_pVerb(NULL)
    {
        g_Test.Components++;
        m_Id = g_Test.Components;
    }
    virtual ~CTestComponent()
    {
        Log("C.Dtor");
        if (m_pConsole)
            m_pConsole->Release();
        if (m_pHeader)
            m_pHeader->Release();
        if (m_pResult)
            m_pResult->Release();
        if (m_pVerb)
            m_pVerb->Release();
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IComponent)
            *ppv = static_cast<IComponent *>(this);
        else if (riid == IID_IComponent2 && g_Test.UseComponent2)
            *ppv = static_cast<IComponent2 *>(this);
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

    STDMETHODIMP Initialize(LPCONSOLE pConsole)
    {
        if (g_Test.ResultMode == 0)
            return S_OK;

        Log("C.Initialize");
        HRESULT hr = pConsole->QueryInterface(IID_IConsole2, (void **)&m_pConsole);
        if (FAILED(hr))
            return hr;
        hr = pConsole->QueryInterface(IID_IHeaderCtrl2, (void **)&m_pHeader);
        if (FAILED(hr))
            return hr;
        hr = pConsole->QueryInterface(IID_IResultData2, (void **)&m_pResult);
        if (FAILED(hr))
            return hr;
        hr = m_pConsole->QueryConsoleVerb(&m_pVerb);
        if (FAILED(hr))
            return hr;

        KeepOne((IUnknown **)&g_Test.ViewConsole, m_pConsole);
        KeepOne((IUnknown **)&g_Test.Header, m_pHeader);
        KeepOne((IUnknown **)&g_Test.Result, m_pResult);
        KeepOne((IUnknown **)&g_Test.Verb, m_pVerb);
        if (g_Test.ResultImages)
        {
            g_Test.ResultImages->Release();
            g_Test.ResultImages = NULL;
        }
        m_pConsole->QueryResultImageList(&g_Test.ResultImages);
        return S_OK;
    }

    STDMETHODIMP Notify(LPDATAOBJECT pDataObject, MMC_NOTIFY_TYPE Event, LPARAM Arg, LPARAM Param)
    {
        if (g_Test.ResultMode == 0)
            return S_OK;

        char Text[80];
        MMC_COOKIE Cookie = pDataObject ? static_cast<CTestDataObject *>(pDataObject)->m_Cookie : -1;

        switch (Event)
        {
            case MMCN_ADD_IMAGES:
            {
                Log("C.ADD_IMAGES");
                IImageList *pList = (IImageList *)Arg;
                BYTE And[32 * 4], Xor[32 * 4 * 4];
                memset(And, 0xFF, sizeof(And));
                memset(Xor, 0x80, sizeof(Xor));
                HICON hIcon = CreateIcon(GetModuleHandleW(NULL), 32, 32, 1, 32, And, Xor);
                g_Test.ImageHr[0] = pList->ImageListSetIcon((LONG_PTR *)hIcon, 2);
                if (hIcon)
                    DestroyIcon(hIcon);

                HBITMAP hStrip = CreateBitmap(48, 16, 1, 32, NULL);
                g_Test.ImageHr[1] = pList->ImageListSetStrip((LONG_PTR *)hStrip, (LONG_PTR *)hStrip, 5, RGB(255, 0, 255));
                if (hStrip)
                    DeleteObject(hStrip);
                break;
            }
            case MMCN_SHOW:
                sprintf(Text, "C.SHOW:%d", Arg ? 1 : 0);
                Log(Text);
                if (Arg && g_Test.ResultMode == 1)
                    ShowList();
                break;
            case MMCN_SELECT:
                sprintf(Text, "C.SELECT:%s:%d:%ld", LOWORD(Arg) ? "scope" : "item", HIWORD(Arg) ? 1 : 0, (long)Cookie);
                Log(Text);
                if (HIWORD(Arg) && !LOWORD(Arg) && m_pVerb)
                {
                    m_pVerb->SetVerbState(MMC_VERB_DELETE, ENABLED, TRUE);
                    m_pVerb->SetVerbState(MMC_VERB_PROPERTIES, ENABLED, TRUE);
                    m_pVerb->SetDefaultVerb(MMC_VERB_PROPERTIES);
                }
                if (g_Test.SelectHook)
                {
                    void (*Hook)(void *) = g_Test.SelectHook;
                    g_Test.SelectHook = NULL;
                    Hook(g_Test.HookArg);
                }
                break;
            case MMCN_DBLCLICK:
                sprintf(Text, "C.DBLCLICK:%ld", (long)Cookie);
                Log(Text);
                return S_FALSE;
            case MMCN_VIEW_CHANGE:
                Log("C.VIEW_CHANGE");
                g_Test.LastViewChangeArg = Arg;
                g_Test.LastViewChangeHint = (LONG_PTR)Param;
                break;
            case MMCN_INITOCX:
            {
                Log("C.INITOCX");
                IHostTestOcx *pOcx = NULL;
                if (SUCCEEDED(((IUnknown *)Param)->QueryInterface(IID_IHostTestOcx, (void **)&pOcx)))
                {
                    Log("C.INITOCX:private");
                    KeepOne(&g_Test.Ocx, pOcx);
                    pOcx->Release();
                }
                break;
            }
            case MMCN_REFRESH:
                Log("C.REFRESH");
                break;
            case MMCN_ACTIVATE:
                sprintf(Text, "C%d.ACTIVATE:%ld", m_Id, (long)Arg);
                Log(Text);
                break;
            case MMCN_COLUMN_CLICK:
                sprintf(Text, "C.COLUMN_CLICK:%ld", (long)Arg);
                Log(Text);
                return S_FALSE;
            default:
                break;
        }
        return S_OK;
    }

    STDMETHODIMP Destroy(MMC_COOKIE) { Log("C.Destroy"); return S_OK; }

    STDMETHODIMP QueryDataObject(MMC_COOKIE Cookie, DATA_OBJECT_TYPES, LPDATAOBJECT *ppDataObject)
    {
        if (g_Test.ResultMode == 0)
        {
            *ppDataObject = NULL;
            return E_NOTIMPL;
        }
        *ppDataObject = new CTestDataObject(Cookie);
        return S_OK;
    }

    STDMETHODIMP GetResultViewType(MMC_COOKIE, LPOLESTR *ppViewType, LONG *pOptions)
    {
        if (g_Test.ResultMode == 0)
            return E_NOTIMPL;
        *pOptions = 0;
        if (g_Test.BadViewType)
        {
            static const WCHAR Bad[] = L"{not a class id}";
            *ppViewType = (LPOLESTR)CoTaskMemAlloc(sizeof(Bad));
            memcpy(*ppViewType, Bad, sizeof(Bad));
            return S_OK;
        }
        if (g_Test.ResultMode == 2)
        {
            HRESULT hr = StringFromCLSID(CLSID_HostTestOcx, ppViewType);
            if (SUCCEEDED(hr) && g_Test.LowerViewType)
                _wcslwr(*ppViewType);
            return hr;
        }
        *ppViewType = NULL;
        return S_FALSE;
    }

    STDMETHODIMP GetDisplayInfo(RESULTDATAITEM *pItem)
    {
        static WCHAR Buffer[64];
        if (pItem->mask & RDI_STR)
        {
            Log("C.GetDisplayInfo:str");
            _snwprintf(Buffer, _countof(Buffer), L"cb%d-%ld", pItem->nCol, (long)pItem->lParam);
            pItem->str = Buffer;
        }
        if (pItem->mask & RDI_IMAGE)
            pItem->nImage = 7;
        return S_OK;
    }

    STDMETHODIMP CompareObjects(LPDATAOBJECT, LPDATAOBJECT) { return S_FALSE; }

    /* IComponent2 */
    STDMETHODIMP QueryDispatch(MMC_COOKIE, DATA_OBJECT_TYPES, IDispatch **) { return E_NOTIMPL; }

    STDMETHODIMP GetResultViewType2(MMC_COOKIE, RESULT_VIEW_TYPE_INFO *pInfo)
    {
        Log("C.GetResultViewType2");
        memset(pInfo, 0, sizeof(*pInfo));
        if (g_Test.ResultMode == 2)
        {
            /* the snap-in makes the control itself; the description is only a name, not a class id */
            pInfo->eViewType = MMC_VIEW_TYPE_OCX;
            static const WCHAR Description[] = L"Test control view (not a class id)";
            pInfo->pstrPersistableViewDescription = (LPOLESTR)CoTaskMemAlloc(sizeof(Description));
            if (pInfo->pstrPersistableViewDescription)
                memcpy(pInfo->pstrPersistableViewDescription, Description, sizeof(Description));
            IUnknown *pUnk = NULL;
            if (SUCCEEDED(CoCreateInstance(CLSID_HostTestOcx, NULL, CLSCTX_INPROC_SERVER, IID_IUnknown, (void **)&pUnk)))
            {
                IHostTestOcx *pOcx = NULL;
                if (SUCCEEDED(pUnk->QueryInterface(IID_IHostTestOcx, (void **)&pOcx)))
                {
                    KeepOne(&g_Test.Ocx, pOcx);
                    pOcx->Release();
                }
                pInfo->pUnkControl = pUnk;
            }
            Log("C.MadeControl");
        }
        else
        {
            pInfo->eViewType = MMC_VIEW_TYPE_LIST;
        }
        return S_OK;
    }

    STDMETHODIMP RestoreResultView(MMC_COOKIE, RESULT_VIEW_TYPE_INFO *) { return E_NOTIMPL; }
};

IComponent *
CreateHostTestComponent(void)
{
    return new CTestComponent();
}

class CTestSnapin :
    public IComponentData,
    public IPersistStreamInit,
    public IPersistStorage
{
    LONG m_Ref;
    int m_Slot;
    IConsole2 *m_pConsole;
    IConsoleNameSpace2 *m_pNameSpace;

public:
    CTestSnapin() : m_Ref(1), m_pConsole(NULL), m_pNameSpace(NULL)
    {
        m_Slot = g_Test.Instances < 4 ? g_Test.Instances : 3;
        g_Test.Instances++;
    }

    virtual ~CTestSnapin()
    {
        Log("CD.Dtor");
        if (m_pConsole)
            m_pConsole->Release();
        if (m_pNameSpace)
            m_pNameSpace->Release();
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        *ppv = NULL;
        if (g_Test.QueryHook)
            g_Test.QueryHook(riid);
        if (riid == IID_IUnknown || riid == IID_IComponentData)
            *ppv = static_cast<IComponentData *>(this);
        else if (riid == IID_IPersistStreamInit && g_Test.PersistMode == 0)
            *ppv = static_cast<IPersistStreamInit *>(this);
        else if (riid == IID_IPersistStorage && g_Test.PersistMode == 2)
            *ppv = static_cast<IPersistStorage *>(this);
        else
            return E_NOINTERFACE;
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

    /* IComponentData */
    STDMETHODIMP Initialize(LPUNKNOWN pUnknown)
    {
        Log("CD.Initialize");
        HRESULT hr = pUnknown->QueryInterface(IID_IConsole2, (void **)&m_pConsole);
        if (FAILED(hr))
            return hr;
        hr = pUnknown->QueryInterface(IID_IConsoleNameSpace2, (void **)&m_pNameSpace);
        if (FAILED(hr))
            return hr;

        /* the test calls the console as this snap-in would */
        m_pConsole->AddRef();
        g_Test.Console[m_Slot] = m_pConsole;
        m_pNameSpace->AddRef();
        g_Test.NameSpace[m_Slot] = m_pNameSpace;
        m_pConsole->QueryScopeImageList(&g_Test.ImageList[m_Slot]);
        return S_OK;
    }

    STDMETHODIMP CreateComponent(LPCOMPONENT *ppComponent)
    {
        *ppComponent = new CTestComponent();
        return S_OK;
    }

    STDMETHODIMP Notify(LPDATAOBJECT pDataObject, MMC_NOTIFY_TYPE Event, LPARAM Arg, LPARAM Param)
    {
        if (Event == MMCN_EXPAND)
        {
            Log(Arg ? "N:EXPAND" : "N:COLLAPSE");

            if (Arg && pDataObject)
            {
                /* the data object of a scope node carries the cookie: 0 for the static node */
                CTestDataObject *pObject = static_cast<CTestDataObject *>(pDataObject);
                if (pObject->m_Cookie == 0)
                    Log("N:EXPAND-STATIC");

                SCOPEDATAITEM Item;
                memset(&Item, 0, sizeof(Item));
                Item.mask = SDI_STR | SDI_PARAM | SDI_CHILDREN;
                Item.relativeID = (HSCOPEITEM)Param;
                Item.displayname = (LPOLESTR)g_ChildA;
                Item.lParam = 101;
                Item.cChildren = 0;
                if (SUCCEEDED(m_pNameSpace->InsertItem(&Item)))
                    g_Test.Children[0] = Item.ID;

                Item.displayname = (LPOLESTR)g_ChildB;
                Item.lParam = 102;
                if (SUCCEEDED(m_pNameSpace->InsertItem(&Item)))
                    g_Test.Children[1] = Item.ID;

                /* a child whose name and image are asked for later */
                Item.mask = SDI_STR | SDI_PARAM | SDI_IMAGE | SDI_OPENIMAGE;
                Item.displayname = (LPOLESTR)MMC_TEXTCALLBACK;
                Item.nImage = MMC_IMAGECALLBACK;
                Item.nOpenImage = MMC_IMAGECALLBACK;
                Item.lParam = 103;
                if (SUCCEEDED(m_pNameSpace->InsertItem(&Item)))
                    g_Test.Children[2] = Item.ID;

                if (g_Test.ReExpandInside)
                    m_pNameSpace->Expand((HSCOPEITEM)Param);
            }
        }
        else if (Event == MMCN_REMOVE_CHILDREN)
        {
            Log("N:REMOVE_CHILDREN");
        }
        else if (Event == MMCN_PRELOAD)
        {
            Log("N:PRELOAD");
        }
        return S_OK;
    }

    STDMETHODIMP Destroy()
    {
        Log("CD.Destroy");
        if (!g_Test.KeepConsole)
        {
            if (m_pConsole)
                m_pConsole->Release();
            if (m_pNameSpace)
                m_pNameSpace->Release();
            m_pConsole = NULL;
            m_pNameSpace = NULL;
        }
        return S_OK;
    }

    STDMETHODIMP QueryDataObject(MMC_COOKIE Cookie, DATA_OBJECT_TYPES Type, LPDATAOBJECT *ppDataObject)
    {
        *ppDataObject = new CTestDataObject(Cookie);
        return S_OK;
    }

    STDMETHODIMP GetDisplayInfo(SCOPEDATAITEM *pItem)
    {
        if (pItem->mask & SDI_STR)
        {
            Log("CD.GetDisplayInfo:str");
            pItem->displayname = (LPOLESTR)L"Callback name";
        }
        if (pItem->mask & SDI_IMAGE)
            pItem->nImage = 3;
        if (pItem->mask & SDI_OPENIMAGE)
            pItem->nOpenImage = 4;
        return S_OK;
    }

    STDMETHODIMP CompareObjects(LPDATAOBJECT, LPDATAOBJECT) { return S_FALSE; }

    /* IPersist */
    STDMETHODIMP GetClassID(CLSID *pClassID) { *pClassID = CLSID_HostTestSnapin; return S_OK; }

    /* IPersistStreamInit */
    STDMETHODIMP IsDirty() { return g_Test.Dirty ? S_OK : S_FALSE; }

    STDMETHODIMP Load(LPSTREAM pStream)
    {
        Log("CD.Load");
        STATSTG Stat;
        HRESULT hr = pStream->Stat(&Stat, STATFLAG_NONAME);
        if (FAILED(hr))
            return hr;
        ULONG Size = (ULONG)Stat.cbSize.LowPart;
        if (Size >= sizeof(g_Test.LoadedData))
            Size = sizeof(g_Test.LoadedData) - 1;
        ULONG Read = 0;
        hr = pStream->Read(g_Test.LoadedData, Size, &Read);
        g_Test.LoadedData[Read] = 0;
        return hr;
    }

    STDMETHODIMP Save(LPSTREAM pStream, BOOL fClearDirty)
    {
        Log("CD.Save");
        ULONG Written;

        if (g_Test.SaveHuge)
        {
            /* more than the host accepts: 16 MiB and one byte */
            ULONG Chunk = 1024 * 1024;
            BYTE *pChunk = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Chunk);
            if (pChunk == NULL)
                return E_OUTOFMEMORY;
            for (int i = 0; i < 16; i++)
                pStream->Write(pChunk, Chunk, &Written);
            pStream->Write(pChunk, 1, &Written);
            HeapFree(GetProcessHeap(), 0, pChunk);
            return S_OK;
        }

        HRESULT hr = pStream->Write(g_Test.Data, (ULONG)strlen(g_Test.Data), &Written);
        if (fClearDirty)
            g_Test.Dirty = FALSE;
        return hr;
    }

    STDMETHODIMP GetSizeMax(ULARGE_INTEGER *pcbSize) { pcbSize->QuadPart = sizeof(g_Test.Data); return S_OK; }

    STDMETHODIMP InitNew()
    {
        Log("CD.InitNew");
        g_Test.Data[0] = 0;
        return S_OK;
    }

    /* IPersistStorage */
    STDMETHODIMP InitNew(IStorage *)
    {
        Log("CD.InitNewStorage");
        g_Test.Data[0] = 0;
        return S_OK;
    }

    STDMETHODIMP Load(IStorage *pStorage)
    {
        Log("CD.LoadStorage");
        IStream *pStream = NULL;
        HRESULT hr = pStorage->OpenStream(L"Data", NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &pStream);
        if (SUCCEEDED(hr))
        {
            hr = Load(pStream);
            pStream->Release();
        }
        return hr;
    }

    STDMETHODIMP Save(IStorage *pStorage, BOOL fSameAsLoad)
    {
        Log("CD.SaveStorage");
        IStream *pStream = NULL;
        HRESULT hr = pStorage->CreateStream(L"Data", STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &pStream);
        if (SUCCEEDED(hr))
        {
            ULONG Written;
            hr = pStream->Write(g_Test.Data, (ULONG)strlen(g_Test.Data), &Written);
            pStream->Release();
        }
        return hr;
    }

    STDMETHODIMP SaveCompleted(IStorage *) { return S_OK; }
    STDMETHODIMP HandsOffStorage() { return S_OK; }
};

class CTestFactory : public IClassFactory
{
public:
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IClassFactory)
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
        g_Test.FactoryCalls++;
        *ppv = NULL;
        if (pOuter)
            return CLASS_E_NOAGGREGATION;

        CTestSnapin *pSnapin = new CTestSnapin();
        HRESULT hr = pSnapin->QueryInterface(riid, ppv);
        pSnapin->Release();
        return hr;
    }

    STDMETHODIMP LockServer(BOOL) { return S_OK; }
};

static CTestFactory g_Factory;

BOOL
RegisterHostTestClasses(DWORD *pCookies)
{
    const CLSID *Ids[3] = { &CLSID_HostTestSnapin, &CLSID_HostTestUnregistered, &CLSID_HostTestNoStandAlone };

    for (int i = 0; i < 3; i++)
    {
        pCookies[i] = 0;
        HRESULT hr = CoRegisterClassObject(*Ids[i], &g_Factory, CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, &pCookies[i]);
        if (FAILED(hr))
            return FALSE;
    }
    return TRUE;
}

void
RevokeHostTestClasses(DWORD *pCookies)
{
    for (int i = 0; i < 3; i++)
    {
        if (pCookies[i])
            CoRevokeClassObject(pCookies[i]);
        pCookies[i] = 0;
    }
}
