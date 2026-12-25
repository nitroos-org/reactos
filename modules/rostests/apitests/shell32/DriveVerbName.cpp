/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A verb name that a drive in My Computer does not have
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "shelltest.h"

static HRESULT InvokeVerbName(HWND hWnd, PCWSTR pszRoot, PCSTR pszVerb)
{
    CComPtr<IShellFolder> psfDesktop, psfDrives;
    CComPtr<IContextMenu> pcm;
    PIDLIST_ABSOLUTE pidlDrives = NULL;
    PITEMID_CHILD pidlDrive = NULL;
    HMENU hMenu;
    HRESULT hr;

    hr = SHGetDesktopFolder(&psfDesktop);
    if (SUCCEEDED(hr))
        hr = SHGetSpecialFolderLocation(NULL, CSIDL_DRIVES, &pidlDrives);
    if (SUCCEEDED(hr))
        hr = psfDesktop->BindToObject(pidlDrives, NULL, IID_IShellFolder, (void **)&psfDrives);
    if (SUCCEEDED(hr))
        hr = psfDrives->ParseDisplayName(NULL, NULL, (PWSTR)pszRoot, NULL, &pidlDrive, NULL);
    if (SUCCEEDED(hr))
        hr = psfDrives->GetUIObjectOf(hWnd, 1, (PCUITEMID_CHILD_ARRAY)&pidlDrive, IID_IContextMenu, NULL, (void **)&pcm);
    if (SUCCEEDED(hr))
    {
        hMenu = CreatePopupMenu();
        hr = pcm->QueryContextMenu(hMenu, 0, 1, 0x7fff, CMF_NORMAL);
        if (SUCCEEDED(hr))
        {
            CMINVOKECOMMANDINFO ici = { sizeof(ici), 0, hWnd, pszVerb, NULL, NULL, SW_SHOWNORMAL };

            hr = pcm->InvokeCommand(&ici);
        }
        DestroyMenu(hMenu);
    }
    if (pidlDrive)
        ILFree(pidlDrive);
    if (pidlDrives)
        ILFree(pidlDrives);
    return hr;
}

START_TEST(DriveVerbName)
{
    WCHAR szRoot[MAX_PATH];
    HRESULT hr;

    CoInitialize(NULL);
    GetSystemDirectoryW(szRoot, _countof(szRoot));
    szRoot[3] = UNICODE_NULL; // the system drive, "C:\"

    /* Names the drive has no verb for are refused */
    hr = InvokeVerbName(NULL, szRoot, "nosuchverbname");
    ok(FAILED(hr), "a verb name that does not exist returned %08lx\n", hr);
    hr = InvokeVerbName(NULL, szRoot, "hello");
    ok(FAILED(hr), "a verb name that does not exist returned %08lx\n", hr);
    hr = InvokeVerbName(NULL, szRoot, "");
    ok(FAILED(hr), "an empty verb name returned %08lx\n", hr);
    CoUninitialize();
}
