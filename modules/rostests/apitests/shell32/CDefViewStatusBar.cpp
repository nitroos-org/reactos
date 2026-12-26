/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The status bar of a file system view for a file larger than 4 GB
 */

#include "shelltest.h"
#include <winioctl.h>
#include <shellutils.h>
#include <ntquery.h> // PID_STG_*
#include <strsafe.h>

#define BIG_SIZE 4445220864ULL

static WCHAR g_szLastSize[MAX_PATH];
static LONG g_cSizeTexts;

class CStatusBrowser : public IShellBrowser
{
public:
    HWND m_hwnd;

    CStatusBrowser()
    {
        WNDCLASSEXW wx = { sizeof(wx) };
        wx.lpfnWndProc = DefWindowProcW;
        wx.hInstance = GetModuleHandleW(NULL);
        wx.lpszClassName = L"CDefViewStatusBarTest";
        RegisterClassExW(&wx);
        m_hwnd = CreateWindowExW(0, wx.lpszClassName, L"test", WS_OVERLAPPEDWINDOW, 0, 0, 400, 300,
                                 NULL, NULL, wx.hInstance, NULL);
        ShowWindow(m_hwnd, SW_SHOWNA);
    }
    ~CStatusBrowser() { DestroyWindow(m_hwnd); }

    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override
    {
        if (riid == IID_IShellBrowser || riid == IID_IUnknown)
        {
            *ppv = this;
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return 2; }
    STDMETHOD_(ULONG, Release)() override { return 1; }
    STDMETHOD(GetWindow)(HWND *phwnd) override { *phwnd = m_hwnd; return S_OK; }
    STDMETHOD(ContextSensitiveHelp)(BOOL) override { return E_NOTIMPL; }
    STDMETHOD(InsertMenusSB)(HMENU, LPOLEMENUGROUPWIDTHS) override { return S_OK; }
    STDMETHOD(SetMenuSB)(HMENU, HOLEMENU, HWND) override { return S_OK; }
    STDMETHOD(RemoveMenusSB)(HMENU) override { return E_NOTIMPL; }
    STDMETHOD(SetStatusTextSB)(LPCWSTR) override { return E_NOTIMPL; }
    STDMETHOD(EnableModelessSB)(BOOL) override { return E_NOTIMPL; }
    STDMETHOD(TranslateAcceleratorSB)(MSG *, WORD) override { return E_NOTIMPL; }
    STDMETHOD(BrowseObject)(PCUIDLIST_RELATIVE, UINT) override { return E_NOTIMPL; }
    STDMETHOD(GetViewStateStream)(DWORD, IStream **) override { return E_NOTIMPL; }
    STDMETHOD(GetControlWindow)(UINT, HWND *) override { return E_NOTIMPL; }
    STDMETHOD(SendControlMsg)(UINT id, UINT uMsg, WPARAM wParam, LPARAM lParam, LRESULT *pret) override
    {
        /* The second part of the status bar holds the size */
        if (id == FCW_STATUS && uMsg == SB_SETTEXTW && LOWORD(wParam) == 1)
        {
            StringCchCopyW(g_szLastSize, _countof(g_szLastSize), (PCWSTR)lParam);
            InterlockedIncrement(&g_cSizeTexts);
        }
        if (pret)
            *pret = 0;
        return S_OK;
    }
    STDMETHOD(QueryActiveShellView)(IShellView **) override { return E_NOTIMPL; }
    STDMETHOD(OnViewWindowActive)(IShellView *) override { return E_NOTIMPL; }
    STDMETHOD(SetToolbarItems)(LPTBBUTTONSB, UINT, UINT) override { return E_NOTIMPL; }
};

static BOOL MakeBigFile(PCWSTR pszFile)
{
    DWORD cb;
    LARGE_INTEGER pos;
    HANDLE hFile = CreateFileW(pszFile, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    DeviceIoControl(hFile, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &cb, NULL);
    pos.QuadPart = BIG_SIZE;
    BOOL bDone = SetFilePointerEx(hFile, pos, NULL, FILE_BEGIN) && SetEndOfFile(hFile);
    CloseHandle(hFile);
    return bDone;
}

START_TEST(CDefViewStatusBar)
{
    WCHAR szDir[MAX_PATH], szFile[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA fad;
    HRESULT hr;

    CoInitialize(NULL);

    GetTempPathW(_countof(szDir), szDir);
    StringCchCatW(szDir, _countof(szDir), L"CDefViewStatusBarTest");
    CreateDirectoryW(szDir, NULL);
    PathCombineW(szFile, szDir, L"big.bin");

    if (!MakeBigFile(szFile) ||
        !GetFileAttributesExW(szFile, GetFileExInfoStandard, &fad) ||
        (((UINT64)fad.nFileSizeHigh << 32) | fad.nFileSizeLow) != BIG_SIZE)
    {
        skip("Cannot make a file of %I64u bytes here\n", BIG_SIZE);
        DeleteFileW(szFile);
        RemoveDirectoryW(szDir);
        return;
    }

    {
        CComPtr<IShellFolder> psfDesktop, psf;
        CComPtr<IShellFolder2> psf2;
        CComHeapPtr<ITEMIDLIST> pidlDir;
        CComPtr<IEnumIDList> penum;
        PITEMID_CHILD pidl = NULL;
        ULONG fetched = 0;

        hr = SHGetDesktopFolder(&psfDesktop);
        ok_hex(hr, S_OK);
        hr = SHParseDisplayName(szDir, NULL, &pidlDir, 0, NULL);
        ok_hex(hr, S_OK);
        hr = psfDesktop->BindToObject(pidlDir, NULL, IID_PPV_ARG(IShellFolder, &psf));
        ok_hex(hr, S_OK);
        if (FAILED(hr))
            goto Cleanup;

        /* The folder reports the whole size of the item */
        hr = psf->EnumObjects(NULL, SHCONTF_NONFOLDERS, &penum);
        ok_hex(hr, S_OK);
        if (SUCCEEDED(hr) && penum->Next(1, &pidl, &fetched) == S_OK)
        {
            hr = psf->QueryInterface(IID_PPV_ARG(IShellFolder2, &psf2));
            if (SUCCEEDED(hr))
            {
                SHCOLUMNID scid = { PSGUID_STORAGE, PID_STG_SIZE };
                VARIANT v;
                VariantInit(&v);
                hr = psf2->GetDetailsEx(pidl, &scid, &v);
                ok_hex(hr, S_OK);
                if (SUCCEEDED(hr))
                    ok(V_VT(&v) == VT_UI8, "size type: %u\n", (UINT)V_VT(&v));
                if (SUCCEEDED(hr) && SUCCEEDED(VariantChangeType(&v, &v, 0, VT_UI8)))
                    ok(V_UI8(&v) == BIG_SIZE, "size from the folder: %I64u\n", V_UI8(&v));
                VariantClear(&v);

                SHELLDETAILS sd = { 0 };
                WCHAR szText[MAX_PATH] = L"";
                hr = psf2->GetDetailsOf(pidl, 1, &sd);
                ok_hex(hr, S_OK);
                if (SUCCEEDED(hr))
                {
                    WCHAR szExpected[MAX_PATH];

                    StrRetToBufW(&sd.str, pidl, szText, _countof(szText));
                    StrFormatKBSizeW(BIG_SIZE, szExpected, _countof(szExpected));
                    ok(!wcscmp(szText, szExpected), "size column text: '%ls', expected '%ls'\n", szText, szExpected);
                }
            }

            WIN32_FIND_DATAW wfd;
            hr = SHGetDataFromIDListW(psf, pidl, SHGDFIL_FINDDATA, &wfd, sizeof(wfd));
            ok_hex(hr, S_OK);
            if (SUCCEEDED(hr))
                ok((((UINT64)wfd.nFileSizeHigh << 32) | wfd.nFileSizeLow) == BIG_SIZE,
                   "find data size: high %lu, low %lu\n", wfd.nFileSizeHigh, wfd.nFileSizeLow);
            ILFree(pidl);
        }
        else
        {
            ok(0, "The file is not listed\n");
        }

        /* The status bar of a view of the folder names gigabytes */
        {
            SFV_CREATE sfvc = { sizeof(sfvc), psf };
            CComPtr<IShellView> psv;
            CStatusBrowser browser;
            FOLDERSETTINGS fs = { FVM_DETAILS, 0 };
            RECT rc = { 0, 0, 380, 250 };
            HWND hwndView = NULL;
            MSG msg;
            DWORD start;

            hr = SHCreateShellFolderView(&sfvc, &psv);
            ok_hex(hr, S_OK);
            if (SUCCEEDED(hr))
            {
                g_szLastSize[0] = UNICODE_NULL;
                g_cSizeTexts = 0;
                hr = psv->CreateViewWindow(NULL, &fs, &browser, &rc, &hwndView);
                ok_hex(hr, S_OK);
                start = GetTickCount();
                while (GetTickCount() - start < 3000 && !wcsstr(g_szLastSize, L"GB"))
                {
                    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
                    {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                    Sleep(20);
                }
                ok(wcsstr(g_szLastSize, L"GB") != NULL, "status text for the file: '%ls'\n", g_szLastSize);
                psv->DestroyViewWindow();
            }
        }
    }

Cleanup:
    DeleteFileW(szFile);
    RemoveDirectoryW(szDir);
    CoUninitialize();
}
