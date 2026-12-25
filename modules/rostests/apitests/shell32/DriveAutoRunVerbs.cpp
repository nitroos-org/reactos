/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The shell\verb entries of a disc's autorun.inf in the context menu of its drive in My Computer
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The image is made here (ISO 9660 with an autorun.inf) and mounted through virtdisk.dll, which a system without it skips.
 * This implementation starts nothing from an autorun.inf by itself: the program of an entry runs when the entry is invoked.
 * The commands of an autorun.inf are in the menu of a drive only for a disc that came into the drive while the system ran
 * (the desktop says so in a volatile registry value); the row sets that value itself.
 */

#include "shelltest.h"
#include <strsafe.h>
#include <winioctl.h>
#include <initguid.h>
#include <virtdisk.h>

#define SECTOR 2048
#define LBA_PT_L 18
#define LBA_PT_M 19
#define LBA_ROOT 20
#define LBA_FILE 21

static WCHAR s_szOutDir[MAX_PATH];
/* The day in the dates of the image: two images that are mounted one after the other have different file times */
static BYTE s_bDay = 1;

static void Put733(BYTE *p, DWORD v)
{
    p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16); p[3] = (BYTE)(v >> 24);
    p[4] = (BYTE)(v >> 24); p[5] = (BYTE)(v >> 16); p[6] = (BYTE)(v >> 8); p[7] = (BYTE)v;
}

static void Put723(BYTE *p, WORD v)
{
    p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 8); p[3] = (BYTE)v;
}

static DWORD PutRecord(BYTE *p, DWORD Lba, DWORD Size, BYTE Flags, const char *Name, DWORD NameLen)
{
    DWORD Len = 33 + NameLen;

    if (Len & 1)
        Len++;
    memset(p, 0, Len);
    p[0] = (BYTE)Len;
    Put733(p + 2, Lba);
    Put733(p + 10, Size);
    p[18] = 126; p[19] = 1; p[20] = s_bDay;
    p[25] = Flags;
    Put723(p + 28, 1);
    p[32] = (BYTE)NameLen;
    memcpy(p + 33, Name, NameLen);
    return Len;
}

/* A valid image with two files in the root: README.TXT and, with pszAutoRun, AUTORUN.INF (both under one sector) */
static BYTE *BuildIso(PCSTR pszAutoRun, DWORD *pSize)
{
    DWORD Sectors = LBA_FILE + 2 + 2;
    BYTE *Iso = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Sectors * SECTOR);
    BYTE *Pvd, *Dir, *Pt;
    DWORD i, Off;

    if (Iso == NULL)
        return NULL;
    Pvd = Iso + 16 * SECTOR;
    Pvd[0] = 1; memcpy(Pvd + 1, "CD001", 5); Pvd[6] = 1;
    memset(Pvd + 8, ' ', 64);
    memcpy(Pvd + 40, "NITROTEST", 9);
    Put733(Pvd + 80, Sectors);
    Put723(Pvd + 120, 1);
    Put723(Pvd + 124, 1);
    Put723(Pvd + 128, SECTOR);
    Put733(Pvd + 132, 10);
    *(DWORD *)(Pvd + 140) = LBA_PT_L;
    Pvd[148] = 0; Pvd[149] = 0; Pvd[150] = 0; Pvd[151] = LBA_PT_M;
    PutRecord(Pvd + 156, LBA_ROOT, SECTOR, 2, "\0", 1);
    Pvd[156] = 34;
    memset(Pvd + 190, ' ', 813 - 190);
    for (i = 0; i < 4; i++)
        memset(Pvd + 813 + i * 17, '0', 16);
    memcpy(Pvd + 813, "2026010100000000", 16);
    memcpy(Pvd + 830, "2026010100000000", 16);
    Pvd[881] = 1;
    Iso[17 * SECTOR] = 255; memcpy(Iso + 17 * SECTOR + 1, "CD001", 5); Iso[17 * SECTOR + 6] = 1;

    Pt = Iso + LBA_PT_L * SECTOR;
    Pt[0] = 1; *(DWORD *)(Pt + 2) = LBA_ROOT; Pt[6] = 1; Pt[7] = 0;
    Pt = Iso + LBA_PT_M * SECTOR;
    Pt[0] = 1; Pt[2] = 0; Pt[3] = 0; Pt[4] = 0; Pt[5] = LBA_ROOT; Pt[6] = 0; Pt[7] = 1;

    Dir = Iso + LBA_ROOT * SECTOR;
    Off = PutRecord(Dir, LBA_ROOT, SECTOR, 2, "\0", 1);
    Off += PutRecord(Dir + Off, LBA_ROOT, SECTOR, 2, "\1", 1);
    if (pszAutoRun)
    {
        DWORD Len = (DWORD)strlen(pszAutoRun);

        Off += PutRecord(Dir + Off, LBA_FILE + 1, Len, 0, "AUTORUN.INF;1", 13);
        memcpy(Iso + (LBA_FILE + 1) * SECTOR, pszAutoRun, Len);
    }
    PutRecord(Dir + Off, LBA_FILE, 5, 0, "README.TXT;1", 12);
    memcpy(Iso + LBA_FILE * SECTOR, "cell\n", 5);
    *pSize = Sectors * SECTOR;
    return Iso;
}

typedef DWORD (WINAPI *PFN_OPEN)(PVIRTUAL_STORAGE_TYPE, PCWSTR, VIRTUAL_DISK_ACCESS_MASK, OPEN_VIRTUAL_DISK_FLAG,
                                 POPEN_VIRTUAL_DISK_PARAMETERS, PHANDLE);
typedef DWORD (WINAPI *PFN_ATTACH)(HANDLE, PSECURITY_DESCRIPTOR, ATTACH_VIRTUAL_DISK_FLAG, ULONG,
                                   PATTACH_VIRTUAL_DISK_PARAMETERS, LPOVERLAPPED);
typedef DWORD (WINAPI *PFN_DETACH)(HANDLE, DETACH_VIRTUAL_DISK_FLAG, ULONG);
typedef DWORD (WINAPI *PFN_PATH)(HANDLE, PULONG, PWSTR);

static PFN_OPEN s_pOpen;
static PFN_ATTACH s_pAttach;
static PFN_DETACH s_pDetach;
static PFN_PATH s_pPath;

static BOOL WriteImage(const BYTE *Data, DWORD Size, WCHAR *Path)
{
    WCHAR Dir[MAX_PATH];
    HANDLE File;
    DWORD Written;

    GetTempPathW(MAX_PATH, Dir);
    if (!GetTempFileNameW(Dir, L"adr", 0, Path))
        return FALSE;
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    if (!WriteFile(File, Data, Size, &Written, NULL) || Written != Size || !FlushFileBuffers(File))
    {
        CloseHandle(File);
        return FALSE;
    }
    CloseHandle(File);
    return TRUE;
}

/* The image is attached with its owner: the handle stays open until the test detaches it */
static BOOL Mount(PCWSTR Path, HANDLE *pDisk, WCHAR *pLetter)
{
    VIRTUAL_STORAGE_TYPE Type;
    WCHAR Dev[16];
    ULONG Size = sizeof(Dev);
    DWORD Error;

    Type.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_ISO;
    Type.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT;
    *pDisk = NULL;
    *pLetter = 0;
    Error = s_pOpen(&Type, Path, (VIRTUAL_DISK_ACCESS_MASK)(VIRTUAL_DISK_ACCESS_ATTACH_RO | VIRTUAL_DISK_ACCESS_GET_INFO |
                                               VIRTUAL_DISK_ACCESS_DETACH),
                    OPEN_VIRTUAL_DISK_FLAG_NONE, NULL, pDisk);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
        return FALSE;
    Error = s_pAttach(*pDisk, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY, 0, NULL, NULL);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS || s_pPath(*pDisk, &Size, Dev) != ERROR_SUCCESS)
        return FALSE;
    *pLetter = Dev[4];
    return TRUE;
}

static HRESULT GetDriveMenu(HWND hWnd, WCHAR Letter, IContextMenu **ppcm)
{
    CComPtr<IShellFolder> psfDesktop, psfDrives;
    PIDLIST_ABSOLUTE pidlDrives = NULL;
    PITEMID_CHILD pidlDrive = NULL;
    WCHAR szRoot[4] = { Letter, L':', L'\\', 0 };
    HRESULT hr;

    hr = SHGetDesktopFolder(&psfDesktop);
    if (SUCCEEDED(hr))
        hr = SHGetSpecialFolderLocation(NULL, CSIDL_DRIVES, &pidlDrives);
    if (SUCCEEDED(hr))
        hr = psfDesktop->BindToObject(pidlDrives, NULL, IID_IShellFolder, (void **)&psfDrives);
    if (SUCCEEDED(hr))
        hr = psfDrives->ParseDisplayName(NULL, NULL, szRoot, NULL, &pidlDrive, NULL);
    if (SUCCEEDED(hr))
        hr = psfDrives->GetUIObjectOf(hWnd, 1, (PCUITEMID_CHILD_ARRAY)&pidlDrive, IID_IContextMenu, NULL, (void **)ppcm);
    if (pidlDrive)
        ILFree(pidlDrive);
    if (pidlDrives)
        ILFree(pidlDrives);
    return hr;
}

/* The position of the menu item with this text, or -1 */
static int FindItem(HMENU hMenu, PCWSTR pszText, UINT *pId)
{
    int i, n = GetMenuItemCount(hMenu);

    for (i = 0; i < n; i++)
    {
        WCHAR szText[128] = L"";
        MENUITEMINFOW mii = { sizeof(mii), MIIM_ID | MIIM_STRING | MIIM_FTYPE };

        mii.dwTypeData = szText;
        mii.cch = _countof(szText);
        if (GetMenuItemInfoW(hMenu, i, TRUE, &mii) && !(mii.fType & MFT_SEPARATOR) && !wcscmp(szText, pszText))
        {
            if (pId)
                *pId = mii.wID;
            return i;
        }
    }
    return -1;
}

static BOOL WaitForFile(PCWSTR pszName)
{
    WCHAR szPath[MAX_PATH];
    DWORD Tries;

    StringCchPrintfW(szPath, _countof(szPath), L"%s%s", s_szOutDir, pszName);
    for (Tries = 0; Tries < 100; Tries++)
    {
        if (GetFileAttributesW(szPath) != INVALID_FILE_ATTRIBUTES)
            return TRUE;
        Sleep(100);
    }
    return FALSE;
}

static BOOL FileExists(PCWSTR pszName)
{
    WCHAR szPath[MAX_PATH];

    StringCchPrintfW(szPath, _countof(szPath), L"%s%s", s_szOutDir, pszName);
    return GetFileAttributesW(szPath) != INVALID_FILE_ATTRIBUTES;
}

static void DeleteOut(PCWSTR pszName)
{
    WCHAR szPath[MAX_PATH];

    StringCchPrintfW(szPath, _countof(szPath), L"%s%s", s_szOutDir, pszName);
    DeleteFileW(szPath);
}

/* What the desktop does when it sees the medium of a CD drive arrive (bSet) or go */
static void SetArrival(WCHAR Letter, BOOL bSet, PCWSTR pszRoot)
{
    WCHAR szValue[2] = { Letter, 0 };
    DWORD dwSerial = 0;
    HKEY hKey;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\AutoRunArrival", 0, NULL,
                        REG_OPTION_VOLATILE, KEY_SET_VALUE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return;
    if (bSet)
    {
        GetVolumeInformationW(pszRoot, NULL, 0, &dwSerial, NULL, NULL, NULL, 0);
        RegSetValueExW(hKey, szValue, 0, REG_DWORD, (const BYTE *)&dwSerial, sizeof(dwSerial));
    }
    else
    {
        RegDeleteValueW(hKey, szValue);
    }
    RegCloseKey(hKey);
}

/* What the autorun.inf of the image has: open= with action=, shell=second, or open= alone (then the entry has the text of the system) */
#define AR_OPEN_ACTION 1
#define AR_SHELL 2
#define AR_OPEN_ONLY 4

static void RunWithAutoRun(UINT Mode)
{
    const BOOL bShellDefault = (Mode & AR_SHELL) != 0;
    const BOOL bOpen = (Mode & (AR_OPEN_ACTION | AR_OPEN_ONLY)) != 0;
    PCWSTR pszRunText = (Mode & AR_OPEN_ONLY) ? L"Install or run program from your media" : L"Run the row program";
    /* The places in the menu: the shell= entry first, then the open= entry, then the others in the order of the file */
    const int iExpRun = bOpen ? (bShellDefault ? 1 : 0) : -1;
    const int iExpSecond = bShellDefault ? 0 : (bOpen ? 2 : 1);
    const int iExpHello = bShellDefault ? (bOpen ? 2 : 1) : (bOpen ? 1 : 0);
    CHAR szIni[1500];
    WCHAR szPath[MAX_PATH], szRoot[4], szLabel[64];
    CHAR szDir[MAX_PATH], szOpenLines[MAX_PATH + 100];
    BYTE *Iso;
    DWORD Size;
    HANDLE hDisk;
    WCHAR Letter;
    CComPtr<IContextMenu> pcm;
    HMENU hMenu;
    HWND hWnd;
    UINT idRun = 0, idHello = 0, idSecond = 0, idDefault = 0;
    int iRun, iHello, iSecond;
    HRESULT hr;
    SHFILEINFOW sfi;

    GetTempPathW(_countof(s_szOutDir), s_szOutDir);
    WideCharToMultiByte(CP_ACP, 0, s_szOutDir, -1, szDir, sizeof(szDir), NULL, NULL);
    /* Programs run by the entries write a file in the temporary folder */
    StringCchPrintfA(szOpenLines, sizeof(szOpenLines), "open=cmd.exe /c echo x>\"%sadr-open.txt\"\r\n%s", szDir,
                     (Mode & AR_OPEN_ONLY) ? "" : "action=Run the row program\r\n");
    StringCchPrintfA(szIni, sizeof(szIni),
                     "[autorun]\r\n"
                     "%s%s"
                     "label=Row Label\r\n"
                     "icon=row.ico\r\n"
                     "shell\\hello=Say &Hello\r\n"
                     "shell\\hello\\command=cmd.exe /c echo x>\"%sadr-hello.txt\"\r\n"
                     "shell\\second=&Second entry\r\n"
                     "shell\\second\\command=cmd.exe /c echo x>\"%sadr-second.txt\"\r\n"
                     "shell\\nocommand=Has no command\r\n",
                     bShellDefault ? "shell=second\r\n" : "", bOpen ? szOpenLines : "", szDir, szDir);
    DeleteOut(L"adr-open.txt");
    DeleteOut(L"adr-hello.txt");
    DeleteOut(L"adr-second.txt");

    s_bDay = (BYTE)Mode;
    Iso = BuildIso(szIni, &Size);
    if (Iso == NULL || !WriteImage(Iso, Size, szPath))
    {
        skip("cannot write the image\n");
        return;
    }
    hWnd = CreateWindowW(L"STATIC", L"adr", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!Mount(szPath, &hDisk, &Letter) || Letter == 0)
    {
        skip("cannot mount the image\n");
        goto Cleanup;
    }
    szRoot[0] = Letter; szRoot[1] = L':'; szRoot[2] = L'\\'; szRoot[3] = 0;

    /* The label of the disc comes from the autorun.inf */
    ZeroMemory(&sfi, sizeof(sfi));
    SHGetFileInfoW(szRoot, 0, &sfi, sizeof(sfi), SHGFI_DISPLAYNAME);
    StringCchPrintfW(szLabel, _countof(szLabel), L"Row Label (%c:)", Letter);
    ok(!wcscmp(sfi.szDisplayName, szLabel), "display name is '%ls'\n", sfi.szDisplayName);

    /* A disc image that was mounted: label and icon, but none of its commands in the menu */
    hr = GetDriveMenu(hWnd, Letter, &pcm);
    ok_hex(hr, S_OK);
    if (FAILED(hr))
        goto Detach;
    hMenu = CreatePopupMenu();
    hr = pcm->QueryContextMenu(hMenu, 0, 1, 0x7fff, CMF_NORMAL);
    ok(SUCCEEDED(hr), "QueryContextMenu returned %08lx\n", hr);
    ok(FindItem(hMenu, L"Say &Hello", NULL) < 0, "an autorun verb of a mounted image\n");
    ok(FindItem(hMenu, pszRunText, NULL) < 0, "the AutoRun entry of a mounted image\n");
    DestroyMenu(hMenu);
    pcm.Release();

    /* The disc came into the drive while the system ran: the desktop saw it and said so */
    SetArrival(Letter, TRUE, szRoot);
    hr = GetDriveMenu(hWnd, Letter, &pcm);
    ok_hex(hr, S_OK);
    if (FAILED(hr))
        goto Detach;
    hMenu = CreatePopupMenu();
    hr = pcm->QueryContextMenu(hMenu, 0, 1, 0x7fff, CMF_NORMAL);
    ok(SUCCEEDED(hr), "QueryContextMenu returned %08lx\n", hr);
    iRun = FindItem(hMenu, pszRunText, &idRun);
    iHello = FindItem(hMenu, L"Say &Hello", &idHello);
    iSecond = FindItem(hMenu, L"&Second entry", &idSecond);
    /* shell= names the default entry and puts it first; the open= entry follows, then the other entries as in the file */
    ok_int(iRun, iExpRun);
    ok_int(iSecond, iExpSecond);
    ok_int(iHello, iExpHello);
    ok((int)(idHello - idSecond) == iExpHello - iExpSecond, "ids %u, %u\n", idSecond, idHello);
    if (bOpen)
        ok((int)(idRun - idSecond) == iExpRun - iExpSecond, "ids %u, %u\n", idSecond, idRun);
    idDefault = bShellDefault ? idSecond : idRun;
    ok(FindItem(hMenu, L"Has no command", NULL) < 0, "a verb without a command is in the menu\n");
    ok(GetMenuDefaultItem(hMenu, FALSE, 0) == idDefault, "default item is %u, expected %u\n",
       GetMenuDefaultItem(hMenu, FALSE, 0), idDefault);

    /* Nothing was started by the mount, the arrival or by the menu being built */
    ok(!FileExists(L"adr-open.txt"), "the open= program ran\n");
    ok(!FileExists(L"adr-hello.txt"), "a verb ran before it was invoked\n");
    ok(!FileExists(L"adr-second.txt"), "a verb ran before it was invoked\n");

    if (iHello >= 0 && iSecond >= 0)
    {
        /* By the number of the menu item, and by the name of the verb */
        CMINVOKECOMMANDINFO ici = { sizeof(ici), 0, hWnd, MAKEINTRESOURCEA(idHello - 1), NULL, NULL, SW_SHOWNORMAL };

        hr = pcm->InvokeCommand(&ici);
        ok_hex(hr, S_OK);
        ok(WaitForFile(L"adr-hello.txt"), "the program of the verb hello did not run\n");
        ok(!FileExists(L"adr-second.txt"), "the program of the verb second ran\n");
        ok(!FileExists(L"adr-open.txt"), "the open= program ran for another entry\n");

        if (!bShellDefault)
        {
            ici.lpVerb = "second";
            hr = pcm->InvokeCommand(&ici);
            ok_hex(hr, S_OK);
            ok(WaitForFile(L"adr-second.txt"), "the program of the verb second did not run\n");
            ok(!FileExists(L"adr-open.txt"), "the open= program ran for another entry\n");
        }

        /* The default item, which a double-click on the drive invokes */
        ici.lpVerb = MAKEINTRESOURCEA(GetMenuDefaultItem(hMenu, FALSE, 0) - 1);
        hr = pcm->InvokeCommand(&ici);
        ok_hex(hr, S_OK);
        ok(WaitForFile(bShellDefault ? L"adr-second.txt" : L"adr-open.txt"), "the program of the default item did not run\n");
    }
    DestroyMenu(hMenu);
    pcm.Release();

    /* A disc that is not the one that arrived has none of it */
    SetArrival(Letter, FALSE, szRoot);
    hr = GetDriveMenu(hWnd, Letter, &pcm);
    if (SUCCEEDED(hr))
    {
        hMenu = CreatePopupMenu();
        pcm->QueryContextMenu(hMenu, 0, 1, 0x7fff, CMF_NORMAL);
        ok(FindItem(hMenu, L"Say &Hello", NULL) < 0, "an autorun verb after the medium went\n");
        DestroyMenu(hMenu);
    }
    pcm.Release();

Detach:
    SetArrival(Letter, FALSE, szRoot);
    {
        DWORD Error = s_pDetach(hDisk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);

        ok_dec(Error, ERROR_SUCCESS);
        CloseHandle(hDisk);
    }
Cleanup:
    if (hWnd)
        DestroyWindow(hWnd);
    DeleteFileW(szPath);
    HeapFree(GetProcessHeap(), 0, Iso);
    DeleteOut(L"adr-open.txt");
    DeleteOut(L"adr-hello.txt");
    DeleteOut(L"adr-second.txt");
}

/* The menu of a drive with the items of its autorun.inf (the caller destroys the menu and releases pcm) */
static HMENU QueryDriveMenu(HWND hWnd, WCHAR Letter, IContextMenu **ppcm)
{
    HMENU hMenu;
    HRESULT hr = GetDriveMenu(hWnd, Letter, ppcm);

    ok_hex(hr, S_OK);
    if (FAILED(hr))
        return NULL;
    hMenu = CreatePopupMenu();
    hr = (*ppcm)->QueryContextMenu(hMenu, 0, 1, 0x7fff, CMF_NORMAL);
    ok(SUCCEEDED(hr), "QueryContextMenu returned %08lx\n", hr);
    return hMenu;
}

#define ROW_POLICY_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer"

/* Sets (or, with bSet FALSE, restores the saved state of) NoDriveTypeAutoRun of the user, and has the shell read it again */
static void SetTypePolicy(BOOL bSet, DWORD dwValue, BOOL *pbHad, DWORD *pdwOld)
{
    typedef BOOL (WINAPI *PFN_CHANGED)(LPCVOID, LPCWSTR);
    PFN_CHANGED pChanged = (PFN_CHANGED)GetProcAddress(GetModuleHandleW(L"shell32.dll"), MAKEINTRESOURCEA(244));
    DWORD cb = sizeof(DWORD);
    HKEY hKey;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, ROW_POLICY_KEY, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &hKey, NULL) ==
        ERROR_SUCCESS)
    {
        if (bSet)
        {
            *pbHad = (RegQueryValueExW(hKey, L"NoDriveTypeAutoRun", NULL, NULL, (BYTE *)pdwOld, &cb) == ERROR_SUCCESS);
            RegSetValueExW(hKey, L"NoDriveTypeAutoRun", 0, REG_DWORD, (const BYTE *)&dwValue, sizeof(dwValue));
        }
        else if (*pbHad)
        {
            RegSetValueExW(hKey, L"NoDriveTypeAutoRun", 0, REG_DWORD, (const BYTE *)pdwOld, sizeof(*pdwOld));
        }
        else
        {
            RegDeleteValueW(hKey, L"NoDriveTypeAutoRun");
        }
        RegCloseKey(hKey);
    }
    if (pChanged)
        pChanged(NULL, L"Policy");
}

/*
 * The policy that no autorun is for CD drives (NoDriveTypeAutoRun, bit 0x20): the menu of a drive that a disc arrived in
 * has none of the entries of the autorun.inf, and the default item is the normal one.
 * What Windows shows in the menu under this policy is not measured; not showing is the cautious side.
 */
static void RunWithPolicy(void)
{
    CHAR szDir[MAX_PATH], szIni[600];
    WCHAR szPath[MAX_PATH], szRoot[4];
    BYTE *Iso;
    DWORD Size, dwOld = 0;
    BOOL bHad = FALSE;
    HANDLE hDisk;
    WCHAR Letter;
    CComPtr<IContextMenu> pcm;
    HMENU hMenu;
    HWND hWnd;
    UINT idRun = 0, idDefault0 = 0, idDefault1;

    GetTempPathW(_countof(s_szOutDir), s_szOutDir);
    WideCharToMultiByte(CP_ACP, 0, s_szOutDir, -1, szDir, sizeof(szDir), NULL, NULL);
    StringCchPrintfA(szIni, sizeof(szIni),
                     "[autorun]\r\n"
                     "open=cmd.exe /c echo x>\"%sadr-pol.txt\"\r\n"
                     "action=Run the row program\r\n"
                     "shell\\hello=Say &Hello\r\n"
                     "shell\\hello\\command=cmd.exe /c echo x>\"%sadr-pol.txt\"\r\n", szDir, szDir);
    DeleteOut(L"adr-pol.txt");
    s_bDay = 20;
    Iso = BuildIso(szIni, &Size);
    if (Iso == NULL || !WriteImage(Iso, Size, szPath))
    {
        skip("cannot write the image\n");
        return;
    }
    hWnd = CreateWindowW(L"STATIC", L"adr", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!Mount(szPath, &hDisk, &Letter) || Letter == 0)
    {
        skip("cannot mount the image\n");
        goto Cleanup;
    }
    szRoot[0] = Letter; szRoot[1] = L':'; szRoot[2] = L'\\'; szRoot[3] = 0;

    /* The default item of the drive when nothing arrived: the normal one */
    hMenu = QueryDriveMenu(hWnd, Letter, &pcm);
    if (hMenu)
    {
        idDefault0 = GetMenuDefaultItem(hMenu, FALSE, 0);
        DestroyMenu(hMenu);
    }
    pcm.Release();

    SetArrival(Letter, TRUE, szRoot);
    hMenu = QueryDriveMenu(hWnd, Letter, &pcm);
    if (hMenu)
    {
        ok(FindItem(hMenu, L"Run the row program", &idRun) >= 0, "no entry for an arrived disc without the policy\n");
        ok(GetMenuDefaultItem(hMenu, FALSE, 0) == idRun, "default item is %u\n", GetMenuDefaultItem(hMenu, FALSE, 0));
        DestroyMenu(hMenu);
    }
    pcm.Release();

    SetTypePolicy(TRUE, 0x20, &bHad, &dwOld);
    hMenu = QueryDriveMenu(hWnd, Letter, &pcm);
    if (hMenu)
    {
        ok(FindItem(hMenu, L"Run the row program", NULL) < 0, "the AutoRun entry under the policy\n");
        ok(FindItem(hMenu, L"Say &Hello", NULL) < 0, "an autorun verb under the policy\n");
        idDefault1 = GetMenuDefaultItem(hMenu, FALSE, 0);
        ok(idDefault1 == idDefault0, "default item is %u, normal is %u\n", idDefault1, idDefault0);
        DestroyMenu(hMenu);
    }
    pcm.Release();
    SetTypePolicy(FALSE, 0, &bHad, &dwOld);

    /* Without the policy the entries are back */
    hMenu = QueryDriveMenu(hWnd, Letter, &pcm);
    if (hMenu)
    {
        ok(FindItem(hMenu, L"Run the row program", NULL) >= 0, "no entry after the policy went\n");
        DestroyMenu(hMenu);
    }
    pcm.Release();
    ok(!FileExists(L"adr-pol.txt"), "a program ran\n");

    SetArrival(Letter, FALSE, szRoot);
    {
        DWORD Error = s_pDetach(hDisk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);

        ok_dec(Error, ERROR_SUCCESS);
        CloseHandle(hDisk);
    }
Cleanup:
    if (hWnd)
        DestroyWindow(hWnd);
    DeleteFileW(szPath);
    HeapFree(GetProcessHeap(), 0, Iso);
    DeleteOut(L"adr-pol.txt");
}

/*
 * An entry of the autorun.inf that is named like a verb that drives already have (open) does not take the place of that
 * verb: invoking "open" by name does not run the command of the disc.
 */
static void RunWithStaticName(void)
{
    CHAR szDir[MAX_PATH], szIni[600];
    WCHAR szPath[MAX_PATH], szRoot[4];
    BYTE *Iso;
    DWORD Size;
    HANDLE hDisk;
    WCHAR Letter;
    CComPtr<IContextMenu> pcm;
    HMENU hMenu;
    HWND hWnd;

    GetTempPathW(_countof(s_szOutDir), s_szOutDir);
    WideCharToMultiByte(CP_ACP, 0, s_szOutDir, -1, szDir, sizeof(szDir), NULL, NULL);
    StringCchPrintfA(szIni, sizeof(szIni),
                     "[autorun]\r\n"
                     "shell\\open=Disc open\r\n"
                     "shell\\open\\command=cmd.exe /c echo x>\"%sadr-named.txt\"\r\n", szDir);
    DeleteOut(L"adr-named.txt");
    s_bDay = 21;
    Iso = BuildIso(szIni, &Size);
    if (Iso == NULL || !WriteImage(Iso, Size, szPath))
    {
        skip("cannot write the image\n");
        return;
    }
    hWnd = CreateWindowW(L"STATIC", L"adr", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!Mount(szPath, &hDisk, &Letter) || Letter == 0)
    {
        skip("cannot mount the image\n");
        goto Cleanup;
    }
    szRoot[0] = Letter; szRoot[1] = L':'; szRoot[2] = L'\\'; szRoot[3] = 0;

    SetArrival(Letter, TRUE, szRoot);
    hMenu = QueryDriveMenu(hWnd, Letter, &pcm);
    if (hMenu)
    {
        CMINVOKECOMMANDINFO ici = { sizeof(ici), 0, hWnd, "open", NULL, NULL, SW_SHOWNORMAL };

        pcm->InvokeCommand(&ici);
        Sleep(1500);
        ok(!FileExists(L"adr-named.txt"), "the command of the disc ran for the verb open\n");
        DestroyMenu(hMenu);
    }
    pcm.Release();

    SetArrival(Letter, FALSE, szRoot);
    {
        DWORD Error = s_pDetach(hDisk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);

        ok_dec(Error, ERROR_SUCCESS);
        CloseHandle(hDisk);
    }
Cleanup:
    if (hWnd)
        DestroyWindow(hWnd);
    DeleteFileW(szPath);
    HeapFree(GetProcessHeap(), 0, Iso);
    DeleteOut(L"adr-named.txt");
}

static void RunWithoutAutoRun(void)
{
    BYTE *Iso;
    DWORD Size;
    WCHAR szPath[MAX_PATH];
    HANDLE hDisk;
    WCHAR Letter;
    CComPtr<IContextMenu> pcm;
    HMENU hMenu;
    HWND hWnd;
    int cWith;
    HRESULT hr;

    Iso = BuildIso(NULL, &Size);
    if (Iso == NULL || !WriteImage(Iso, Size, szPath))
    {
        skip("cannot write the image\n");
        return;
    }
    hWnd = CreateWindowW(L"STATIC", L"adr", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (Mount(szPath, &hDisk, &Letter) && Letter != 0)
    {
        hr = GetDriveMenu(hWnd, Letter, &pcm);
        ok_hex(hr, S_OK);
        if (SUCCEEDED(hr))
        {
            hMenu = CreatePopupMenu();
            hr = pcm->QueryContextMenu(hMenu, 0, 1, 0x7fff, CMF_NORMAL);
            ok(SUCCEEDED(hr), "QueryContextMenu returned %08lx\n", hr);
            cWith = GetMenuItemCount(hMenu);
            ok(FindItem(hMenu, L"Say &Hello", NULL) < 0, "an autorun verb on a disc without autorun.inf\n");
            ok(cWith > 0, "empty menu\n");
            DestroyMenu(hMenu);
        }
        s_pDetach(hDisk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        CloseHandle(hDisk);
    }
    else
    {
        skip("cannot mount the image\n");
    }
    if (hWnd)
        DestroyWindow(hWnd);
    DeleteFileW(szPath);
    HeapFree(GetProcessHeap(), 0, Iso);
}

START_TEST(DriveAutoRunVerbs)
{
    HMODULE hVirtDisk = LoadLibraryW(L"virtdisk.dll");

    if (hVirtDisk == NULL)
    {
        skip("no virtdisk.dll\n");
        return;
    }
    s_pOpen = (PFN_OPEN)GetProcAddress(hVirtDisk, "OpenVirtualDisk");
    s_pAttach = (PFN_ATTACH)GetProcAddress(hVirtDisk, "AttachVirtualDisk");
    s_pDetach = (PFN_DETACH)GetProcAddress(hVirtDisk, "DetachVirtualDisk");
    s_pPath = (PFN_PATH)GetProcAddress(hVirtDisk, "GetVirtualDiskPhysicalPath");
    if (!s_pOpen || !s_pAttach || !s_pDetach || !s_pPath)
    {
        skip("no virtual disk API\n");
        return;
    }
    CoInitialize(NULL);
    RunWithAutoRun(AR_OPEN_ACTION);
    RunWithAutoRun(AR_SHELL);
    RunWithAutoRun(AR_OPEN_ONLY);
    RunWithAutoRun(AR_OPEN_ACTION | AR_SHELL);
    RunWithPolicy();
    RunWithStaticName();
    RunWithoutAutoRun();
    CoUninitialize();
}
