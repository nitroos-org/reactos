/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     One loaded snap-in (an IComponentData) and everything the console keeps for it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "hostpch.h"

static const WCHAR g_SnapInsKey[] = L"SOFTWARE\\Microsoft\\MMC\\SnapIns\\";

BOOL
CSnapinInstance::IsRegisteredSnapin(REFCLSID Clsid)
{
    WCHAR szGuid[64];
    WCHAR szPath[160];
    HKEY hKey;

    if (StringFromGUID2(Clsid, szGuid, _countof(szGuid)) == 0)
        return FALSE;

    wcscpy(szPath, g_SnapInsKey);
    wcscat(szPath, szGuid);
    wcscat(szPath, L"\\StandAlone");

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;

    RegCloseKey(hKey);
    return TRUE;
}

CSnapinInstance::CSnapinInstance(REFCLSID Clsid, CScopeTree *pTree)
    : m_Clsid(Clsid)
    , m_pTree(pTree)
    , m_pComponentData(NULL)
    , m_pConsole(NULL)
    , m_StaticHandle(0)
    , m_bInitialized(FALSE)
    , m_bShutdown(FALSE)
    , m_bHaveCache(FALSE)
{
    for (int i = 0; i <= MMC_MAX_IMAGE_INDEX; i++)
        m_ImageMap[i] = -1;
}

CSnapinInstance::~CSnapinInstance()
{
    Shutdown();
}

HRESULT
CSnapinInstance::Create(REFCLSID Clsid, CScopeTree *pTree, CSnapinInstance **ppInstance)
{
    CBusyScope Busy;
    if (ppInstance == NULL)
        return E_POINTER;

    *ppInstance = NULL;

    if (pTree == NULL)
        return E_INVALIDARG;

    if (!IsRegisteredSnapin(Clsid))
        return REGDB_E_CLASSNOTREG;

    CSnapinInstance *pInstance = new CSnapinInstance(Clsid, pTree);
    if (pInstance == NULL)
        return E_OUTOFMEMORY;

    HRESULT hr = CoCreateInstance(Clsid, NULL, CLSCTX_INPROC_SERVER, IID_IComponentData,
                                  (void **)&pInstance->m_pComponentData);
    if (FAILED(hr) || pInstance->m_pComponentData == NULL)
    {
        pInstance->m_pComponentData = NULL;
        delete pInstance;
        return FAILED(hr) ? hr : E_NOINTERFACE;
    }

    *ppInstance = pInstance;
    return S_OK;
}

HRESULT
CSnapinInstance::Initialize()
{
    CBusyScope Busy;
    if (m_bShutdown || m_pComponentData == NULL)
        return E_UNEXPECTED;

    if (m_bInitialized)
        return S_OK;

    m_pConsole = new CConsoleObj(this);
    if (m_pConsole == NULL)
        return E_OUTOFMEMORY;

    IUnknown *pUnknown = NULL;
    HRESULT hr = m_pConsole->QueryInterface(IID_IUnknown, (void **)&pUnknown);
    if (FAILED(hr))
        return hr;

    hr = m_pComponentData->Initialize(pUnknown);
    pUnknown->Release();

    if (SUCCEEDED(hr))
        m_bInitialized = TRUE;

    return hr;
}

HRESULT
CSnapinInstance::Notify(IDataObject *pDataObject, MMC_NOTIFY_TYPE Event, LPARAM Arg, LPARAM Param)
{
    CBusyScope Busy;
    if (m_bShutdown || m_pComponentData == NULL)
        return E_UNEXPECTED;

    /* The call can end in a callback that shuts the instance down: keep the snap-in alive until it returns */
    IComponentData *pComponentData = m_pComponentData;
    pComponentData->AddRef();
    HRESULT hr = pComponentData->Notify(pDataObject, Event, Arg, Param);
    pComponentData->Release();
    return hr;
}

HRESULT
CSnapinInstance::QueryDataObject(LONG_PTR Handle, IDataObject **ppDataObject)
{
    CBusyScope Busy;
    if (ppDataObject == NULL)
        return E_POINTER;

    *ppDataObject = NULL;

    if (m_bShutdown || m_pComponentData == NULL)
        return E_UNEXPECTED;

    CScopeNode *pNode = m_pTree->Find(Handle);
    if (pNode == NULL || pNode->Owner != this)
        return E_INVALIDARG;

    MMC_COOKIE Cookie = pNode->Cookie;  /* copied: nothing of the node is used after the call */

    IDataObject *pDataObject = NULL;
    HRESULT hr = m_pComponentData->QueryDataObject(Cookie, CCT_SCOPE, &pDataObject);
    if (FAILED(hr))
        return hr;

    if (pDataObject == NULL)
        return E_FAIL;

    *ppDataObject = pDataObject;
    return S_OK;
}

HRESULT
CSnapinInstance::QueryExtendContextMenu(IExtendContextMenu **ppExtend)
{
    if (ppExtend == NULL)
        return E_POINTER;

    *ppExtend = NULL;

    if (m_bShutdown || m_pComponentData == NULL)
        return E_UNEXPECTED;

    /* the snap-in code runs in the question */
    CBusyScope Busy;
    return m_pComponentData->QueryInterface(IID_IExtendContextMenu, (void **)ppExtend);
}

HRESULT
CSnapinInstance::Expand(LONG_PTR Handle)
{
    CScopeNode *pNode = m_pTree->Find(Handle);
    if (pNode == NULL)
        return E_INVALIDARG;

    /* An item of another snap-in is expanded by that snap-in */
    if (pNode->Owner != this)
    {
        if (pNode->Owner == NULL)
            return S_FALSE;
        return pNode->Owner->Expand(Handle);
    }

    if (m_bShutdown)
        return E_UNEXPECTED;

    /* Once per node. Set before the call, so that a snap-in that expands the node again from inside does not recurse. */
    if (pNode->ExpandedOnce)
        return S_OK;
    pNode->ExpandedOnce = TRUE;

    IDataObject *pDataObject = NULL;
    HRESULT hr = QueryDataObject(Handle, &pDataObject);
    if (FAILED(hr))
    {
        /* nothing was sent: the node can be expanded again later */
        pNode = m_pTree->Find(Handle);
        if (pNode)
            pNode->ExpandedOnce = FALSE;
        return hr;
    }

    hr = Notify(pDataObject, MMCN_EXPAND, TRUE, (LPARAM)Handle);
    pDataObject->Release();
    return hr;
}

HRESULT
CSnapinInstance::RemoveChildren(LONG_PTR Handle)
{
    CScopeNode *pNode = m_pTree->Find(Handle);
    if (pNode == NULL || pNode->Owner != this)
        return E_INVALIDARG;

    if (m_bShutdown)
        return E_UNEXPECTED;

    IDataObject *pDataObject = NULL;
    HRESULT hr = QueryDataObject(Handle, &pDataObject);
    if (FAILED(hr))
        return hr;

    hr = Notify(pDataObject, MMCN_REMOVE_CHILDREN, 0, (LPARAM)Handle);
    pDataObject->Release();

    /* The snap-in was asked to delete its children. Whatever it left of its own goes now. */
    m_pTree->DeleteItem(this, Handle, FALSE);

    pNode = m_pTree->Find(Handle);
    if (pNode)
        pNode->ExpandedOnce = FALSE;

    return hr;
}

HRESULT
CSnapinInstance::CreateComponent(IComponent **ppComponent)
{
    CBusyScope Busy;
    if (ppComponent == NULL)
        return E_POINTER;

    *ppComponent = NULL;

    if (m_bShutdown || m_pComponentData == NULL || !m_bInitialized)
        return E_UNEXPECTED;

    IComponentData *pComponentData = m_pComponentData;
    pComponentData->AddRef();
    IComponent *pComponent = NULL;
    HRESULT hr = pComponentData->CreateComponent(&pComponent);
    pComponentData->Release();

    if (FAILED(hr))
        return hr;
    if (pComponent == NULL)
        return E_FAIL;

    if (m_bShutdown)
    {
        pComponent->Release();
        return E_UNEXPECTED;
    }

    hr = AddComponent(pComponent);
    if (FAILED(hr))
    {
        pComponent->Release();
        return hr;
    }

    *ppComponent = pComponent;
    return S_OK;
}

HRESULT
CSnapinInstance::RemoveComponent(IComponent *pComponent)
{
    CBusyScope Busy;
    if (!m_Components.Remove(pComponent))
        return S_FALSE;

    pComponent->Destroy(0);
    pComponent->Release();
    return S_OK;
}

void
CSnapinInstance::RegisterConsole(CConsoleObj *pConsole)
{
    m_ViewConsoles.Add(pConsole);
}

void
CSnapinInstance::ForgetConsole(CConsoleObj *pConsole)
{
    m_ViewConsoles.Remove(pConsole);
}

void
CSnapinInstance::AddObserver(IInstanceObserver *pObserver)
{
    m_Observers.Add(pObserver);
}

void
CSnapinInstance::RemoveObserver(IInstanceObserver *pObserver)
{
    m_Observers.Remove(pObserver);
}

HRESULT
CSnapinInstance::AddComponent(IComponent *pComponent)
{
    if (pComponent == NULL)
        return E_POINTER;

    if (m_bShutdown)
        return E_UNEXPECTED;

    if (!m_Components.Add(pComponent))
        return E_OUTOFMEMORY;

    pComponent->AddRef();
    return S_OK;
}

static void
FreeUnusedLibrariesThunk(void *)
{
    CoFreeUnusedLibraries();
}

void
CSnapinInstance::Shutdown()
{
    CBusyScope Busy;
    if (m_bShutdown)
        return;

    m_bShutdown = TRUE;

    /* The views drop what they hold of this snap-in (no call into the snap-in) before it is released */
    while (m_Observers.Count() != 0)
    {
        IInstanceObserver *pObserver = m_Observers.At(m_Observers.Count() - 1);
        m_Observers.Remove(pObserver);
        pObserver->InstanceShutdown(this);
    }

    /* 1. every IComponent: Destroy, then Release */
    for (SIZE_T i = 0; i < m_Components.Count(); i++)
    {
        IComponent *pComponent = m_Components.At(i);
        pComponent->Destroy(0);
        pComponent->Release();
    }
    m_Components.Clear();

    /* 2. the IComponentData: Destroy, then Release */
    if (m_pComponentData)
    {
        if (m_bInitialized)
            m_pComponentData->Destroy();

        IComponentData *pComponentData = m_pComponentData;
        m_pComponentData = NULL;
        pComponentData->Release();
    }

    /* 3. the console objects stop answering */
    while (m_ViewConsoles.Count() != 0)
    {
        CConsoleObj *pView = m_ViewConsoles.At(m_ViewConsoles.Count() - 1);
        m_ViewConsoles.Remove(pView);
        pView->Disconnect();
    }

    if (m_pConsole)
    {
        m_pConsole->Disconnect();
        m_pConsole->Release();
        m_pConsole = NULL;
    }

    /* The items of the snap-in go; static nodes stay without an owner */
    m_pTree->DetachOwner(this);
    m_StaticHandle = 0;

    /* Everything the console held of the snap-in is released: the library of a snap-in that nothing else uses can go. Not
       while any call into a snap-in is on the stack, so after the last one has returned. */
    CHostBusy::WhenIdle(FreeUnusedLibrariesThunk, NULL);
}

HRESULT
CSnapinInstance::QueryDisplayName(LONG_PTR Handle, CAtlStringW &Name)
{
    CBusyScope Busy;
    Name.Empty();

    if (m_bShutdown || m_pComponentData == NULL)
        return E_UNEXPECTED;

    CScopeNode *pNode = m_pTree->Find(Handle);
    if (pNode == NULL || pNode->Owner != this)
        return E_INVALIDARG;

    SCOPEDATAITEM Item;
    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_STR;
    Item.ID = (HSCOPEITEM)Handle;
    Item.lParam = (LPARAM)pNode->Cookie;

    HRESULT hr = m_pComponentData->GetDisplayInfo(&Item);
    if (FAILED(hr))
        return hr;

    if (Item.displayname == NULL || (ULONG_PTR)Item.displayname == (ULONG_PTR)MMC_TEXTCALLBACK)
        return S_FALSE;

    int Length = 0;
    while (Length < MMC_MAX_NAME_CHARS && Item.displayname[Length] != 0)
        Length++;

    PWSTR pBuffer = Name.GetBuffer(Length);
    if (pBuffer == NULL)
        return E_OUTOFMEMORY;
    memcpy(pBuffer, Item.displayname, Length * sizeof(WCHAR));
    Name.ReleaseBuffer(Length);
    return S_OK;
}

HRESULT
CSnapinInstance::QueryImage(LONG_PTR Handle, BOOL bOpen, int *pIndex)
{
    CBusyScope Busy;
    if (pIndex == NULL)
        return E_POINTER;

    *pIndex = 0;

    if (m_bShutdown || m_pComponentData == NULL)
        return E_UNEXPECTED;

    CScopeNode *pNode = m_pTree->Find(Handle);
    if (pNode == NULL || pNode->Owner != this)
        return E_INVALIDARG;

    SCOPEDATAITEM Item;
    memset(&Item, 0, sizeof(Item));
    Item.mask = bOpen ? SDI_OPENIMAGE : SDI_IMAGE;
    Item.ID = (HSCOPEITEM)Handle;
    Item.lParam = (LPARAM)pNode->Cookie;

    HRESULT hr = m_pComponentData->GetDisplayInfo(&Item);
    if (FAILED(hr))
        return hr;

    int Index = bOpen ? Item.nOpenImage : Item.nImage;
    if (Index < 0 || Index > MMC_MAX_IMAGE_INDEX)
        return E_INVALIDARG;

    *pIndex = Index;
    return S_OK;
}

HRESULT
CSnapinInstance::SetImage(int VirtualIndex, HICON hIcon)
{
    if (hIcon == NULL)
        return E_POINTER;

    if (VirtualIndex < 0 || VirtualIndex > MMC_MAX_IMAGE_INDEX)
        return E_INVALIDARG;

    /* The value comes from the snap-in: it has to be an icon */
    ICONINFO Info;
    if (!GetIconInfo(hIcon, &Info))
        return E_INVALIDARG;
    if (Info.hbmMask)
        DeleteObject(Info.hbmMask);
    if (Info.hbmColor)
        DeleteObject(Info.hbmColor);

    int Index = Host() ? Host()->AddScopeIcon(hIcon) : -1;
    if (Index < 0)
        return E_FAIL;

    m_ImageMap[VirtualIndex] = Index;
    return S_OK;
}

HRESULT
CSnapinInstance::SetImageStrip(HBITMAP hSmall, int StartIndex, COLORREF Mask)
{
    if (hSmall == NULL)
        return E_POINTER;

    BITMAP Bitmap;
    if (GetObject(hSmall, sizeof(Bitmap), &Bitmap) != sizeof(Bitmap))
        return E_INVALIDARG;

    if (Bitmap.bmHeight != 16 || Bitmap.bmWidth < 16 || (Bitmap.bmWidth % 16) != 0)
        return E_INVALIDARG;

    int Count = Bitmap.bmWidth / 16;
    if (StartIndex < 0 || StartIndex > MMC_MAX_IMAGE_INDEX || Count > MMC_MAX_IMAGE_INDEX + 1 - StartIndex)
        return E_INVALIDARG;

    HIMAGELIST hImageList = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, Count, 0);
    if (hImageList == NULL)
        return E_OUTOFMEMORY;

    HRESULT hr = S_OK;
    if (ImageList_AddMasked(hImageList, hSmall, Mask) < 0)
        hr = E_INVALIDARG;

    for (int i = 0; SUCCEEDED(hr) && i < Count; i++)
    {
        HICON hIcon = ImageList_GetIcon(hImageList, i, ILD_NORMAL);
        if (hIcon == NULL)
        {
            hr = E_FAIL;
            break;
        }

        int Index = Host() ? Host()->AddScopeIcon(hIcon) : -1;
        DestroyIcon(hIcon);
        if (Index < 0)
        {
            hr = E_FAIL;
            break;
        }

        m_ImageMap[StartIndex + i] = Index;
    }

    ImageList_Destroy(hImageList);
    return hr;
}

int
CSnapinInstance::MapImage(int VirtualIndex) const
{
    if (VirtualIndex < 0 || VirtualIndex > MMC_MAX_IMAGE_INDEX)
        return 0;

    int Index = m_ImageMap[VirtualIndex];
    return Index < 0 ? 0 : Index;
}

/* Persistence */

static HRESULT
StreamToBytes(IStream *pStream, CByteBuf &Bytes)
{
    LARGE_INTEGER Zero;
    ULARGE_INTEGER End;
    Zero.QuadPart = 0;

    HRESULT hr = pStream->Seek(Zero, STREAM_SEEK_CUR, &End);
    if (FAILED(hr))
        return hr;

    if (End.QuadPart > MMC_MAX_PERSIST_BYTES)
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);

    hr = pStream->Seek(Zero, STREAM_SEEK_SET, NULL);
    if (FAILED(hr))
        return hr;

    SIZE_T Size = (SIZE_T)End.QuadPart;
    Bytes.Clear();
    if (Size == 0)
        return S_OK;

    if (!Bytes.SetSize(Size))
        return E_OUTOFMEMORY;

    ULONG Read = 0;
    hr = pStream->Read(Bytes.Data(), (ULONG)Size, &Read);
    if (FAILED(hr))
        return hr;

    return (Read == Size) ? S_OK : E_FAIL;
}

static HRESULT
BytesToStream(const BYTE *pbData, SIZE_T cbData, IStream **ppStream)
{
    IStream *pStream = NULL;
    HRESULT hr = CreateStreamOnHGlobal(NULL, TRUE, &pStream);
    if (FAILED(hr))
        return hr;

    if (cbData)
    {
        ULONG Written = 0;
        hr = pStream->Write(pbData, (ULONG)cbData, &Written);
        if (FAILED(hr) || Written != cbData)
        {
            pStream->Release();
            return FAILED(hr) ? hr : E_FAIL;
        }
    }

    LARGE_INTEGER Zero;
    Zero.QuadPart = 0;
    pStream->Seek(Zero, STREAM_SEEK_SET, NULL);

    *ppStream = pStream;
    return S_OK;
}

/* IPersistStreamInit and IPersistStream have the same Load, Save and IsDirty; only InitNew differs */
template<class T>
static HRESULT
LoadFromStream(T *pPersist, const BYTE *pbData, SIZE_T cbData)
{
    IStream *pStream = NULL;
    HRESULT hr = BytesToStream(pbData, cbData, &pStream);
    if (SUCCEEDED(hr))
    {
        hr = pPersist->Load(pStream);
        pStream->Release();
    }
    return hr;
}

template<class T>
static HRESULT
SaveToStream(T *pPersist, const CByteBuf &Cache, BOOL bHaveCache, CByteBuf &Bytes)
{
    /* Not dirty and the bytes it was loaded from are known: write those back */
    if (bHaveCache && pPersist->IsDirty() == S_FALSE)
        return Bytes.Assign(Cache) ? S_OK : E_OUTOFMEMORY;

    IStream *pStream = NULL;
    HRESULT hr = CreateStreamOnHGlobal(NULL, TRUE, &pStream);
    if (SUCCEEDED(hr))
    {
        hr = pPersist->Save(pStream, TRUE);
        if (SUCCEEDED(hr))
            hr = StreamToBytes(pStream, Bytes);
        pStream->Release();
    }
    return hr;
}

HRESULT
CSnapinInstance::LoadState(const BYTE *pbData, SIZE_T cbData)
{
    CBusyScope Busy;
    if (m_bShutdown || m_pComponentData == NULL || !m_bInitialized)
        return E_UNEXPECTED;

    if (cbData > MMC_MAX_PERSIST_BYTES)
        return E_INVALIDARG;

    if (cbData != 0 && pbData == NULL)
        return E_POINTER;

    BOOL bHaveData = (cbData != 0);

    /* Remember the bytes: if the snap-in does not change, they are written back as they are */
    m_Cached.Clear();
    m_bHaveCache = FALSE;
    if (bHaveData)
    {
        if (!m_Cached.Assign(pbData, cbData))
            return E_OUTOFMEMORY;
        m_bHaveCache = TRUE;
    }

    HRESULT hr;
    IPersistStreamInit *pInit = NULL;
    IPersistStream *pPersistStream = NULL;
    IPersistStorage *pPersistStorage = NULL;

    if (SUCCEEDED(m_pComponentData->QueryInterface(IID_IPersistStreamInit, (void **)&pInit)) && pInit)
    {
        hr = bHaveData ? LoadFromStream(pInit, pbData, cbData) : pInit->InitNew();
        pInit->Release();
        return hr;
    }

    if (SUCCEEDED(m_pComponentData->QueryInterface(IID_IPersistStream, (void **)&pPersistStream)) && pPersistStream)
    {
        /* No InitNew on this interface: a snap-in with nothing saved has nothing to load */
        hr = bHaveData ? LoadFromStream(pPersistStream, pbData, cbData) : S_OK;
        pPersistStream->Release();
        return hr;
    }

    if (SUCCEEDED(m_pComponentData->QueryInterface(IID_IPersistStorage, (void **)&pPersistStorage)) && pPersistStorage)
    {
        ILockBytes *pLockBytes = NULL;
        IStorage *pStorage = NULL;

        hr = CreateILockBytesOnHGlobal(NULL, TRUE, &pLockBytes);
        if (SUCCEEDED(hr) && bHaveData)
        {
            ULONG Written = 0;
            ULARGE_INTEGER Offset;
            Offset.QuadPart = 0;
            hr = pLockBytes->WriteAt(Offset, pbData, (ULONG)cbData, &Written);
            if (SUCCEEDED(hr) && Written != cbData)
                hr = E_FAIL;
        }

        if (SUCCEEDED(hr))
        {
            if (bHaveData)
                hr = StgOpenStorageOnILockBytes(pLockBytes, NULL, STGM_READWRITE | STGM_SHARE_EXCLUSIVE, NULL, 0, &pStorage);
            else
                hr = StgCreateDocfileOnILockBytes(pLockBytes, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &pStorage);
        }

        if (SUCCEEDED(hr))
        {
            hr = bHaveData ? pPersistStorage->Load(pStorage) : pPersistStorage->InitNew(pStorage);
            pStorage->Release();
        }

        if (pLockBytes)
            pLockBytes->Release();
        pPersistStorage->Release();
        return hr;
    }

    /* The snap-in persists nothing */
    m_Cached.Clear();
    m_bHaveCache = FALSE;
    return S_FALSE;
}

HRESULT
CSnapinInstance::SaveState(CByteBuf &Bytes)
{
    CBusyScope Busy;
    Bytes.Clear();

    if (m_bShutdown || m_pComponentData == NULL)
        return E_UNEXPECTED;

    HRESULT hr;
    IPersistStreamInit *pInit = NULL;
    IPersistStream *pPersistStream = NULL;
    IPersistStorage *pPersistStorage = NULL;

    /* Interface order: IPersistStreamInit, IPersistStream, IPersistStorage */
    if (SUCCEEDED(m_pComponentData->QueryInterface(IID_IPersistStreamInit, (void **)&pInit)) && pInit)
    {
        hr = SaveToStream(pInit, m_Cached, m_bHaveCache, Bytes);
        pInit->Release();
        if (FAILED(hr))
            Bytes.Clear();
        return FAILED(hr) ? hr : S_OK;
    }

    if (SUCCEEDED(m_pComponentData->QueryInterface(IID_IPersistStream, (void **)&pPersistStream)) && pPersistStream)
    {
        hr = SaveToStream(pPersistStream, m_Cached, m_bHaveCache, Bytes);
        pPersistStream->Release();
        if (FAILED(hr))
            Bytes.Clear();
        return FAILED(hr) ? hr : S_OK;
    }

    if (SUCCEEDED(m_pComponentData->QueryInterface(IID_IPersistStorage, (void **)&pPersistStorage)) && pPersistStorage)
    {
        if (m_bHaveCache && pPersistStorage->IsDirty() == S_FALSE)
        {
            hr = Bytes.Assign(m_Cached) ? S_OK : E_OUTOFMEMORY;
            pPersistStorage->Release();
            return hr;
        }

        ILockBytes *pLockBytes = NULL;
        IStorage *pStorage = NULL;

        hr = CreateILockBytesOnHGlobal(NULL, TRUE, &pLockBytes);
        if (SUCCEEDED(hr))
            hr = StgCreateDocfileOnILockBytes(pLockBytes, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &pStorage);

        if (SUCCEEDED(hr))
        {
            hr = pPersistStorage->Save(pStorage, FALSE);
            if (SUCCEEDED(hr))
                hr = pStorage->Commit(STGC_DEFAULT);
            if (SUCCEEDED(hr))
                pPersistStorage->SaveCompleted(NULL);
            pStorage->Release();
        }

        if (SUCCEEDED(hr))
        {
            STATSTG Stat;
            hr = pLockBytes->Stat(&Stat, STATFLAG_NONAME);
            if (SUCCEEDED(hr))
            {
                if (Stat.cbSize.QuadPart > MMC_MAX_PERSIST_BYTES)
                    hr = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
                else if (Stat.cbSize.QuadPart != 0)
                {
                    SIZE_T Size = (SIZE_T)Stat.cbSize.QuadPart;
                    if (!Bytes.SetSize(Size))
                        hr = E_OUTOFMEMORY;
                    else
                    {
                        ULONG Read = 0;
                        ULARGE_INTEGER Offset;
                        Offset.QuadPart = 0;
                        hr = pLockBytes->ReadAt(Offset, Bytes.Data(), (ULONG)Size, &Read);
                        if (SUCCEEDED(hr) && Read != Size)
                            hr = E_FAIL;
                    }
                }
            }
        }

        if (pLockBytes)
            pLockBytes->Release();
        pPersistStorage->Release();

        if (FAILED(hr))
        {
            Bytes.Clear();
            return hr;
        }
        return S_OK;
    }

    return S_FALSE;
}
