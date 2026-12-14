/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS FS utility tool
 * FILE:            base/applications/cmdutils/fsutil/reparsepoint.c
 * PURPOSE:         FSutil reparse point query and delete
 */

#include "fsutil.h"

#ifndef REPARSE_GUID_DATA_BUFFER_HEADER_SIZE
#define REPARSE_GUID_DATA_BUFFER_HEADER_SIZE 24
#endif
#define REPARSE_HEADER_SIZE 8
#define REPARSE_BUFFER_SIZE (16 * 1024)

#define TAG_IS_MICROSOFT(Tag)   (((Tag) & 0x80000000) != 0)
#define TAG_IS_SURROGATE(Tag)   (((Tag) & 0x20000000) != 0)
#define TAG_IS_DIRECTORY(Tag)   (((Tag) & 0x10000000) != 0)

static const struct { ULONG Tag; const TCHAR * Name; } NamedTags[] =
{
    { 0xC0000004, _T("HSM") },
    { 0x80000007, _T("SIS") },
    { 0x8000000A, _T("DFS") },
    { 0x8000000B, _T("Filter Manager") },
    { 0xA0000003, _T("Mount Point") },
    { 0xA000000C, _T("Symbolic Link") },
};

static
HANDLE
OpenReparseTarget(const TCHAR * Path, DWORD Access)
{
    return CreateFile(Path,
                      Access,
                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                      NULL,
                      OPEN_EXISTING,
                      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                      NULL);
}

static
BOOL
ReadReparse(HANDLE Handle, BYTE * Buffer, DWORD * Size)
{
    return DeviceIoControl(Handle, FSCTL_GET_REPARSE_POINT, NULL, 0, Buffer, REPARSE_BUFFER_SIZE, Size, NULL);
}

static
void
PrintDump(const BYTE * Data, ULONG Length)
{
    ULONG Offset, i;

    for (Offset = 0; Offset < Length; Offset += 16)
    {
        _tprintf(_T("%04lx:  "), Offset);
        for (i = 0; i < 16; ++i)
        {
            if (Offset + i < Length)
            {
                _tprintf(_T("%02x "), Data[Offset + i]);
            }
            else
            {
                _tprintf(_T("   "));
            }
            if (i == 7 || i == 15)
            {
                _tprintf(_T(" "));
            }
        }
        for (i = 0; i < 16 && Offset + i < Length; ++i)
        {
            BYTE c = Data[Offset + i];
            _tprintf(_T("%c"), (c >= 0x20 && c <= 0x7e) ? c : '.');
        }
        _tprintf(_T("\n"));
    }
}

static
void
PrintMountPoint(const BYTE * Data, ULONG Length)
{
    USHORT SubstOffset, SubstLength, PrintOffset, PrintLength;

    if (Length < 8)
    {
        return;
    }

    SubstOffset = *(const USHORT *)(Data + 0);
    SubstLength = *(const USHORT *)(Data + 2);
    PrintOffset = *(const USHORT *)(Data + 4);
    PrintLength = *(const USHORT *)(Data + 6);

    /* The wording of the first two labels is the measured one */
    _tprintf(_T("Substitue Name offset: %u\n"), SubstOffset);
    _tprintf(_T("Substitue Name length: %u\n"), SubstLength);
    _tprintf(_T("Print Name offset:     %u\n"), PrintOffset);
    _tprintf(_T("Print Name Length:     %u\n"), PrintLength);

    if ((ULONG)8 + SubstOffset + SubstLength <= Length)
    {
        _tprintf(_T("Substitute Name:       %.*ls\n"), SubstLength / 2, (const WCHAR *)(Data + 8 + SubstOffset));
    }
    if (PrintLength != 0 && (ULONG)8 + PrintOffset + PrintLength <= Length)
    {
        _tprintf(_T("Print Name:            %.*ls\n"), PrintLength / 2, (const WCHAR *)(Data + 8 + PrintOffset));
    }
}

int
ReparsepointQueryMain(int argc, const TCHAR *argv[])
{
    HANDLE Handle;
    BYTE * Buffer;
    DWORD Size, Error, i;
    ULONG Tag, HeaderSize, DataLength;
    TCHAR Padded[16];

    if (argc != 2)
    {
        _tprintf(_T("Usage : fsutil reparsePoint query <filename>\n"));
        _tprintf(_T("   Eg : fsutil reparsePoint query C:\\Server\n"));
        return (argc < 2) ? 0 : 1;
    }

    Handle = OpenReparseTarget(argv[1], GENERIC_READ);
    if (Handle == INVALID_HANDLE_VALUE)
    {
        return PrintErrorMessage(GetLastError()) != 0;
    }

    Buffer = HeapAlloc(GetProcessHeap(), 0, REPARSE_BUFFER_SIZE);
    if (Buffer == NULL)
    {
        CloseHandle(Handle);
        PrintErrorMessage(ERROR_NOT_ENOUGH_MEMORY);
        return 1;
    }

    if (!ReadReparse(Handle, Buffer, &Size))
    {
        Error = GetLastError();
        CloseHandle(Handle);
        HeapFree(GetProcessHeap(), 0, Buffer);
        PrintErrorMessage(Error);
        return 1;
    }
    CloseHandle(Handle);

    Tag = *(ULONG *)Buffer;
    DataLength = *(USHORT *)(Buffer + 4);
    HeaderSize = TAG_IS_MICROSOFT(Tag) ? REPARSE_HEADER_SIZE : REPARSE_GUID_DATA_BUFFER_HEADER_SIZE;
    if (Size < HeaderSize)
    {
        HeaderSize = Size;
    }
    if (HeaderSize + DataLength > Size)
    {
        DataLength = Size - HeaderSize;
    }

    _tprintf(_T("Reparse Tag Value : 0x%08lx\n"), Tag);
    if (TAG_IS_MICROSOFT(Tag))
    {
        _tprintf(_T("Tag value: Microsoft\n"));
    }
    if (TAG_IS_SURROGATE(Tag))
    {
        _tprintf(_T("Tag value: Name Surrogate\n"));
    }
    if (TAG_IS_DIRECTORY(Tag))
    {
        _tprintf(_T("Tag value: Directory\n"));
    }
    for (i = 0; i < RTL_NUMBER_OF(NamedTags); ++i)
    {
        if (NamedTags[i].Tag == Tag)
        {
            _tprintf(_T("Tag value: %s\n"), NamedTags[i].Name);
        }
    }
    if (!TAG_IS_MICROSOFT(Tag) && Size >= REPARSE_GUID_DATA_BUFFER_HEADER_SIZE)
    {
        const GUID * Guid = (const GUID *)(Buffer + REPARSE_HEADER_SIZE);

        _tprintf(_T("GUID : {%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}\n"),
                 Guid->Data1, Guid->Data2, Guid->Data3,
                 Guid->Data4[0], Guid->Data4[1], Guid->Data4[2], Guid->Data4[3],
                 Guid->Data4[4], Guid->Data4[5], Guid->Data4[6], Guid->Data4[7]);
    }

    if (Tag == IO_REPARSE_TAG_MOUNT_POINT)
    {
        PrintMountPoint(Buffer + HeaderSize, DataLength);
    }

    /* The length is left-aligned in a field of 10 characters */
    _sntprintf(Padded, RTL_NUMBER_OF(Padded), _T("0x%lx"), DataLength);
    _tprintf(_T("\nReparse Data Length: %-10s\n"), Padded);
    if (DataLength != 0)
    {
        _tprintf(_T("Reparse Data:\n"));
        PrintDump(Buffer + HeaderSize, DataLength);
    }

    HeapFree(GetProcessHeap(), 0, Buffer);
    return 0;
}

int
ReparsepointDeleteMain(int argc, const TCHAR *argv[])
{
    HANDLE Handle;
    BYTE * Buffer;
    BYTE Request[REPARSE_GUID_DATA_BUFFER_HEADER_SIZE];
    DWORD Size, Error, RequestSize;
    ULONG Tag;

    if (argc != 2)
    {
        _tprintf(_T("Usage : fsutil reparsePoint delete <filename>\n"));
        _tprintf(_T("   Eg : fsutil reparsePoint delete C:\\Server\n"));
        return (argc < 2) ? 0 : 1;
    }

    Handle = OpenReparseTarget(argv[1], GENERIC_READ | GENERIC_WRITE);
    if (Handle == INVALID_HANDLE_VALUE)
    {
        return PrintErrorMessage(GetLastError()) != 0;
    }

    Buffer = HeapAlloc(GetProcessHeap(), 0, REPARSE_BUFFER_SIZE);
    if (Buffer == NULL)
    {
        CloseHandle(Handle);
        PrintErrorMessage(ERROR_NOT_ENOUGH_MEMORY);
        return 1;
    }

    /* The tag (and for other vendors the GUID) of the point to delete must be given back */
    if (!ReadReparse(Handle, Buffer, &Size))
    {
        Error = GetLastError();
        CloseHandle(Handle);
        HeapFree(GetProcessHeap(), 0, Buffer);
        PrintErrorMessage(Error);
        return 1;
    }

    Tag = *(ULONG *)Buffer;
    RtlZeroMemory(Request, sizeof(Request));
    RequestSize = REPARSE_HEADER_SIZE;
    *(ULONG *)Request = Tag;
    if (!TAG_IS_MICROSOFT(Tag) && Size >= REPARSE_GUID_DATA_BUFFER_HEADER_SIZE)
    {
        RtlCopyMemory(Request + REPARSE_HEADER_SIZE, Buffer + REPARSE_HEADER_SIZE, 16);
        RequestSize = REPARSE_GUID_DATA_BUFFER_HEADER_SIZE;
    }
    HeapFree(GetProcessHeap(), 0, Buffer);

    if (!DeviceIoControl(Handle, FSCTL_DELETE_REPARSE_POINT, Request, RequestSize, NULL, 0, &Size, NULL))
    {
        Error = GetLastError();
        CloseHandle(Handle);
        PrintErrorMessage(Error);
        return 1;
    }

    CloseHandle(Handle);
    return 0;
}
