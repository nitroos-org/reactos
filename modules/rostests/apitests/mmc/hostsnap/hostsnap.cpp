/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A snap-in for the end to end test of the console program
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The snap-in appends a line to the file named by the environment variable MMCHOSTSNAP_LOG for every call the console
 * makes. When its node is expanded it inserts two items, changes its data, and asks the console window to save and
 * close, so that one run covers load, expand, save and release.
 */

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <ocidl.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <mmc.h>

/* IDM_FILE_SAVE of the console program */
#define COMMAND_FILE_SAVE 1012
#define COMMAND_FILE_NEW 1010

static void
Log(const char *Format, ...)
{
    char Path[MAX_PATH];
    char Line[300];
    va_list Args;
    DWORD Written;

    if (GetEnvironmentVariableA("MMCHOSTSNAP_LOG", Path, sizeof(Path)) == 0)
        return;

    HANDLE hFile = CreateFileA(Path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;

    va_start(Args, Format);
    _vsnprintf(Line, sizeof(Line) - 2, Format, Args);
    va_end(Args);
    Line[sizeof(Line) - 2] = 0;
    strcat(Line, "\n");
    WriteFile(hFile, Line, (DWORD)strlen(Line), &Written, NULL);
    CloseHandle(hFile);
}

/* IDM_FILE_ADD of the console program */
#define COMMAND_FILE_ADD 1014

/* Plays the user of the Add/Remove Snap-in dialog: waits for the dialog and presses OK, which is where the dialog
   changes the snap-ins of the console. Then it closes the console. */
static DWORD WINAPI
AddDialogUser(LPVOID pArg)
{
    HWND hMain = (HWND)pArg;
    HWND hDialog = NULL;
    DWORD Start = GetTickCount();
    DWORD_PTR Result;

    while (hDialog == NULL && GetTickCount() - Start < 8000)
    {
        HWND hWnd = NULL;
        while ((hWnd = FindWindowExW(NULL, hWnd, L"#32770", NULL)) != NULL)
        {
            if (GetWindow(hWnd, GW_OWNER) == hMain && IsWindowVisible(hWnd))
            {
                hDialog = hWnd;
                break;
            }
        }
        if (hDialog == NULL)
            Sleep(20);
    }

    if (hDialog != NULL)
    {
        SendMessageTimeoutW(hDialog, WM_COMMAND, IDOK, 0, SMTO_ABORTIFHUNG, 5000, &Result);
        Log("Dialog closed");
    }
    PostMessageW(hMain, WM_CLOSE, 0, 0);
    return 0;
}

/* Plays the user while the snap-in's prompt is up and the frame is a button on the task bar: asks the frame to close
   (three times, once as the system menu does), looks at the frame, answers the prompt. */
static DWORD WINAPI
PromptUser(LPVOID pArg)
{
    HWND hMain = (HWND)pArg;
    HWND hPrompt = NULL;
    DWORD Start = GetTickCount();

    /* a prompt of a minimized frame may be hidden: it is found by its owner and class, visible or not */
    while (hPrompt == NULL && GetTickCount() - Start < 8000)
    {
        HWND hWnd = NULL;
        while ((hWnd = FindWindowExW(NULL, hWnd, L"#32770", NULL)) != NULL)
        {
            if (GetWindow(hWnd, GW_OWNER) == hMain)
            {
                hPrompt = hWnd;
                break;
            }
        }
        if (hPrompt == NULL)
            Sleep(20);
    }
    if (hPrompt == NULL)
    {
        Log("No prompt");
        PostMessageW(hMain, WM_CLOSE, 0, 0);
        return 0;
    }

    PostMessageW(hMain, WM_CLOSE, 0, 0);
    PostMessageW(hMain, WM_CLOSE, 0, 0);
    PostMessageW(hMain, WM_SYSCOMMAND, SC_CLOSE, 0);
    Sleep(500);

    Log("Prompt frame enabled %d iconic %d prompt enabled %d", IsWindowEnabled(hMain) != 0, IsIconic(hMain) != 0,
        IsWindowEnabled(hPrompt) != 0);

    /* logged first: the console may be gone as soon as the prompt has its answer */
    Log("Prompt answered");
    DWORD_PTR Result;
    SendMessageTimeoutW(hPrompt, WM_COMMAND, IDOK, 0, SMTO_ABORTIFHUNG, 5000, &Result);
    return 0;
}

class CHostSnapin : public IComponentData, public IPersistStreamInit
{
    LONG m_Ref;
    IConsole2 *m_pConsole;
    IConsoleNameSpace2 *m_pNameSpace;
    char m_Data[128];
    BOOL m_bDirty;

public:
    class CObject : public IDataObject
    {
        LONG m_Ref;
    public:
        CObject() : m_Ref(1) { }
        virtual ~CObject() { }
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


    CHostSnapin() : m_Ref(1), m_pConsole(NULL), m_pNameSpace(NULL), m_bDirty(FALSE) { m_Data[0] = 0; }
    virtual ~CHostSnapin() { Log("Release"); }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        *ppv = NULL;
        if (riid == IID_IUnknown || riid == IID_IComponentData)
            *ppv = static_cast<IComponentData *>(this);
        else if (riid == IID_IPersistStreamInit)
            *ppv = static_cast<IPersistStreamInit *>(this);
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

    STDMETHODIMP Initialize(LPUNKNOWN pUnknown)
    {
        Log("Initialize");
        HRESULT hr = pUnknown->QueryInterface(IID_IConsole2, (void **)&m_pConsole);
        if (SUCCEEDED(hr))
            hr = pUnknown->QueryInterface(IID_IConsoleNameSpace2, (void **)&m_pNameSpace);
        return hr;
    }

    STDMETHODIMP CreateComponent(LPCOMPONENT *ppComponent);

    STDMETHODIMP Notify(LPDATAOBJECT, MMC_NOTIFY_TYPE Event, LPARAM Arg, LPARAM Param)
    {
        if (Event != MMCN_EXPAND || !Arg)
            return S_OK;

        Log("Expand");

        SCOPEDATAITEM Item;
        memset(&Item, 0, sizeof(Item));
        Item.mask = SDI_STR | SDI_PARAM;
        Item.relativeID = (HSCOPEITEM)Param;
        Item.displayname = (LPOLESTR)L"First item";
        Item.lParam = 1;
        Log("Insert1 %ld", (long)m_pNameSpace->InsertItem(&Item));
        Item.displayname = (LPOLESTR)L"Second item";
        Item.lParam = 2;
        Log("Insert2 %ld", (long)m_pNameSpace->InsertItem(&Item));

        return S_OK;
    }

    /* the component of a view reports that the pane is shown: change the data, save and close */
    void ViewShown(IConsole2 *pConsole, BOOL bActivated = FALSE)
    {
        char Mode[16];

        /* the Add/Remove Snap-in test needs a window that is active: it starts with the activation of the pane */
        BOOL bAddMode = GetEnvironmentVariableA("MMCHOSTSNAP_MODE", Mode, sizeof(Mode)) != 0 && strcmp(Mode, "add") == 0;
        if (bAddMode != bActivated)
            return;

        /* the modes of the busy tests: ask for the close or File New from inside this call and keep the message loop
           running; the console must wait until this call has returned */
        if (GetEnvironmentVariableA("MMCHOSTSNAP_MODE", Mode, sizeof(Mode)) != 0)
        {
            HWND hMain = NULL;
            if (pConsole->GetMainWindow(&hMain) == S_OK && hMain != NULL)
            {
                BOOL bNew = strcmp(Mode, "new") == 0;
                DWORD Start = GetTickCount();
                MSG Msg;

                BOOL bAdd = strcmp(Mode, "add") == 0;
                BOOL bPrompt = strcmp(Mode, "prompt") == 0;

                if (bPrompt)
                {
                    /* a modal prompt of the snap-in, owned by the frame, while the frame is minimized and is asked to
                       close: the console waits for the call, and the user has to be able to answer */
                    HANDLE hThread = CreateThread(NULL, 0, PromptUser, hMain, 0, NULL);
                    if (hThread)
                        CloseHandle(hThread);
                    ShowWindow(hMain, SW_MINIMIZE);
                    MessageBoxW(hMain, L"The snap-in asks something.", L"Snap-in", MB_OK);
                    Log("Prompt returned");
                    Log("Pumped alive %ld", (long)IsWindow(hMain));
                    return;
                }

                BOOL bAddPosted = FALSE;

                if (bAdd)
                {
                    /* the dialog changes the snap-ins: that must not happen while this call runs */
                    HANDLE hThread = CreateThread(NULL, 0, AddDialogUser, hMain, 0, NULL);
                    if (hThread)
                        CloseHandle(hThread);
                }
                else if (bNew)
                    PostMessageW(hMain, WM_COMMAND, COMMAND_FILE_NEW, 0);
                else
                    PostMessageW(hMain, WM_CLOSE, 0, 0);

                while (IsWindow(hMain) && GetTickCount() - Start < (bAdd ? 3000 : 1500))
                {
                    /* the console takes the command only when a window of it is active */
                    if (bAdd && !bAddPosted)
                    {
                        HWND hClient = FindWindowExW(hMain, NULL, L"MDICLIENT", NULL);
                        if (hClient != NULL && SendMessageW(hClient, WM_MDIGETACTIVE, 0, 0) != 0)
                        {
                            PostMessageW(hMain, WM_COMMAND, COMMAND_FILE_ADD, 0);
                            bAddPosted = TRUE;
                        }
                    }

                    while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                    {
                        TranslateMessage(&Msg);
                        DispatchMessageW(&Msg);
                    }
                    Sleep(10);
                }
                Log("Pumped alive %ld", (long)IsWindow(hMain));

                /* File New leaves the console open: close it afterwards */
                if (bNew)
                    PostMessageW(hMain, WM_CLOSE, 0, 0);
            }
            return;
        }

        /* change the data, so that the console has something new to save */
        strcat(m_Data, "+expanded");
        m_bDirty = TRUE;

        HWND hWnd = NULL;
        HRESULT hr = pConsole->GetMainWindow(&hWnd);
        Log("Window %ld", (long)(hr == S_OK && hWnd != NULL));
        if (hWnd)
        {
            PostMessageW(hWnd, WM_COMMAND, COMMAND_FILE_SAVE, 0);
            PostMessageW(hWnd, WM_CLOSE, 0, 0);
        }
    }

    STDMETHODIMP Destroy()
    {
        Log("Destroy");
        if (m_pConsole)
            m_pConsole->Release();
        if (m_pNameSpace)
            m_pNameSpace->Release();
        m_pConsole = NULL;
        m_pNameSpace = NULL;
        return S_OK;
    }

    STDMETHODIMP QueryDataObject(MMC_COOKIE, DATA_OBJECT_TYPES, LPDATAOBJECT *ppDataObject)
    {
        *ppDataObject = new CObject();
        return S_OK;
    }

    STDMETHODIMP GetDisplayInfo(SCOPEDATAITEM *) { return S_OK; }
    STDMETHODIMP CompareObjects(LPDATAOBJECT, LPDATAOBJECT) { return S_FALSE; }

    STDMETHODIMP GetClassID(CLSID *pClassID) { memset(pClassID, 0, sizeof(*pClassID)); return S_OK; }
    STDMETHODIMP IsDirty() { return m_bDirty ? S_OK : S_FALSE; }

    STDMETHODIMP Load(LPSTREAM pStream)
    {
        ULONG Read = 0;
        HRESULT hr = pStream->Read(m_Data, sizeof(m_Data) - 1, &Read);
        m_Data[Read] = 0;
        Log("Load %s", m_Data);
        return hr;
    }

    STDMETHODIMP Save(LPSTREAM pStream, BOOL fClearDirty)
    {
        ULONG Written;
        Log("Save %s", m_Data);
        return pStream->Write(m_Data, (ULONG)strlen(m_Data), &Written);
    }

    STDMETHODIMP GetSizeMax(ULARGE_INTEGER *pcbSize) { pcbSize->QuadPart = sizeof(m_Data); return S_OK; }
    STDMETHODIMP InitNew() { Log("InitNew"); return S_OK; }
};


/* The component of a view: puts one item into the result list and reports that it was shown */
class CHostComponent : public IComponent
{
    LONG m_Ref;
    CHostSnapin *m_pOwner;
    IConsole2 *m_pConsole;
    IResultData2 *m_pResult;
    IHeaderCtrl2 *m_pHeader;

public:
    CHostComponent(CHostSnapin *pOwner) : m_Ref(1), m_pOwner(pOwner), m_pConsole(NULL), m_pResult(NULL), m_pHeader(NULL)
    {
        pOwner->AddRef();
    }
    virtual ~CHostComponent()
    {
        if (m_pConsole)
            m_pConsole->Release();
        if (m_pResult)
            m_pResult->Release();
        if (m_pHeader)
            m_pHeader->Release();
        m_pOwner->Release();
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (riid == IID_IUnknown || riid == IID_IComponent)
        {
            *ppv = static_cast<IComponent *>(this);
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

    STDMETHODIMP Initialize(LPCONSOLE pConsole)
    {
        Log("Component");
        HRESULT hr = pConsole->QueryInterface(IID_IConsole2, (void **)&m_pConsole);
        if (SUCCEEDED(hr))
            hr = pConsole->QueryInterface(IID_IResultData2, (void **)&m_pResult);
        if (SUCCEEDED(hr))
            hr = pConsole->QueryInterface(IID_IHeaderCtrl2, (void **)&m_pHeader);
        return hr;
    }

    STDMETHODIMP Notify(LPDATAOBJECT, MMC_NOTIFY_TYPE Event, LPARAM Arg, LPARAM)
    {
        if (Event == MMCN_ACTIVATE && Arg)
        {
            static BOOL bDone = FALSE;
            if (!bDone)
            {
                bDone = TRUE;
                Log("Activate");
                m_pOwner->ViewShown(m_pConsole, TRUE);
            }
            return S_OK;
        }

        if (Event != MMCN_SHOW || !Arg)
            return S_OK;

        Log("Show");
        m_pHeader->InsertColumn(0, L"Name", LVCFMT_LEFT, 150);
        RESULTDATAITEM Item;
        memset(&Item, 0, sizeof(Item));
        Item.mask = RDI_STR | RDI_PARAM;
        Item.str = (LPOLESTR)L"Row";
        Item.lParam = 7;
        Log("Row %ld", (long)m_pResult->InsertItem(&Item));
        m_pOwner->ViewShown(m_pConsole);
        return S_OK;
    }

    STDMETHODIMP Destroy(MMC_COOKIE) { Log("ComponentDestroy"); return S_OK; }
    STDMETHODIMP QueryDataObject(MMC_COOKIE, DATA_OBJECT_TYPES, LPDATAOBJECT *ppDataObject)
    {
        *ppDataObject = new CHostSnapin::CObject();
        return S_OK;
    }
    STDMETHODIMP GetResultViewType(MMC_COOKIE, LPOLESTR *ppViewType, LONG *pOptions)
    {
        *ppViewType = NULL;
        *pOptions = 0;
        return S_FALSE;
    }
    STDMETHODIMP GetDisplayInfo(RESULTDATAITEM *) { return S_OK; }
    STDMETHODIMP CompareObjects(LPDATAOBJECT, LPDATAOBJECT) { return S_FALSE; }
};

STDMETHODIMP
CHostSnapin::CreateComponent(LPCOMPONENT *ppComponent)
{
    *ppComponent = new CHostComponent(this);
    return S_OK;
}

class CFactory : public IClassFactory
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
        *ppv = NULL;
        if (pOuter)
            return CLASS_E_NOAGGREGATION;
        CHostSnapin *pSnapin = new CHostSnapin();
        if (pSnapin == NULL)
            return E_OUTOFMEMORY;
        HRESULT hr = pSnapin->QueryInterface(riid, ppv);
        pSnapin->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL) { return S_OK; }
};

/* the class of the snap-in, made up for this test */
static const CLSID CLSID_EndToEndSnapin = { 0x0eecdfde, 0x1153, 0x423e, { 0x90, 0x71, 0x0d, 0xfd, 0x2d, 0x88, 0x38, 0x80 } };

static CFactory g_Factory;

STDAPI
DllCanUnloadNow(void)
{
    return S_FALSE;
}

STDAPI
DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv)
{
    if (ppv == NULL)
        return E_POINTER;
    *ppv = NULL;
    if (!IsEqualCLSID(rclsid, CLSID_EndToEndSnapin))
        return CLASS_E_CLASSNOTAVAILABLE;
    return g_Factory.QueryInterface(riid, ppv);
}
