/*
 * PROJECT:     ReactOS Disc Image Mount Tool
 * LICENSE:     GPL-2.0-or-later (see COPYING in the top level directory)
 * PURPOSE:     The "Mount" verb of .iso files: attaches the image as a read-only virtual CD drive
 *              through the virtual disk API and opens the new drive.
 *
 * Usage: isomount.exe /mount <image.iso>    mount the image and show the drive
 *        isomount.exe /unmount <image.iso>  remove the drive of the image
 */

#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <initguid.h>
#include <virtdisk.h>

static void
ShowError(PCWSTR Image, PCWSTR Action, DWORD Error)
{
    WCHAR Text[1024], System[512];

    System[0] = UNICODE_NULL;
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, Error, 0,
                   System, ARRAYSIZE(System), NULL);
    _snwprintf(Text, ARRAYSIZE(Text), L"%s\n\n%s\n\n(Error %lu) %s", Action, Image, Error, System);
    Text[ARRAYSIZE(Text) - 1] = UNICODE_NULL;
    MessageBoxW(NULL, Text, L"Disc image", MB_OK | MB_ICONERROR);
}

static DWORD
OpenImage(PCWSTR Path, PHANDLE Disk)
{
    VIRTUAL_STORAGE_TYPE Type;

    Type.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_ISO;
    Type.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT;
    return OpenVirtualDisk(&Type, Path, VIRTUAL_DISK_ACCESS_ATTACH_RO | VIRTUAL_DISK_ACCESS_GET_INFO |
                           VIRTUAL_DISK_ACCESS_DETACH, OPEN_VIRTUAL_DISK_FLAG_NONE, NULL, Disk);
}

static int
DoMount(PCWSTR Path)
{
    HANDLE Disk;
    DWORD Error, Size;
    WCHAR Physical[16], Root[4];

    Error = OpenImage(Path, &Disk);
    if (Error != ERROR_SUCCESS)
    {
        ShowError(Path, Error == ERROR_FILE_CORRUPT ? L"This file is not a valid disc image." :
                  L"The disc image could not be opened.", Error);
        return 1;
    }

    /* Mounted already: just show it */
    Size = sizeof(Physical);
    Error = GetVirtualDiskPhysicalPath(Disk, &Size, Physical);
    if (Error != ERROR_SUCCESS)
    {
        Error = AttachVirtualDisk(Disk, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY |
                                  ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME, 0, NULL, NULL);
        if (Error != ERROR_SUCCESS)
        {
            ShowError(Path, Error == ERROR_INVALID_PARAMETER ?
                      L"The disc image cannot be mounted from this location. Copy it to a disk of this computer and try again." :
                      L"The disc image could not be mounted.", Error);
            CloseHandle(Disk);
            return 1;
        }
        Size = sizeof(Physical);
        Error = GetVirtualDiskPhysicalPath(Disk, &Size, Physical);
    }
    CloseHandle(Disk);
    if (Error != ERROR_SUCCESS)
    {
        ShowError(Path, L"The drive of the disc image was not found.", Error);
        return 1;
    }

    /* \\.\X: -> X:\ */
    Root[0] = Physical[4];
    Root[1] = L':';
    Root[2] = L'\\';
    Root[3] = UNICODE_NULL;
    ShellExecuteW(NULL, L"open", Root, NULL, NULL, SW_SHOWNORMAL);
    return 0;
}

static int
DoUnmount(PCWSTR Path)
{
    HANDLE Disk;
    DWORD Error;

    Error = OpenImage(Path, &Disk);
    if (Error != ERROR_SUCCESS)
    {
        ShowError(Path, L"The disc image could not be opened.", Error);
        return 1;
    }
    Error = DetachVirtualDisk(Disk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
    CloseHandle(Disk);
    if (Error != ERROR_SUCCESS)
    {
        ShowError(Path, Error == ERROR_BUSY ? L"The drive is in use. Close the files on it and try again." :
                  Error == ERROR_ACCESS_DENIED ? L"This disc image was mounted by another user. Only that user, or an administrator, can eject it." :
                  L"The disc image could not be ejected.", Error);
        return 1;
    }
    return 0;
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nShowCmd)
{
    int argc;
    PWSTR *argv;
    WCHAR Full[MAX_PATH];
    DWORD Length;
    int Result = 2;

    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == NULL || argc < 3)
    {
        MessageBoxW(NULL, L"Usage: isomount.exe /mount|/unmount <image.iso>", L"Disc image", MB_OK | MB_ICONINFORMATION);
        return 2;
    }

    /* A result as long as the buffer or longer is the size it would need: Full holds nothing usable then */
    Length = GetFullPathNameW(argv[2], ARRAYSIZE(Full), Full, NULL);
    if (Length == 0 || Length >= ARRAYSIZE(Full))
    {
        ShowError(argv[2], L"The path is not valid.", Length == 0 ? GetLastError() : ERROR_FILENAME_EXCED_RANGE);
        LocalFree(argv);
        return 2;
    }

    if (_wcsicmp(argv[1], L"/mount") == 0)
    {
        Result = DoMount(Full);
    }
    else if (_wcsicmp(argv[1], L"/unmount") == 0)
    {
        Result = DoUnmount(Full);
    }
    LocalFree(argv);
    return Result;
}
