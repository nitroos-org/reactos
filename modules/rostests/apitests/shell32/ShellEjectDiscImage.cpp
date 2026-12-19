/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The Eject verb of a drive in My Computer, on a mounted disc image
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * Windows 10: the Eject verb of a disc image that nobody owns (the shell's Mount verb) removes the drive:
 * SHCNE_MEDIAREMOVED, WM_DEVICECHANGE DBT_DEVICEREMOVECOMPLETE of the volume with dbcv_flags 0, SHCNE_DRIVEREMOVED.
 * The Eject verb of an image whose owner holds the attach keeps the drive, empty: WM_DEVICECHANGE
 * DBT_DEVICEREMOVECOMPLETE with DBTF_MEDIA, then SHCNE_MEDIAREMOVED, and no SHCNE_DRIVEREMOVED.
 * Not sent by this implementation, and not tested: DBT_DEVNODES_CHANGED, the extended shell event 0x04000000,
 * SHCNE_UPDATEIMAGE and SHCNE_UPDATEDIR, the pause of about 0.5 s before SHCNE_DRIVEREMOVED, the second SHCNE_MEDIAREMOVED.
 * The images are made here (ISO 9660 with one file) and mounted through virtdisk.dll, which a system without it skips.
 */

#include "shelltest.h"
#include <dbt.h>
#include <winioctl.h>
#include <initguid.h>
#include <virtdisk.h>

#define SECTOR 2048
#define LBA_PT_L 18
#define LBA_PT_M 19
#define LBA_ROOT 20
#define LBA_FILE 21
#define FILE_SIZE 300000
#define TEST_NAME "HELLO.TXT"

static void Put733(BYTE *p, DWORD v)
{
    p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16); p[3] = (BYTE)(v >> 24);
    p[4] = (BYTE)(v >> 24); p[5] = (BYTE)(v >> 16); p[6] = (BYTE)(v >> 8); p[7] = (BYTE)v;
}

static void Put723(BYTE *p, WORD v)
{
    p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 8); p[3] = (BYTE)v;
}

/* One directory record, returns its length */
static DWORD PutRecord(BYTE *p, DWORD Lba, DWORD Size, BYTE Flags, const char *Name, DWORD NameLen)
{
    DWORD Len = 33 + NameLen;

    if (Len & 1)
        Len++;
    memset(p, 0, Len);
    p[0] = (BYTE)Len;
    Put733(p + 2, Lba);
    Put733(p + 10, Size);
    p[18] = 126; p[19] = 1; p[20] = 1;
    p[25] = Flags;
    Put723(p + 28, 1);
    p[32] = (BYTE)NameLen;
    memcpy(p + 33, Name, NameLen);
    return Len;
}

static BYTE PatternAt(DWORD Offset)
{
    return (BYTE)(Offset * 7 + 13);
}

/* A valid image: a PVD, a root directory and TEST_NAME with a known pattern */
static BYTE *BuildIso(DWORD *pSize)
{
    DWORD Sectors = LBA_FILE + (FILE_SIZE + SECTOR - 1) / SECTOR + 2;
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
    {
        memset(Pvd + 813 + i * 17, '0', 16);
    }
    memcpy(Pvd + 813, "2026010100000000", 16);
    memcpy(Pvd + 830, "2026010100000000", 16);
    Pvd[881] = 1;

    Iso[17 * SECTOR] = 255; memcpy(Iso + 17 * SECTOR + 1, "CD001", 5); Iso[17 * SECTOR + 6] = 1;

    /* Path tables: the root only */
    Pt = Iso + LBA_PT_L * SECTOR;
    Pt[0] = 1; *(DWORD *)(Pt + 2) = LBA_ROOT; Pt[6] = 1; Pt[7] = 0;
    Pt = Iso + LBA_PT_M * SECTOR;
    Pt[0] = 1; Pt[2] = 0; Pt[3] = 0; Pt[4] = 0; Pt[5] = LBA_ROOT; Pt[6] = 0; Pt[7] = 1;

    Dir = Iso + LBA_ROOT * SECTOR;
    Off = PutRecord(Dir, LBA_ROOT, SECTOR, 2, "\0", 1);
    Off += PutRecord(Dir + Off, LBA_ROOT, SECTOR, 2, "\1", 1);
    PutRecord(Dir + Off, LBA_FILE, FILE_SIZE, 0, TEST_NAME ";1", sizeof(TEST_NAME ";1") - 1);

    for (i = 0; i < FILE_SIZE; i++)
        Iso[LBA_FILE * SECTOR + i] = PatternAt(i);

    *pSize = Sectors * SECTOR;
    return Iso;
}

static BOOL WriteImage(const BYTE *Data, DWORD Size, WCHAR *Path)
{
    WCHAR Dir[MAX_PATH];
    HANDLE File;
    DWORD Written;

    GetTempPathW(MAX_PATH, Dir);
    if (!GetTempFileNameW(Dir, L"vdk", 0, Path))
        return FALSE;
    /* The name has to end in .iso only for the automatic type, the tests give the type */
    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    if (!WriteFile(File, Data, Size, &Written, NULL) || Written != Size)
    {
        CloseHandle(File);
        return FALSE;
    }
    CloseHandle(File);
    return TRUE;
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

/* What the window saw, in order: M media removed, D drive removed, 0 and 1 DBT_DEVICEREMOVECOMPLETE with dbcv_flags 0
 * and with DBTF_MEDIA (for the drive under test only); the same event twice in a row is one */
static WCHAR s_szLetter;
static CHAR s_szEvents[32];
static UINT s_cEvents;
#define WM_SHELLEVENT (WM_APP + 9)

static void AddEvent(CHAR ch)
{
    if (s_cEvents != 0 && s_szEvents[s_cEvents - 1] == ch)
        return;
    if (s_cEvents < _countof(s_szEvents) - 1)
        s_szEvents[s_cEvents++] = ch;
}

static LRESULT CALLBACK EventProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_DEVICECHANGE && wParam == DBT_DEVICEREMOVECOMPLETE && lParam)
    {
        DEV_BROADCAST_VOLUME *Volume = (DEV_BROADCAST_VOLUME *)lParam;

        if (Volume->dbcv_devicetype == DBT_DEVTYP_VOLUME && (Volume->dbcv_unitmask & (1UL << (s_szLetter - L'A'))))
            AddEvent((Volume->dbcv_flags & DBTF_MEDIA) ? '1' : '0');
        return TRUE;
    }
    if (Msg == WM_SHELLEVENT)
    {
        LONG Event = 0;
        PIDLIST_ABSOLUTE *Pidls;
        HANDLE Lock = SHChangeNotification_Lock((HANDLE)wParam, (DWORD)lParam, &Pidls, &Event);

        if (Lock)
        {
            WCHAR szPath[MAX_PATH];

            if (Pidls[0] && SHGetPathFromIDListW(Pidls[0], szPath) && szPath[0] == s_szLetter)
                AddEvent(Event == SHCNE_MEDIAREMOVED ? 'M' : 'D');
            SHChangeNotification_Unlock(Lock);
        }
        return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void Pump(DWORD Ms)
{
    DWORD Start = GetTickCount();
    MSG Msg;

    while (GetTickCount() - Start < Ms)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        Sleep(10);
    }
}

static BOOL DriveExists(WCHAR Letter)
{
    WCHAR Root[4] = { Letter, L':', L'\\', 0 };

    return GetDriveTypeW(Root) == DRIVE_CDROM;
}

static HRESULT InvokeEject(HWND hWnd, WCHAR Letter)
{
    CComPtr<IShellFolder> psfDesktop, psfDrives;
    CComPtr<IContextMenu> pcm;
    PIDLIST_ABSOLUTE pidlDrives = NULL;
    PITEMID_CHILD pidlDrive = NULL;
    WCHAR szRoot[4] = { Letter, L':', L'\\', 0 };
    HMENU hMenu;
    HRESULT hr;

    hr = SHGetDesktopFolder(&psfDesktop);
    if (SUCCEEDED(hr))
        hr = SHGetSpecialFolderLocation(NULL, CSIDL_DRIVES, &pidlDrives);
    if (SUCCEEDED(hr))
        hr = psfDesktop->BindToObject(pidlDrives, NULL, IID_IShellFolder, (void **)&psfDrives);
    if (SUCCEEDED(hr))
        hr = psfDrives->ParseDisplayName(NULL, NULL, szRoot, NULL, &pidlDrive, NULL);
    if (SUCCEEDED(hr))
        hr = psfDrives->GetUIObjectOf(hWnd, 1, (PCUITEMID_CHILD_ARRAY)&pidlDrive, IID_IContextMenu, NULL, (void **)&pcm);
    if (SUCCEEDED(hr))
    {
        hMenu = CreatePopupMenu();
        hr = pcm->QueryContextMenu(hMenu, 0, 1, 0x7fff, CMF_NORMAL);
        if (SUCCEEDED(hr))
        {
            CMINVOKECOMMANDINFO ici = { sizeof(ici), 0, hWnd, "eject", NULL, NULL, SW_SHOWNORMAL };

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

/* The image goes on the drive: with an owner (the attach is not permanent, the handle stays) or without */
static BOOL Mount(PCWSTR Path, BOOL Owned, HANDLE *pDisk, WCHAR *pLetter)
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
    Error = s_pAttach(*pDisk, NULL, (ATTACH_VIRTUAL_DISK_FLAG)(ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY |
                      (Owned ? 0 : ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME)), 0, NULL, NULL);
    ok_dec(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS || s_pPath(*pDisk, &Size, Dev) != ERROR_SUCCESS)
        return FALSE;
    *pLetter = Dev[4];
    return TRUE;
}

static void RunEject(BOOL Owned, PCSTR pszExpected)
{
    BYTE *Iso;
    DWORD Size, Tries;
    WCHAR szPath[MAX_PATH], szDriveRoot[4];
    HANDLE hDisk;
    WCHAR Letter;
    WNDCLASSW Class = { 0 };
    HWND hWnd;
    ULONG Notify;
    SHChangeNotifyEntry Entry = { NULL, TRUE };
    HRESULT hr;

    Iso = BuildIso(&Size);
    if (Iso == NULL || !WriteImage(Iso, Size, szPath))
    {
        skip("cannot write the image\n");
        return;
    }
    /* A new file has its data written to the disk a little later: the volume lock (the Eject verb makes one) waits for it */
    {
        HANDLE hFile = CreateFileW(szPath, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);

        if (hFile != INVALID_HANDLE_VALUE)
        {
            FlushFileBuffers(hFile);
            CloseHandle(hFile);
        }
    }

    Class.lpfnWndProc = EventProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"ShellEjectDiscImage";
    RegisterClassW(&Class);
    hWnd = CreateWindowW(Class.lpszClassName, L"eject", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, Class.hInstance, NULL);
    if (hWnd == NULL || !Mount(szPath, Owned, &hDisk, &Letter) || Letter == 0)
    {
        skip("cannot mount the image\n");
        goto Cleanup;
    }
    if (!Owned)
    {
        /* nobody holds the attach any more */
        CloseHandle(hDisk);
        hDisk = NULL;
    }

    s_szLetter = Letter;
    s_cEvents = 0;
    ZeroMemory(s_szEvents, sizeof(s_szEvents));
    Notify = SHChangeNotifyRegister(hWnd, SHCNRF_ShellLevel | SHCNRF_NewDelivery,
                                    SHCNE_MEDIAREMOVED | SHCNE_DRIVEREMOVED, WM_SHELLEVENT, 1, &Entry);
    Pump(500);
    s_cEvents = 0;
    ZeroMemory(s_szEvents, sizeof(s_szEvents));

    hr = InvokeEject(hWnd, Letter);
    ok_hex(hr, S_OK);
    Pump(Owned ? 2500 : 1500);

    szDriveRoot[0] = Letter; szDriveRoot[1] = L':'; szDriveRoot[2] = L'\\'; szDriveRoot[3] = 0;
    if (Owned)
    {
        ok(DriveExists(Letter), "drive %c: is gone after the Eject verb\n", Letter);
        ok_dec(GetDriveTypeW(szDriveRoot), DRIVE_CDROM);
        /* A second Eject of the empty drive is S_OK again */
        hr = InvokeEject(hWnd, Letter);
        ok_hex(hr, S_OK);
    }
    else
    {
        for (Tries = 0; Tries < 50 && DriveExists(Letter); Tries++)
            Sleep(100);
        ok(!DriveExists(Letter), "drive %c: is still there after the Eject verb\n", Letter);
    }
    ok(strcmp(s_szEvents, pszExpected) == 0, "events '%s' for %c:, expected '%s'\n", s_szEvents, Letter, pszExpected);

    if (hDisk != NULL)
    {
        DWORD Error = s_pDetach(hDisk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);

        ok_dec(Error, ERROR_SUCCESS);
        CloseHandle(hDisk);
    }
    SHChangeNotifyDeregister(Notify);

Cleanup:
    if (hWnd)
        DestroyWindow(hWnd);
    DeleteFileW(szPath);
    HeapFree(GetProcessHeap(), 0, Iso);
}

START_TEST(ShellEjectDiscImage)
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
    /* nobody owns the image: the drive goes */
    RunEject(FALSE, "M0D");
    /* the owner holds the attach: the drive stays */
    RunEject(TRUE, "1M");
    CoUninitialize();
}
