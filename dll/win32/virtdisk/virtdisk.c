/*
 * PROJECT:     ReactOS Virtual Disk API
 * LICENSE:     GPL-2.0-or-later (see COPYING in the top level directory)
 * PURPOSE:     OpenVirtualDisk / AttachVirtualDisk / DetachVirtualDisk for ISO images,
 *              served by the virtual CD-ROM driver (vcdrom.sys)
 *
 * The functions follow the public documentation of the virtual disk API
 * (https://learn.microsoft.com/windows/win32/api/virtdisk/). An open virtual disk is the
 * handle of the image file itself, opened for reading with read sharing only.
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winioctl.h>
#include <winsvc.h>
#include <initguid.h>
#include <virtdisk.h>

#include <vcdioctl.h>

#define ISO_SECTOR 2048
/* The documented floor of an ISO that OpenVirtualDisk accepts (34 KB) */
#define ISO_MIN_SIZE 34816
#define ERROR_VIRTDISK_PROVIDER_NOT_FOUND_ ((DWORD)0xC03A0014)

#define SHCNE_DRIVEREMOVED_ 0x00000080
#define SHCNE_DRIVEADD_     0x00000100
#define SHCNF_PATHW_        0x0005

#define MAX_OWNERS 64

typedef struct _OWNER_ENTRY
{
    HANDLE Disk;
    HANDLE Control;
} OWNER_ENTRY;

static CRITICAL_SECTION OwnerLock;
static OWNER_ENTRY Owners[MAX_OWNERS];

static BOOL
IsGuidEqual(const GUID *a, const GUID *b)
{
    return memcmp(a, b, sizeof(GUID)) == 0;
}

static BOOL
HasIsoExtension(PCWSTR Path)
{
    SIZE_T Len = lstrlenW(Path);

    return Len > 4 && lstrcmpiW(Path + Len - 4, L".iso") == 0;
}

/* The volume descriptors the file systems know: ISO 9660 / Joliet (CD001) and UDF (BEA01, NSR02, NSR03) */
static DWORD
ValidateIso(HANDLE File)
{
    LARGE_INTEGER Size, Pos;
    BYTE Sector[ISO_SECTOR];
    DWORD Read, Index;

    if (!GetFileSizeEx(File, &Size))
    {
        return GetLastError();
    }
    if ((Size.QuadPart & (ISO_SECTOR - 1)) != 0 || Size.QuadPart < ISO_MIN_SIZE)
    {
        return ERROR_FILE_CORRUPT;
    }

    for (Index = 16; Index < 32 && (LONGLONG)(Index + 1) * ISO_SECTOR <= Size.QuadPart; Index++)
    {
        Pos.QuadPart = (LONGLONG)Index * ISO_SECTOR;
        if (!SetFilePointerEx(File, Pos, NULL, FILE_BEGIN) ||
            !ReadFile(File, Sector, sizeof(Sector), &Read, NULL))
        {
            return GetLastError();
        }
        if (Read != sizeof(Sector))
        {
            return ERROR_FILE_CORRUPT;
        }

        if ((memcmp(Sector + 1, "CD001", 5) == 0 && (Sector[0] == 1 || Sector[0] == 2)) ||
            memcmp(Sector + 1, "BEA01", 5) == 0 ||
            memcmp(Sector + 1, "NSR02", 5) == 0 ||
            memcmp(Sector + 1, "NSR03", 5) == 0)
        {
            return ERROR_SUCCESS;
        }
    }

    return ERROR_FILE_CORRUPT;
}

static VOID
StartDriver(VOID)
{
    SC_HANDLE hMgr, hSvc;

    hMgr = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (hMgr == NULL)
    {
        return;
    }
    hSvc = OpenServiceW(hMgr, L"Vcdrom", SERVICE_START);
    if (hSvc != NULL)
    {
        StartServiceW(hSvc, 0, NULL);
        CloseServiceHandle(hSvc);
    }
    CloseServiceHandle(hMgr);
}

static HANDLE
OpenControl(VOID)
{
    HANDLE Control;

    Control = CreateFileW(L"\\\\.\\VirtualCdRom", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          NULL, OPEN_EXISTING, 0, NULL);
    if (Control == INVALID_HANDLE_VALUE &&
        (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND))
    {
        /* The driver is not running (an administrator can start it) */
        StartDriver();
        Control = CreateFileW(L"\\\\.\\VirtualCdRom", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, 0, NULL);
    }
    return Control;
}

/*
 * The driver removes the drive of an ejected image at once, or a moment later when a file system left a volume on
 * it that the driver has to take down first (an image the file system rejects). Wait until the letter is gone, so
 * that the drive is gone when DetachVirtualDisk returns; it goes in a few tens of milliseconds, the limit is for a
 * drive that something holds.
 */
static VOID
WaitForDriveGone(WCHAR Letter)
{
    WCHAR Root[4] = { Letter, L':', L'\\', UNICODE_NULL };
    DWORD Tries;

    for (Tries = 0; Tries < 500 && GetDriveTypeW(Root) == DRIVE_CDROM; Tries++)
    {
        Sleep(10);
    }
}

/* A drive letter appeared or went: tell the shell, when it is there to be told */
static VOID
NotifyShell(WCHAR Letter, LONG Event)
{
    typedef void (WINAPI *PFN_SHCHANGENOTIFY)(LONG, UINT, LPCVOID, LPCVOID);
    PFN_SHCHANGENOTIFY pNotify;
    HMODULE hShell;
    WCHAR Root[4];

    hShell = LoadLibraryW(L"shell32.dll");
    if (hShell == NULL)
    {
        return;
    }
    pNotify = (PFN_SHCHANGENOTIFY)GetProcAddress(hShell, "SHChangeNotify");
    if (pNotify != NULL)
    {
        Root[0] = Letter;
        Root[1] = L':';
        Root[2] = L'\\';
        Root[3] = UNICODE_NULL;
        pNotify(Event, SHCNF_PATHW_, Root, NULL);
    }
    FreeLibrary(hShell);
}

static DWORD
QueryLetter(HANDLE Control, HANDLE Disk, WCHAR *Letter)
{
    QUERY_IMAGE_PARAMETERS Query;
    DWORD Bytes;

    Query.FileHandle = (ULONG64)(LONG_PTR)Disk;
    *Letter = 0;
    if (!DeviceIoControl(Control, IOCTL_VCDROM_QUERY_IMAGE, &Query, sizeof(Query),
                         Letter, sizeof(*Letter), &Bytes, NULL))
    {
        return GetLastError();
    }
    return (*Letter != 0) ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

static BOOL
IsKnownDisk(HANDLE Disk)
{
    BY_HANDLE_FILE_INFORMATION Info;

    return Disk != NULL && Disk != INVALID_HANDLE_VALUE && GetFileInformationByHandle(Disk, &Info);
}

static VOID
OwnerAdd(HANDLE Disk, HANDLE Control)
{
    int i;

    EnterCriticalSection(&OwnerLock);
    for (i = 0; i < MAX_OWNERS; i++)
    {
        if (Owners[i].Disk == NULL)
        {
            Owners[i].Disk = Disk;
            Owners[i].Control = Control;
            Control = NULL;
            break;
        }
    }
    LeaveCriticalSection(&OwnerLock);
    /* The table is full: the drive then stays until the process ends, the handle is not kept */
    if (Control != NULL)
    {
        /* keep it open anyway: closing it would detach the drive that was just attached */
    }
}

static VOID
OwnerRemove(HANDLE Disk)
{
    int i;
    HANDLE Control = NULL;

    EnterCriticalSection(&OwnerLock);
    for (i = 0; i < MAX_OWNERS; i++)
    {
        if (Owners[i].Disk == Disk)
        {
            Control = Owners[i].Control;
            Owners[i].Disk = NULL;
            Owners[i].Control = NULL;
            break;
        }
    }
    LeaveCriticalSection(&OwnerLock);
    if (Control != NULL)
    {
        CloseHandle(Control);
    }
}

/* Creating a virtual disk needs the virtual disk provider of a hypervisor platform, which this system does not have: the call
 * says so and makes nothing. (The application that asks, a VM service, treats the answer as "no VM platform".) */
DWORD
WINAPI
CreateVirtualDisk(
    _In_ PVIRTUAL_STORAGE_TYPE VirtualStorageType,
    _In_ PCWSTR Path,
    _In_ VIRTUAL_DISK_ACCESS_MASK VirtualDiskAccessMask,
    _In_opt_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _In_ CREATE_VIRTUAL_DISK_FLAG Flags,
    _In_ ULONG ProviderSpecificFlags,
    _In_ PCREATE_VIRTUAL_DISK_PARAMETERS Parameters,
    _In_opt_ LPOVERLAPPED Overlapped,
    _Out_ PHANDLE Handle)
{
    if (VirtualStorageType == NULL || Path == NULL || Parameters == NULL || Handle == NULL)
        return ERROR_INVALID_PARAMETER;
    *Handle = INVALID_HANDLE_VALUE;
    return ERROR_NOT_SUPPORTED;
}

DWORD
WINAPI
OpenVirtualDisk(
    _In_ PVIRTUAL_STORAGE_TYPE VirtualStorageType,
    _In_ PCWSTR Path,
    _In_ VIRTUAL_DISK_ACCESS_MASK VirtualDiskAccessMask,
    _In_ OPEN_VIRTUAL_DISK_FLAG Flags,
    _In_opt_ POPEN_VIRTUAL_DISK_PARAMETERS Parameters,
    _Out_ PHANDLE Handle)
{
    HANDLE File;
    DWORD Error;

    if (VirtualStorageType == NULL || Path == NULL || Handle == NULL)
    {
        return ERROR_INVALID_PARAMETER;
    }
    *Handle = NULL;

    if ((VirtualDiskAccessMask & ~VIRTUAL_DISK_ACCESS_ALL) != 0 ||
        (Flags & ~(OPEN_VIRTUAL_DISK_FLAG_NO_PARENTS | OPEN_VIRTUAL_DISK_FLAG_BLANK_FILE)) != 0)
    {
        return ERROR_INVALID_PARAMETER;
    }
    if (Parameters != NULL &&
        Parameters->Version != OPEN_VIRTUAL_DISK_VERSION_1 &&
        Parameters->Version != OPEN_VIRTUAL_DISK_VERSION_2)
    {
        return ERROR_INVALID_PARAMETER;
    }

    /* Only ISO images are served */
    if (!IsGuidEqual(&VirtualStorageType->VendorId, &VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN) &&
        !IsGuidEqual(&VirtualStorageType->VendorId, &VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT))
    {
        return ERROR_VIRTDISK_PROVIDER_NOT_FOUND_;
    }
    if (VirtualStorageType->DeviceId == VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN)
    {
        if (!HasIsoExtension(Path))
        {
            return ERROR_VIRTDISK_PROVIDER_NOT_FOUND_;
        }
    }
    else if (VirtualStorageType->DeviceId != VIRTUAL_STORAGE_TYPE_DEVICE_ISO)
    {
        return ERROR_VIRTDISK_PROVIDER_NOT_FOUND_;
    }

    /* Read sharing only: nobody can change the image while it is open */
    File = CreateFileW(Path, FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        return GetLastError();
    }

    Error = ValidateIso(File);
    if (Error != ERROR_SUCCESS)
    {
        CloseHandle(File);
        return Error;
    }

    *Handle = File;
    return ERROR_SUCCESS;
}

DWORD
WINAPI
AttachVirtualDisk(
    _In_ HANDLE VirtualDiskHandle,
    _In_opt_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _In_ ATTACH_VIRTUAL_DISK_FLAG Flags,
    _In_ ULONG ProviderSpecificFlags,
    _In_opt_ PATTACH_VIRTUAL_DISK_PARAMETERS Parameters,
    _In_opt_ LPOVERLAPPED Overlapped)
{
    PATTACH_PARAMETERS Attach;
    HANDLE Control;
    WCHAR Letter = 0;
    DWORD Bytes, Error, SdLength = 0;
    SECURITY_DESCRIPTOR_CONTROL SdControl;
    DWORD SdRevision;

    if (!IsKnownDisk(VirtualDiskHandle) || (Flags & ~0x3F) != 0 ||
        (Parameters != NULL && Parameters->Version != ATTACH_VIRTUAL_DISK_VERSION_1))
    {
        return ERROR_INVALID_PARAMETER;
    }
    /* An ISO is attached read-only, never with the default flags, and without the reserved flag */
    if (!(Flags & ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY) || (Flags & ATTACH_VIRTUAL_DISK_FLAG_NO_LOCAL_HOST))
    {
        return ERROR_INVALID_PARAMETER;
    }
    /* Every drive of this driver has a letter */
    if (Flags & ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER)
    {
        return ERROR_NOT_SUPPORTED;
    }

    /*
     * The descriptor for the drive goes to the driver after the parameters, in self-relative form. Without one the
     * driver gives the drive to the calling user, the administrators and the system only.
     */
    if (SecurityDescriptor != NULL)
    {
        if (!IsValidSecurityDescriptor(SecurityDescriptor) ||
            !GetSecurityDescriptorControl(SecurityDescriptor, &SdControl, &SdRevision))
        {
            return ERROR_INVALID_PARAMETER;
        }
        if (SdControl & SE_SELF_RELATIVE)
        {
            SdLength = GetSecurityDescriptorLength(SecurityDescriptor);
        }
        else if (!MakeSelfRelativeSD(SecurityDescriptor, NULL, &SdLength) && GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        {
            return ERROR_INVALID_PARAMETER;
        }
        if (SdLength == 0 || SdLength > VCD_MAX_SD_LENGTH)
        {
            return ERROR_INVALID_PARAMETER;
        }
    }
    Attach = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Attach) + SdLength);
    if (Attach == NULL)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    if (SdLength != 0)
    {
        if (SdControl & SE_SELF_RELATIVE)
        {
            CopyMemory(Attach + 1, SecurityDescriptor, SdLength);
        }
        else if (!MakeSelfRelativeSD(SecurityDescriptor, Attach + 1, &SdLength))
        {
            HeapFree(GetProcessHeap(), 0, Attach);
            return ERROR_INVALID_PARAMETER;
        }
    }

    Control = OpenControl();
    if (Control == INVALID_HANDLE_VALUE)
    {
        Error = GetLastError();
        HeapFree(GetProcessHeap(), 0, Attach);
        return (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND) ? ERROR_FILE_NOT_FOUND : Error;
    }

    Attach->Mount.FileHandle = (ULONG64)(LONG_PTR)VirtualDiskHandle;
    if (!(Flags & ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME))
    {
        Attach->AttachFlags |= ATTACH_FLAG_DETACH_ON_CLOSE;
    }

    if (!DeviceIoControl(Control, IOCTL_VCDROM_ATTACH_IMAGE, Attach, sizeof(*Attach) + SdLength,
                         &Letter, sizeof(Letter), &Bytes, NULL))
    {
        Error = GetLastError();
        HeapFree(GetProcessHeap(), 0, Attach);
        CloseHandle(Control);
        return Error;
    }
    HeapFree(GetProcessHeap(), 0, Attach);

    if (Flags & ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME)
    {
        CloseHandle(Control);
    }
    else
    {
        /* The drive lives while this handle of the driver is open: until DetachVirtualDisk or process exit */
        OwnerAdd(VirtualDiskHandle, Control);
    }

    NotifyShell(Letter, SHCNE_DRIVEADD_);

    if (Overlapped != NULL)
    {
        /* Done already */
        Overlapped->Internal = 0;
        Overlapped->InternalHigh = 0;
        if (Overlapped->hEvent != NULL)
        {
            SetEvent(Overlapped->hEvent);
        }
    }
    return ERROR_SUCCESS;
}

DWORD
WINAPI
DetachVirtualDisk(
    _In_ HANDLE VirtualDiskHandle,
    _In_ DETACH_VIRTUAL_DISK_FLAG Flags,
    _In_ ULONG ProviderSpecificFlags)
{
    HANDLE Control, Volume;
    WCHAR Letter, Path[8];
    DWORD Error, Bytes, Tries;

    if (!IsKnownDisk(VirtualDiskHandle) || Flags != DETACH_VIRTUAL_DISK_FLAG_NONE)
    {
        return ERROR_INVALID_PARAMETER;
    }

    Control = OpenControl();
    if (Control == INVALID_HANDLE_VALUE)
    {
        return ERROR_NOT_READY;
    }

    Error = QueryLetter(Control, VirtualDiskHandle, &Letter);
    if (Error != ERROR_SUCCESS)
    {
        CloseHandle(Control);
        return Error;
    }

    /* Like the shell: lock and dismount the volume first, so open files make this fail and nothing is removed */
    Path[0] = Path[1] = L'\\';
    Path[2] = L'.';
    Path[3] = L'\\';
    Path[4] = Letter;
    Path[5] = L':';
    Path[6] = UNICODE_NULL;
    Volume = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Volume == INVALID_HANDLE_VALUE)
    {
        Error = GetLastError();
        CloseHandle(Control);
        return Error;
    }

    /* A file system closes the files of a walk a little later (udfs: up to a few seconds), give it 3 s */
    for (Tries = 0;; Tries++)
    {
        if (DeviceIoControl(Volume, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL))
        {
            Error = ERROR_SUCCESS;
            break;
        }
        Error = GetLastError();
        if (Tries == 12 || (Error != ERROR_ACCESS_DENIED && Error != ERROR_SHARING_VIOLATION))
        {
            break;
        }
        Sleep(250);
    }
    if (Error != ERROR_SUCCESS)
    {
        /* A drive without a file system on it cannot be locked and has no files open */
        if (Error != ERROR_INVALID_FUNCTION && Error != ERROR_NOT_READY && Error != ERROR_UNRECOGNIZED_VOLUME)
        {
            CloseHandle(Volume);
            CloseHandle(Control);
            return (Error == ERROR_ACCESS_DENIED || Error == ERROR_SHARING_VIOLATION) ? ERROR_BUSY : Error;
        }
    }
    else if (!DeviceIoControl(Volume, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL))
    {
        Error = GetLastError();
        DeviceIoControl(Volume, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
        CloseHandle(Volume);
        CloseHandle(Control);
        return Error;
    }

    /* The eject of a drive made by AttachVirtualDisk removes the drive */
    if (!DeviceIoControl(Volume, IOCTL_STORAGE_EJECT_MEDIA, NULL, 0, NULL, 0, &Bytes, NULL))
    {
        Error = GetLastError();
        DeviceIoControl(Volume, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &Bytes, NULL);
        CloseHandle(Volume);
        CloseHandle(Control);
        return Error;
    }

    CloseHandle(Volume);
    CloseHandle(Control);
    OwnerRemove(VirtualDiskHandle);
    WaitForDriveGone(Letter);
    NotifyShell(Letter, SHCNE_DRIVEREMOVED_);
    return ERROR_SUCCESS;
}

DWORD
WINAPI
GetVirtualDiskPhysicalPath(
    _In_ HANDLE VirtualDiskHandle,
    _Inout_ PULONG DiskPathSizeInBytes,
    _Out_writes_bytes_(*DiskPathSizeInBytes) PWSTR DiskPath)
{
    HANDLE Control;
    WCHAR Letter;
    DWORD Error;
    static const WCHAR Prefix[] = L"\\\\.\\";

    if (!IsKnownDisk(VirtualDiskHandle) || DiskPathSizeInBytes == NULL || DiskPath == NULL)
    {
        return ERROR_INVALID_PARAMETER;
    }

    Control = OpenControl();
    if (Control == INVALID_HANDLE_VALUE)
    {
        return ERROR_NOT_READY;
    }
    Error = QueryLetter(Control, VirtualDiskHandle, &Letter);
    CloseHandle(Control);
    if (Error != ERROR_SUCCESS)
    {
        return Error;
    }

    /* \\.\X: */
    if (*DiskPathSizeInBytes < 7 * sizeof(WCHAR))
    {
        *DiskPathSizeInBytes = 7 * sizeof(WCHAR);
        return ERROR_INSUFFICIENT_BUFFER;
    }
    CopyMemory(DiskPath, Prefix, 4 * sizeof(WCHAR));
    DiskPath[4] = Letter;
    DiskPath[5] = L':';
    DiskPath[6] = UNICODE_NULL;
    *DiskPathSizeInBytes = 7 * sizeof(WCHAR);
    return ERROR_SUCCESS;
}

DWORD
WINAPI
GetAllAttachedVirtualDiskPhysicalPaths(
    _Inout_ PULONG PathsBufferSizeInBytes,
    _Out_writes_bytes_opt_(*PathsBufferSizeInBytes) PWSTR PathsBuffer)
{
    HANDLE Control;
    DRIVES_LIST Drives;
    DWORD Bytes, Needed, i;
    PWSTR Out;

    if (PathsBufferSizeInBytes == NULL)
    {
        return ERROR_INVALID_PARAMETER;
    }

    Control = OpenControl();
    if (Control == INVALID_HANDLE_VALUE)
    {
        /* No driver: no virtual disk is attached */
        Drives.Count = 0;
    }
    else
    {
        if (!DeviceIoControl(Control, IOCTL_VCDROM_ENUMERATE_DRIVES, NULL, 0, &Drives, sizeof(Drives), &Bytes, NULL))
        {
            Drives.Count = 0;
        }
        CloseHandle(Control);
    }

    /* A multi-string of \\.\X: entries and the final empty string */
    Needed = (Drives.Count * 7 + 1) * sizeof(WCHAR);
    if (PathsBuffer == NULL || *PathsBufferSizeInBytes < Needed)
    {
        *PathsBufferSizeInBytes = Needed;
        return ERROR_INSUFFICIENT_BUFFER;
    }

    Out = PathsBuffer;
    for (i = 0; i < Drives.Count; i++)
    {
        Out[0] = Out[1] = L'\\';
        Out[2] = L'.';
        Out[3] = L'\\';
        Out[4] = Drives.Drives[i];
        Out[5] = L':';
        Out[6] = UNICODE_NULL;
        Out += 7;
    }
    *Out = UNICODE_NULL;
    *PathsBufferSizeInBytes = Needed;
    return ERROR_SUCCESS;
}

BOOL
WINAPI
DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
    switch (dwReason)
    {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hInstance);
            InitializeCriticalSection(&OwnerLock);
            break;
    }
    return TRUE;
}
