/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The columns with a date in the details of a folder have room for the date and the time
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "shelltest.h"
#include <shellutils.h>
#include <strsafe.h>

#define COLUMN_MODIFIED 3   /* of every file system folder, by the documentation of IShellFolder2::GetDetailsOf */

class CTestBrowser : public IShellBrowser
{
public:
    HWND m_hwnd;

    CTestBrowser()
    {
        WNDCLASSEXW wx = { sizeof(wx) };
        wx.lpfnWndProc = DefWindowProcW;
        wx.hInstance = GetModuleHandleW(NULL);
        wx.lpszClassName = L"CDefViewDateColumnTest";
        RegisterClassExW(&wx);
        m_hwnd = CreateWindowExW(0, wx.lpszClassName, L"test", WS_OVERLAPPEDWINDOW, 0, 0, 700, 300,
                                 NULL, NULL, wx.hInstance, NULL);
        ShowWindow(m_hwnd, SW_SHOWNA);
    }
    ~CTestBrowser() { DestroyWindow(m_hwnd); }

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
    STDMETHOD(SendControlMsg)(UINT, UINT, WPARAM, LPARAM, LRESULT *pret) override
    {
        if (pret)
            *pret = 0;
        return S_OK;
    }
    STDMETHOD(QueryActiveShellView)(IShellView **) override { return E_NOTIMPL; }
    STDMETHOD(OnViewWindowActive)(IShellView *) override { return E_NOTIMPL; }
    STDMETHOD(SetToolbarItems)(LPTBBUTTONSB, UINT, UINT) override { return E_NOTIMPL; }
};

static BOOL MakeFile(PCWSTR pszFile)
{
    /* Two digits wherever there can be two */
    SYSTEMTIME st = { 2026, 12, 2, 29, 22, 53, 40, 0 };
    FILETIME ftLocal, ft;
    HANDLE hFile = CreateFileW(pszFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    BOOL bDone = SystemTimeToFileTime(&st, &ftLocal) && LocalFileTimeToFileTime(&ftLocal, &ft) &&
                 SetFileTime(hFile, NULL, NULL, &ft);
    CloseHandle(hFile);
    return bDone;
}

static void TestView(IShellFolder *psf)
{
    SFV_CREATE sfvc = { sizeof(sfvc), psf };
    CComPtr<IShellView> psv;
    CTestBrowser browser;
    FOLDERSETTINGS fs = { FVM_DETAILS, 0 };
    RECT rc = { 0, 0, 680, 250 };
    HWND hwndView = NULL, hwndList;
    DWORD start;
    MSG msg;

    HRESULT hr = SHCreateShellFolderView(&sfvc, &psv);
    ok_hex(hr, S_OK);
    if (FAILED(hr))
        return;
    hr = psv->CreateViewWindow(NULL, &fs, &browser, &rc, &hwndView);
    ok_hex(hr, S_OK);
    hwndList = FindWindowExW(hwndView, NULL, WC_LISTVIEWW, NULL);
    ok(hwndList != NULL, "The view has no list\n");

    start = GetTickCount();
    while (GetTickCount() - start < 5000 && ListView_GetItemCount(hwndList) < 1)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(20);
    }
    ok_int(ListView_GetItemCount(hwndList), 1);

    INT iFound = -1;
    for (INT i = 0; i < Header_GetItemCount(ListView_GetHeader(hwndList)); i++)
    {
        LVCOLUMNW lvc = { LVCF_SUBITEM };
        if (SendMessageW(hwndList, LVM_GETCOLUMNW, i, (LPARAM)&lvc) && lvc.iSubItem == COLUMN_MODIFIED)
            iFound = i;
    }
    ok(iFound >= 0, "There is no column with the date\n");
    if (iFound >= 0)
    {
        WCHAR szText[100] = L"";
        LVITEMW lvi = { 0 };
        lvi.iSubItem = iFound;
        lvi.pszText = szText;
        lvi.cchTextMax = _countof(szText);
        SendMessageW(hwndList, LVM_GETITEMTEXTW, 0, (LPARAM)&lvi);
        ok(wcsstr(szText, L"29") && wcsstr(szText, L"53"), "The text is '%ls'\n", szText);

        INT cxDefault = ListView_GetColumnWidth(hwndList, iFound);
        INT cxText = (INT)SendMessageW(hwndList, LVM_GETSTRINGWIDTHW, 0, (LPARAM)szText);
        ListView_SetColumnWidth(hwndList, iFound, LVSCW_AUTOSIZE);
        INT cxNeeded = ListView_GetColumnWidth(hwndList, iFound);
        ok(cxNeeded >= cxText && cxText > 0, "'%ls' is %d wide and gets a column of %d\n", szText, cxText, cxNeeded);
        ok(cxDefault >= cxNeeded, "The column is %d wide, '%ls' needs %d\n", cxDefault, szText, cxNeeded);
    }
    psv->DestroyViewWindow();
}

static WORD GetColumnChars(IShellFolder2 *psf2, UINT iColumn)
{
    SHELLDETAILS sd = { 0 };
    WCHAR szTitle[MAX_PATH];
    HRESULT hr = psf2->GetDetailsOf(NULL, iColumn, &sd);
    ok(hr == S_OK, "Column %u: 0x%lx\n", iColumn, hr);
    if (FAILED(hr))
        return 0;
    StrRetToBufW(&sd.str, NULL, szTitle, _countof(szTitle));
    return sd.cxChar;
}

START_TEST(CDefViewDateColumn)
{
    WCHAR szDir[MAX_PATH], szFile[MAX_PATH];
    HRESULT hr;

    CoInitialize(NULL);

    GetTempPathW(_countof(szDir), szDir);
    StringCchCatW(szDir, _countof(szDir), L"CDefViewDateColumnTest");
    CreateDirectoryW(szDir, NULL);
    PathCombineW(szFile, szDir, L"file.txt");
    ok(MakeFile(szFile), "Cannot make the file, error %lu\n", GetLastError());

    {
        CComPtr<IShellFolder> psfDesktop, psf;
        CComPtr<IShellFolder2> psf2, psf2Bin;
        CComHeapPtr<ITEMIDLIST> pidlDir, pidlBin;

        hr = SHGetDesktopFolder(&psfDesktop);
        ok_hex(hr, S_OK);
        hr = SHParseDisplayName(szDir, NULL, &pidlDir, 0, NULL);
        ok_hex(hr, S_OK);
        hr = psfDesktop->BindToObject(pidlDir, NULL, IID_PPV_ARG(IShellFolder, &psf));
        ok_hex(hr, S_OK);
        if (SUCCEEDED(hr))
        {
            TestView(psf);

            /* The Recycle Bin has the same text in the columns for the time of deletion and of the last change */
            hr = psf->QueryInterface(IID_PPV_ARG(IShellFolder2, &psf2));
            ok_hex(hr, S_OK);
            hr = SHGetSpecialFolderLocation(NULL, CSIDL_BITBUCKET, &pidlBin);
            ok_hex(hr, S_OK);
            hr = psfDesktop->BindToObject(pidlBin, NULL, IID_PPV_ARG(IShellFolder2, &psf2Bin));
            ok_hex(hr, S_OK);
            if (psf2 && psf2Bin)
            {
                WORD cchDate = GetColumnChars(psf2, COLUMN_MODIFIED);
                for (UINT iColumn = 0; iColumn < 20; iColumn++)
                {
                    SHCOLSTATEF State = 0;
                    if (FAILED(psf2Bin->GetDefaultColumnState(iColumn, &State)))
                        break;
                    if ((State & SHCOLSTATE_TYPEMASK) == SHCOLSTATE_TYPE_DATE)
                    {
                        WORD cch = GetColumnChars(psf2Bin, iColumn);
                        ok(cch >= cchDate, "Column %u of the Recycle Bin has %u characters, a folder %u\n", iColumn, cch, cchDate);
                    }
                }
            }
        }
    }

    DeleteFileW(szFile);
    RemoveDirectoryW(szDir);
    CoUninitialize();
}
