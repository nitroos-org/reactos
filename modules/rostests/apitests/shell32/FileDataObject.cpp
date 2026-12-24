/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the data object the file system folder returns for one file
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "shelltest.h"
#include <shellutils.h>
#include <shlwapi.h>
#include <strsafe.h>

/* The expected values are those of Windows 10, unless noted */

static const char s_Contents[] = "contents of one";
#define CONTENTS_SIZE (sizeof(s_Contents) - 1)

static BOOL WriteContents(PCWSTR pszPath, const char *pszContents, DWORD cbContents)
{
    HANDLE hFile = CreateFileW(pszPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    DWORD cbWritten = 0;
    BOOL bRet = WriteFile(hFile, pszContents, cbContents, &cbWritten, NULL);
    CloseHandle(hFile);
    return bRet && cbWritten == cbContents;
}

static HRESULT GetFormat(IDataObject *pDataObj, PCWSTR pszFormat, DWORD tymed, STGMEDIUM *pMedium)
{
    FORMATETC etc = { (CLIPFORMAT)RegisterClipboardFormatW(pszFormat), NULL, DVASPECT_CONTENT, -1, tymed };
    ZeroMemory(pMedium, sizeof(*pMedium));
    return pDataObj->GetData(&etc, pMedium);
}

static void TestFormats(IDataObject *pDataObj)
{
    const struct { CLIPFORMAT cf; DWORD tymed; } Expected[] =
    {
        { (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_SHELLIDLIST), TYMED_HGLOBAL },
        { CF_HDROP, TYMED_HGLOBAL },
        { (CLIPFORMAT)RegisterClipboardFormatW(L"FileName"), TYMED_HGLOBAL },
        { (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_FILECONTENTS), TYMED_ISTREAM },
        { (CLIPFORMAT)RegisterClipboardFormatW(L"FileNameW"), TYMED_HGLOBAL },
        { (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW), TYMED_HGLOBAL },
    };
    CComPtr<IEnumFORMATETC> pEnum;
    HRESULT hr = pDataObj->EnumFormatEtc(DATADIR_GET, &pEnum);
    ok_hex(hr, S_OK);
    if (FAILED(hr))
        return;

    FORMATETC etc;
    UINT i = 0;
    while (pEnum->Next(1, &etc, NULL) == S_OK)
    {
        if (i < _countof(Expected))
        {
            ok(etc.cfFormat == Expected[i].cf, "[%u] cfFormat 0x%x, expected 0x%x\n", i, etc.cfFormat, Expected[i].cf);
            ok(etc.tymed == Expected[i].tymed, "[%u] tymed %lu, expected %lu\n", i, etc.tymed, Expected[i].tymed);
            ok(etc.dwAspect == DVASPECT_CONTENT, "[%u] dwAspect %lu\n", i, etc.dwAspect);
        }
        ++i;
    }
    ok_int(i, _countof(Expected));
}

static void TestContents(IDataObject *pDataObj)
{
    FORMATETC etc = { (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_FILECONTENTS), NULL, DVASPECT_CONTENT, -1,
                      TYMED_ISTREAM | TYMED_ISTORAGE };
    STGMEDIUM medium = { 0 };
    ok_hex(pDataObj->QueryGetData(&etc), S_OK);
    HRESULT hr = pDataObj->GetData(&etc, &medium);
    ok_hex(hr, DV_E_LINDEX);
    if (SUCCEEDED(hr))
        ReleaseStgMedium(&medium);

    etc.lindex = 1;
    hr = pDataObj->GetData(&etc, &medium);
    ok_hex(hr, DV_E_LINDEX);
    if (SUCCEEDED(hr))
        ReleaseStgMedium(&medium);

    etc.lindex = 0;
    /* Our own contract: Windows was measured for GetData with lindex 0, not for QueryGetData */
    ok_hex(pDataObj->QueryGetData(&etc), S_OK);
    hr = pDataObj->GetData(&etc, &medium);
    ok_hex(hr, S_OK);
    if (FAILED(hr))
        return;

    ok_int(medium.tymed, TYMED_ISTREAM);
    if (medium.tymed == TYMED_ISTREAM)
    {
        /* Our own contract too: Stat was not measured on Windows, only what Read returns */
        STATSTG stat;
        hr = medium.pstm->Stat(&stat, STATFLAG_NONAME);
        ok_hex(hr, S_OK);
        if (SUCCEEDED(hr))
            ok_int(stat.cbSize.LowPart, CONTENTS_SIZE);

        char szRead[64] = { 0 };
        ULONG cbRead = 0;
        hr = medium.pstm->Read(szRead, sizeof(szRead) - 1, &cbRead);
        ok(SUCCEEDED(hr), "Read returned 0x%lx\n", hr);
        ok_int(cbRead, CONTENTS_SIZE);
        ok_str(szRead, s_Contents);
    }
    ReleaseStgMedium(&medium);
}

/* The object may be held by another process: its stream must not follow the path to another file.
 * Not measured on Windows: failing and giving the selected file are both accepted. */
static void TestReplaced(IDataObject *pDataObj, PCWSTR pszPath)
{
    static const char s_Other[] = "something else";
    WCHAR szMoved[MAX_PATH];
    StringCchPrintfW(szMoved, _countof(szMoved), L"%s.moved", pszPath);

    BOOL bMoved = MoveFileExW(pszPath, szMoved, MOVEFILE_REPLACE_EXISTING);
    ok(bMoved, "MoveFileExW failed: %lu\n", GetLastError());
    if (!bMoved)
        return;
    ok(WriteContents(pszPath, s_Other, sizeof(s_Other) - 1), "Writing the other file failed\n");

    FORMATETC etc = { (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_FILECONTENTS), NULL, DVASPECT_CONTENT, 0,
                      TYMED_ISTREAM };
    STGMEDIUM medium = { 0 };
    HRESULT hr = pDataObj->GetData(&etc, &medium);
    if (SUCCEEDED(hr) && medium.tymed == TYMED_ISTREAM)
    {
        char szRead[64] = { 0 };
        ULONG cbRead = 0;
        medium.pstm->Read(szRead, sizeof(szRead) - 1, &cbRead);
        ok_str(szRead, s_Contents);
    }
    else
    {
        ok(FAILED(hr), "GetData returned 0x%lx, tymed %lu\n", hr, medium.tymed);
    }
    if (SUCCEEDED(hr))
        ReleaseStgMedium(&medium);

    DeleteFileW(szMoved);
}

static void TestDescriptor(IDataObject *pDataObj)
{
    STGMEDIUM medium;
    HRESULT hr = GetFormat(pDataObj, CFSTR_FILEDESCRIPTORW, TYMED_HGLOBAL, &medium);
    ok_hex(hr, S_OK);
    if (FAILED(hr))
        return;

    ok_int(medium.tymed, TYMED_HGLOBAL);
    ok_size_t(GlobalSize(medium.hGlobal), 596);
    FILEGROUPDESCRIPTORW *pGroup = (FILEGROUPDESCRIPTORW*)GlobalLock(medium.hGlobal);
    if (pGroup && GlobalSize(medium.hGlobal) >= sizeof(*pGroup))
    {
        const FILEDESCRIPTORW &fd = pGroup->fgd[0];
        ok_int(pGroup->cItems, 1);
        ok_hex(fd.dwFlags, 0x8000006C);
        ok_hex(fd.dwFileAttributes, FILE_ATTRIBUTE_ARCHIVE);
        ok(fd.ftCreationTime.dwHighDateTime != 0, "No creation time\n");
        ok_hex(fd.ftLastAccessTime.dwLowDateTime, 0);
        ok_hex(fd.ftLastAccessTime.dwHighDateTime, 0);
    }
    else
    {
        ok(FALSE, "No descriptor\n");
    }
    GlobalUnlock(medium.hGlobal);
    ReleaseStgMedium(&medium);
}

static void TestNames(IDataObject *pDataObj, PCWSTR pszPath)
{
    STGMEDIUM medium;
    char szShort[MAX_PATH], szLong[MAX_PATH];

    WideCharToMultiByte(CP_ACP, 0, pszPath, -1, szLong, _countof(szLong), NULL, NULL);
    ok(GetShortPathNameA(szLong, szShort, _countof(szShort)) != 0, "GetShortPathNameA failed\n");

    HRESULT hr = GetFormat(pDataObj, L"FileName", TYMED_HGLOBAL, &medium);
    ok_hex(hr, S_OK);
    if (SUCCEEDED(hr))
    {
        PCSTR psz = (PCSTR)GlobalLock(medium.hGlobal);
        ok(psz && !_stricmp(psz, szShort), "FileName '%s', expected '%s'\n", psz, szShort);
        GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
    }

    hr = GetFormat(pDataObj, L"FileNameW", TYMED_HGLOBAL, &medium);
    ok_hex(hr, S_OK);
    if (SUCCEEDED(hr))
    {
        PCWSTR psz = (PCWSTR)GlobalLock(medium.hGlobal);
        ok(psz && !_wcsicmp(psz, pszPath), "FileNameW '%S', expected '%S'\n", psz, pszPath);
        GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
    }
}

START_TEST(FileDataObject)
{
    WCHAR szPath[MAX_PATH];

    HRESULT hr = OleInitialize(NULL);
    ok(SUCCEEDED(hr), "OleInitialize returned 0x%lx\n", hr);

    GetTempPathW(_countof(szPath), szPath);
    GetLongPathNameW(szPath, szPath, _countof(szPath));
    PathAppendW(szPath, L"dropobj long name.png");

    ok(WriteContents(szPath, s_Contents, CONTENTS_SIZE), "Writing the file failed: %lu\n", GetLastError());

    {
        CComHeapPtr<ITEMIDLIST_ABSOLUTE> pidl;
        CComPtr<IShellFolder> pFolder;
        CComPtr<IDataObject> pDataObj;
        PCUITEMID_CHILD child = NULL;

        hr = SHParseDisplayName(szPath, NULL, &pidl, 0, NULL);
        if (SUCCEEDED(hr))
            hr = SHBindToParent(pidl, IID_PPV_ARG(IShellFolder, &pFolder), &child);
        if (SUCCEEDED(hr))
            hr = pFolder->GetUIObjectOf(NULL, 1, &child, IID_IDataObject, NULL, (PVOID*)&pDataObj);
        ok_hex(hr, S_OK);
        if (SUCCEEDED(hr))
        {
            TestFormats(pDataObj);
            TestContents(pDataObj);
            TestDescriptor(pDataObj);
            TestNames(pDataObj, szPath);
            TestReplaced(pDataObj, szPath); /* Replaces the file, so it comes last */
        }
    }

    DeleteFileW(szPath);
    OleUninitialize();
}
