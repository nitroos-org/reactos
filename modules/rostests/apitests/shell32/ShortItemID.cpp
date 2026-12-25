/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     A shell folder reads an item list only within the size of its items
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "shelltest.h"
#include <pseh/pseh2.h>
#include <strsafe.h>

#define FILE_NAME L"ShortItemID test file.txt"

/* The list ends where a page without access begins, and what follows it has no access for more than 64 KB */
static BYTE *s_Page;
#define COMMITTED 0x1000
#define RESERVED  0x20000

static PITEMID_CHILD PlaceList(const void *pItem, WORD cb)
{
    BYTE *p = s_Page + COMMITTED - cb - sizeof(WORD);

    FillMemory(s_Page, COMMITTED, 0xAA);
    CopyMemory(p, pItem, cb);
    ZeroMemory(p + cb, sizeof(WORD));
    return (PITEMID_CHILD)p;
}

/* An item of cb bytes: its size, its type, zeroes, and a last word */
static PITEMID_CHILD ShortItem(WORD cb, BYTE type, WORD last)
{
    BYTE Item[64];

    ZeroMemory(Item, sizeof(Item));
    CopyMemory(Item, &cb, sizeof(cb));
    Item[2] = type;
    if (cb >= 5)
        CopyMemory(Item + cb - sizeof(last), &last, sizeof(last));
    return PlaceList(Item, cb);
}

/* An answer that is not checked */
#define ANY_HR E_PENDING

#define ok_answer(hr, expected, call) \
    ok((expected) == ANY_HR || (hr) == (expected), "cb %u type %02x: " call " returned 0x%08lx\n", cb, type, (hr))

/*
 * No call may raise an exception, which reading behind the list would. Where an answer is given, it is the one
 * that Windows 10 gives for the same item.
 */
static void CheckShortItem(IShellFolder *psf, WORD cb, BYTE type, WORD last,
                           HRESULT hrName, HRESULT hrCompare, HRESULT hrData)
{
    PITEMID_CHILD pidl = ShortItem(cb, type, last);
    PCUITEMID_CHILD apidl[1] = { pidl };
    NTSTATUS Status;

    Status = STATUS_SUCCESS;
    _SEH2_TRY
    {
        STRRET StrRet;
        HRESULT hr = psf->GetDisplayNameOf(pidl, SHGDN_INFOLDER | SHGDN_FORPARSING, &StrRet);
        ok_answer(hr, hrName, "GetDisplayNameOf");
        if (SUCCEEDED(hr) && StrRet.uType == STRRET_WSTR)
            CoTaskMemFree(StrRet.pOleStr);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok(Status == STATUS_SUCCESS, "cb %u type %02x: GetDisplayNameOf raised 0x%08lx\n", cb, type, Status);

    Status = STATUS_SUCCESS;
    _SEH2_TRY
    {
        HRESULT hr = psf->CompareIDs(0, pidl, pidl);
        ok_answer(hr, hrCompare, "CompareIDs");
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok(Status == STATUS_SUCCESS, "cb %u type %02x: CompareIDs raised 0x%08lx\n", cb, type, Status);

    Status = STATUS_SUCCESS;
    _SEH2_TRY
    {
        SFGAOF Attributes = SFGAO_FOLDER | SFGAO_FILESYSTEM | SFGAO_HIDDEN | SFGAO_READONLY;
        psf->GetAttributesOf(1, apidl, &Attributes);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok(Status == STATUS_SUCCESS, "cb %u type %02x: GetAttributesOf raised 0x%08lx\n", cb, type, Status);

    Status = STATUS_SUCCESS;
    _SEH2_TRY
    {
        WIN32_FIND_DATAW Data;
        HRESULT hr = SHGetDataFromIDListW(psf, pidl, SHGDFIL_FINDDATA, &Data, sizeof(Data));
        ok_answer(hr, hrData, "SHGetDataFromIDListW");
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok(Status == STATUS_SUCCESS, "cb %u type %02x: SHGetDataFromIDListW raised 0x%08lx\n", cb, type, Status);
}

/* A whole item is read as before wherever it ends */
static void CheckWholeItem(IShellFolder *psf)
{
    PIDLIST_RELATIVE pidlParsed = NULL;
    PITEMID_CHILD pidl;
    STRRET StrRet;
    WCHAR szName[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HRESULT hr;

    hr = psf->ParseDisplayName(NULL, NULL, const_cast<LPWSTR>(FILE_NAME), NULL, &pidlParsed, NULL);
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return;

    pidl = PlaceList(pidlParsed, pidlParsed->mkid.cb);
    CoTaskMemFree(pidlParsed);

    szName[0] = UNICODE_NULL;
    hr = psf->GetDisplayNameOf(pidl, SHGDN_INFOLDER | SHGDN_FORPARSING, &StrRet);
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
        StrRetToBufW(&StrRet, pidl, szName, _countof(szName));
    ok_wstr(szName, FILE_NAME);

    hr = SHGetDataFromIDListW(psf, pidl, SHGDFIL_FINDDATA, &Data, sizeof(Data));
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
    {
        ok_wstr(Data.cFileName, FILE_NAME);
        ok_long(Data.nFileSizeLow, 3);
    }
}

/* A whole file item that carries its name in Unicode */
static void CheckUnicodeItem(IShellFolder *psf)
{
    static const WCHAR szItemName[] = L"wide.txt";
    BYTE Item[14 + sizeof(szItemName)];
    WORD cb = sizeof(Item);
    DWORD cbFile = 7;
    PITEMID_CHILD pidl;
    STRRET StrRet;
    WCHAR szName[MAX_PATH] = { 0 };
    WIN32_FIND_DATAW Data;
    HRESULT hr;

    /* size, type, a byte, file size, date, time, attributes, name */
    ZeroMemory(Item, sizeof(Item));
    CopyMemory(Item, &cb, sizeof(cb));
    Item[2] = 0x36;
    CopyMemory(Item + 4, &cbFile, sizeof(cbFile));
    CopyMemory(Item + 14, szItemName, sizeof(szItemName));
    pidl = PlaceList(Item, cb);

    hr = psf->GetDisplayNameOf(pidl, SHGDN_INFOLDER | SHGDN_FORPARSING, &StrRet);
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
        StrRetToBufW(&StrRet, pidl, szName, _countof(szName));
    ok_wstr(szName, szItemName);

    hr = SHGetDataFromIDListW(psf, pidl, SHGDFIL_FINDDATA, &Data, sizeof(Data));
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
        ok_long(Data.nFileSizeLow, 7);
}

static HRESULT BindToPath(IShellFolder *psfDesktop, LPWSTR pszPath, IShellFolder **ppsf)
{
    PIDLIST_RELATIVE pidl = NULL;
    HRESULT hr = psfDesktop->ParseDisplayName(NULL, NULL, pszPath, NULL, &pidl, NULL);
    if (SUCCEEDED(hr))
    {
        hr = psfDesktop->BindToObject(pidl, NULL, IID_IShellFolder, reinterpret_cast<void **>(ppsf));
        CoTaskMemFree(pidl);
    }
    return hr;
}

/* Every item that a folder lists itself is still read: it has a name and equals itself */
static UINT CheckListedItems(IShellFolder *psf, const char *pszFolder)
{
    CComPtr<IEnumIDList> pEnum;
    PITEMID_CHILD pidlListed;
    UINT cItems = 0;
    HRESULT hr;

    hr = psf->EnumObjects(NULL, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS | SHCONTF_INCLUDEHIDDEN, &pEnum);
    if (hr != S_OK)
        return 0;

    while (cItems < 200 && pEnum->Next(1, &pidlListed, NULL) == S_OK)
    {
        STRRET StrRet;
        WCHAR szName[MAX_PATH];
        PITEMID_CHILD pidl;

        ++cItems;
        if (pidlListed->mkid.cb > COMMITTED - sizeof(WORD))
        {
            CoTaskMemFree(pidlListed);
            continue;
        }
        pidl = PlaceList(pidlListed, pidlListed->mkid.cb);
        CoTaskMemFree(pidlListed);

        szName[0] = UNICODE_NULL;
        hr = psf->GetDisplayNameOf(pidl, SHGDN_NORMAL, &StrRet);
        ok(hr == S_OK, "%s item %u: GetDisplayNameOf returned 0x%08lx\n", pszFolder, cItems, hr);
        if (SUCCEEDED(hr))
            StrRetToBufW(&StrRet, pidl, szName, _countof(szName));
        ok(szName[0] != UNICODE_NULL, "%s item %u (type %02x) has no name\n", pszFolder, cItems, pidl->mkid.abID[0]);

        hr = psf->CompareIDs(0, pidl, pidl);
        ok(hr == MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0),
           "%s item %u: CompareIDs returned 0x%08lx\n", pszFolder, cItems, hr);
    }
    return cItems;
}

static HRESULT BindToSpecialFolder(IShellFolder *psfDesktop, int csidl, IShellFolder **ppsf)
{
    PIDLIST_ABSOLUTE pidl = NULL;
    HRESULT hr = SHGetSpecialFolderLocation(NULL, csidl, &pidl);
    if (SUCCEEDED(hr))
    {
        hr = psfDesktop->BindToObject(pidl, NULL, IID_IShellFolder, reinterpret_cast<void **>(ppsf));
        CoTaskMemFree(pidl);
    }
    return hr;
}

static void TestDrives(IShellFolder *psfDesktop)
{
    WCHAR szMyComputer[] = L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}";
    WCHAR szRoot[] = L"C:\\";
    CComPtr<IShellFolder> psfDrives, psfRoot;
    PIDLIST_RELATIVE pidlParsed = NULL;
    PITEMID_CHILD pidl;
    STRRET StrRet;
    WCHAR szName[MAX_PATH];
    HRESULT hr;

    /* a registry item of the desktop */
    hr = psfDesktop->ParseDisplayName(NULL, NULL, szMyComputer, NULL, &pidlParsed, NULL);
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
    {
        pidl = PlaceList(pidlParsed, pidlParsed->mkid.cb);
        CoTaskMemFree(pidlParsed);
        szName[0] = UNICODE_NULL;
        hr = psfDesktop->GetDisplayNameOf(pidl, SHGDN_FORPARSING, &StrRet);
        ok_hr(hr, S_OK);
        if (SUCCEEDED(hr))
            StrRetToBufW(&StrRet, pidl, szName, _countof(szName));
        ok_wstr(szName, L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}");
    }

    hr = BindToSpecialFolder(psfDesktop, CSIDL_DRIVES, &psfDrives);
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return;
    ok(CheckListedItems(psfDrives, "My Computer") != 0, "My Computer lists nothing\n");

    pidlParsed = NULL;
    hr = psfDrives->ParseDisplayName(NULL, NULL, szRoot, NULL, &pidlParsed, NULL);
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return;
    pidl = PlaceList(pidlParsed, pidlParsed->mkid.cb);
    CoTaskMemFree(pidlParsed);
    szName[0] = UNICODE_NULL;
    hr = psfDrives->GetDisplayNameOf(pidl, SHGDN_FORPARSING, &StrRet);
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
        StrRetToBufW(&StrRet, pidl, szName, _countof(szName));
    ok_wstr(szName, L"C:\\");
    hr = psfDrives->BindToObject(pidl, NULL, IID_IShellFolder, reinterpret_cast<void **>(&psfRoot));
    ok_hr(hr, S_OK);
}

static void TestPrinters(IShellFolder *psfDesktop)
{
    CComPtr<IShellFolder> psf;
    CComPtr<IEnumIDList> pEnum;
    PITEMID_CHILD pidl;
    HRESULT hr;

    hr = BindToSpecialFolder(psfDesktop, CSIDL_PRINTERS, &psf);
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return;
    if (!CheckListedItems(psf, "Printers"))
    {
        skip("No printer\n");
        return;
    }

    if (psf->EnumObjects(NULL, SHCONTF_NONFOLDERS, &pEnum) == S_OK && pEnum->Next(1, &pidl, NULL) == S_OK)
    {
        CComPtr<IContextMenu> pMenu;
        PCUITEMID_CHILD apidl[1] = { pidl };

        hr = psf->GetUIObjectOf(NULL, 1, apidl, IID_IContextMenu, NULL, reinterpret_cast<void **>(&pMenu));
        ok_hr(hr, S_OK);
        CoTaskMemFree(pidl);
    }
}

/* A file that was deleted into the Recycle Bin is listed with a name, and restored from there */
static void TestRecycleBin(IShellFolder *psfDesktop)
{
    CComPtr<IShellFolder> psf;
    CComPtr<IEnumIDList> pEnum;
    PITEMID_CHILD pidl;
    WCHAR szFile[MAX_PATH + 1] = { 0 };
    SHFILEOPSTRUCTW Op = { 0 };
    BOOL bFound = FALSE;
    HANDLE hFile;
    DWORD cbWritten;
    HRESULT hr;

    GetTempPathW(MAX_PATH, szFile);
    StringCchCatW(szFile, MAX_PATH, L"ShortItemID recycled.txt");
    hFile = CreateFileW(szFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFileW failed %lu\n", GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    ok(WriteFile(hFile, "12345", 5, &cbWritten, NULL), "WriteFile failed %lu\n", GetLastError());
    CloseHandle(hFile);

    Op.wFunc = FO_DELETE;
    Op.pFrom = szFile;
    Op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    SHQUERYRBINFO Before = { sizeof(Before) }, After = { sizeof(After) };
    HRESULT hrBefore = SHQueryRecycleBinW(NULL, &Before);
    ok_long(SHFileOperationW(&Op), 0);
    /* with some settings of the bin the file is deleted for good: nothing to list then */
    if (SUCCEEDED(hrBefore) && SUCCEEDED(SHQueryRecycleBinW(NULL, &After)) &&
        After.i64NumItems <= Before.i64NumItems)
    {
        skip("The Recycle Bin did not keep the file\n");
        return;
    }

    hr = BindToSpecialFolder(psfDesktop, CSIDL_BITBUCKET, &psf);
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr) && psf->EnumObjects(NULL, SHCONTF_NONFOLDERS | SHCONTF_INCLUDEHIDDEN, &pEnum) == S_OK)
    {
        while (!bFound && pEnum->Next(1, &pidl, NULL) == S_OK)
        {
            STRRET StrRet;
            WCHAR szName[MAX_PATH] = { 0 };

            hr = psf->GetDisplayNameOf(pidl, SHGDN_NORMAL, &StrRet);
            ok_hr(hr, S_OK);
            if (SUCCEEDED(hr))
                StrRetToBufW(&StrRet, pidl, szName, _countof(szName));
            ok(szName[0] != UNICODE_NULL, "A recycled item has no name\n");

            if (StrStrIW(szName, L"ShortItemID recycled"))
            {
                CComPtr<IContextMenu> pMenu;
                PCUITEMID_CHILD apidl[1] = { pidl };

                bFound = TRUE;

                /* its name is kept in Unicode, its size is read all the same */
                WIN32_FIND_DATAW DataW;
                WIN32_FIND_DATAA DataA;
                hr = SHGetDataFromIDListW(psf, pidl, SHGDFIL_FINDDATA, &DataW, sizeof(DataW));
                ok_hr(hr, S_OK);
                if (SUCCEEDED(hr))
                    ok_long(DataW.nFileSizeLow, 5);
                hr = SHGetDataFromIDListA(psf, pidl, SHGDFIL_FINDDATA, &DataA, sizeof(DataA));
                ok_hr(hr, S_OK);
                if (SUCCEEDED(hr))
                    ok_long(DataA.nFileSizeLow, 5);

                hr = psf->GetUIObjectOf(NULL, 1, apidl, IID_IContextMenu, NULL, reinterpret_cast<void **>(&pMenu));
                ok_hr(hr, S_OK);
                if (SUCCEEDED(hr))
                {
                    CMINVOKECOMMANDINFO Info = { sizeof(Info) };
                    HMENU hMenu = CreatePopupMenu();

                    Info.fMask = CMIC_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
                    Info.lpVerb = "undelete";
                    Info.nShow = SW_HIDE;
                    pMenu->QueryContextMenu(hMenu, 0, 1, 0x7FFF, CMF_NORMAL);
                    hr = pMenu->InvokeCommand(&Info);
                    ok_hr(hr, S_OK);
                    DestroyMenu(hMenu);
                }
            }
            CoTaskMemFree(pidl);
        }
    }
    ok(bFound, "The deleted file is not listed\n");
    DeleteFileW(szFile);
}

/* A network place item, where the folder makes one for a local directory */
static void TestNetworkPlace(IShellFolder *psfDesktop)
{
    CComPtr<IShellFolder> psf;
    PIDLIST_RELATIVE pidlParsed = NULL;
    PITEMID_CHILD pidl;
    STRRET StrRet;
    WCHAR szDir[MAX_PATH], szName[MAX_PATH] = { 0 };
    HRESULT hr;

    hr = BindToSpecialFolder(psfDesktop, CSIDL_NETWORK, &psf);
    if (FAILED(hr))
    {
        skip("No network folder: 0x%08lx\n", hr);
        return;
    }
    GetWindowsDirectoryW(szDir, _countof(szDir));
    hr = psf->ParseDisplayName(NULL, NULL, szDir, NULL, &pidlParsed, NULL);
    if (FAILED(hr))
    {
        skip("The network folder makes no item for a local directory: 0x%08lx\n", hr);
        return;
    }
    pidl = PlaceList(pidlParsed, pidlParsed->mkid.cb);
    CoTaskMemFree(pidlParsed);
    hr = psf->GetDisplayNameOf(pidl, SHGDN_FORPARSING, &StrRet);
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
        StrRetToBufW(&StrRet, pidl, szName, _countof(szName));
    ok_wstr(szName, szDir);
}

static void TestFileSystemItems(IShellFolder *psfDesktop)
{
    WCHAR szDir[MAX_PATH], szFile[MAX_PATH];
    CComPtr<IShellFolder> psf;
    HANDLE hFile;
    DWORD cb;
    HRESULT hr;

    GetTempPathW(_countof(szDir), szDir);
    StringCchCatW(szDir, _countof(szDir), L"ShortItemID");
    CreateDirectoryW(szDir, NULL);
    StringCchPrintfW(szFile, _countof(szFile), L"%s\\%s", szDir, FILE_NAME);
    hFile = CreateFileW(szFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFileW failed %lu\n", GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
    {
        WriteFile(hFile, "abc", 3, &cb, NULL);
        CloseHandle(hFile);
    }

    hr = BindToPath(psfDesktop, szDir, &psf);
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
    {
        CheckWholeItem(psf);
        CheckUnicodeItem(psf);

        /* a file, a folder and a Unicode named file too short for what they claim to hold */
        CheckShortItem(psf, 3, 0x32, 0, E_INVALIDARG, E_INVALIDARG, E_FAIL);
        CheckShortItem(psf, 5, 0x32, 0x4000, E_INVALIDARG, E_INVALIDARG, E_FAIL);
        CheckShortItem(psf, 5, 0x31, 0x4000, E_INVALIDARG, E_INVALIDARG, E_FAIL);
        CheckShortItem(psf, 5, 0x36, 0x4000, E_INVALIDARG, E_INVALIDARG, E_FAIL);
        CheckShortItem(psf, 14, 0x32, 0x4000, E_INVALIDARG, E_INVALIDARG, E_FAIL);
        /* room for an empty name */
        CheckShortItem(psf, 23, 0x32, 0x4000, S_OK, ANY_HR, S_OK);
    }

    DeleteFileW(szFile);
    RemoveDirectoryW(szDir);
}

static void TestClassIdItems(IShellFolder *psfDesktop)
{
    /* too short to hold the class id */
    CheckShortItem(psfDesktop, 5, 0x1F, 0, E_INVALIDARG, E_INVALIDARG, ANY_HR);
    CheckShortItem(psfDesktop, 19, 0x1F, 0, E_INVALIDARG, E_INVALIDARG, ANY_HR);
}

static void TestControlPanelItems(IShellFolder *psfDesktop)
{
    CComPtr<IShellFolder> psf;
    PIDLIST_ABSOLUTE pidl = NULL;
    HRESULT hr;

    hr = SHGetSpecialFolderLocation(NULL, CSIDL_CONTROLS, &pidl);
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return;
    hr = psfDesktop->BindToObject(pidl, NULL, IID_IShellFolder, reinterpret_cast<void **>(&psf));
    ok_hr(hr, S_OK);
    CoTaskMemFree(pidl);
    if (FAILED(hr))
        return;

    /* an applet item too short to hold the offsets of its strings, and a registry item too short for its class id */
    CheckShortItem(psf, 5, 0x00, 0, E_INVALIDARG, ANY_HR, ANY_HR);
    CheckShortItem(psf, 5, 0x71, 0, E_INVALIDARG, ANY_HR, ANY_HR);

    ok(CheckListedItems(psf, "Control Panel") != 0, "The Control Panel lists nothing\n");
}

START_TEST(ShortItemID)
{
    CComPtr<IShellFolder> psfDesktop;
    HRESULT hr;

    s_Page = (BYTE *)VirtualAlloc(NULL, RESERVED, MEM_RESERVE, PAGE_NOACCESS);
    ok(s_Page != NULL, "VirtualAlloc failed %lu\n", GetLastError());
    if (!s_Page || !VirtualAlloc(s_Page, COMMITTED, MEM_COMMIT, PAGE_READWRITE))
        return;

    hr = CoInitialize(NULL);
    ok(SUCCEEDED(hr), "CoInitialize failed 0x%08lx\n", hr);

    hr = SHGetDesktopFolder(&psfDesktop);
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
    {
        TestFileSystemItems(psfDesktop);
        TestClassIdItems(psfDesktop);
        TestControlPanelItems(psfDesktop);
        ok(CheckListedItems(psfDesktop, "Desktop") != 0, "The desktop lists nothing\n");
        TestDrives(psfDesktop);
        TestPrinters(psfDesktop);
        TestRecycleBin(psfDesktop);
        TestNetworkPlace(psfDesktop);
        psfDesktop.Release();
    }

    CoUninitialize();
    VirtualFree(s_Page, 0, MEM_RELEASE);
}
