/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the lengths of the DVD key requests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winioctl.h>
#include <ntddcdvd.h>

/* The driver's transfer buffer has at most 64 KB, and the header of the command data has four bytes */
#define MAX_BUFFER (64 * 1024)

static DWORD SendKey(HANDLE Device, PDVD_COPY_PROTECT_KEY Key, DWORD KeyLength, DWORD BufferLength)
{
    DWORD Returned;

    ZeroMemory(Key, sizeof(*Key));
    Key->KeyLength = KeyLength;
    Key->KeyType = DvdChallengeKey;
    SetLastError(ERROR_SUCCESS);
    if (DeviceIoControl(Device, IOCTL_DVD_SEND_KEY, Key, BufferLength, NULL, 0, &Returned, NULL))
        return ERROR_SUCCESS;
    return GetLastError();
}

START_TEST(DvdKeyRequests)
{
    static const DWORD TooLong[] = { MAX_BUFFER - 4 + 1, MAX_BUFFER - 1, MAX_BUFFER, MAX_BUFFER + 1, 4 * MAX_BUFFER };
    const DWORD Header = sizeof(DVD_COPY_PROTECT_KEY);
    PDVD_COPY_PROTECT_KEY Key;
    WCHAR Name[] = L"\\\\.\\CdRom0";
    DWORD Error, Returned, i, Count = 0;
    HANDLE Device;

    Key = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Header + 4 * MAX_BUFFER);
    ok(Key != NULL, "out of memory\n");
    if (!Key)
        return;

    for (Name[9] = L'0'; Name[9] <= L'9'; Name[9]++)
    {
        Device = CreateFileW(Name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (Device == INVALID_HANDLE_VALUE)
            continue;
        Count++;

        /* A key of the usual length goes to the drive. Without a session the drive may refuse it, but not for its length */
        Error = SendKey(Device, Key, DVD_CHALLENGE_KEY_LENGTH, DVD_CHALLENGE_KEY_LENGTH);
        trace("%ls: key of the usual length: error %lu\n", Name, Error);
        ok(Error != ERROR_INVALID_PARAMETER, "%ls: error %lu\n", Name, Error);

        /* The length in the header must be the one of the buffer */
        Error = SendKey(Device, Key, DVD_CHALLENGE_KEY_LENGTH, DVD_CHALLENGE_KEY_LENGTH + 4);
        ok(Error == ERROR_INVALID_PARAMETER, "%ls: error %lu\n", Name, Error);
        Error = SendKey(Device, Key, DVD_CHALLENGE_KEY_LENGTH + 4, DVD_CHALLENGE_KEY_LENGTH);
        ok(Error == ERROR_INVALID_PARAMETER, "%ls: error %lu\n", Name, Error);

        /* Keys that do not fit the transfer buffer behind the header */
        for (i = 0; i < _countof(TooLong); i++)
        {
            Error = SendKey(Device, Key, Header + TooLong[i], Header + TooLong[i]);
            ok(Error == ERROR_INVALID_PARAMETER, "%ls: %lu bytes: error %lu\n", Name, TooLong[i], Error);
        }

        /* The device still answers */
        Error = SendKey(Device, Key, DVD_CHALLENGE_KEY_LENGTH, DVD_CHALLENGE_KEY_LENGTH);
        ok(Error != ERROR_INVALID_PARAMETER, "%ls: error %lu\n", Name, Error);
        ok(DeviceIoControl(Device, IOCTL_STORAGE_CHECK_VERIFY2, NULL, 0, NULL, 0, &Returned, NULL) ||
           GetLastError() == ERROR_NOT_READY || GetLastError() == ERROR_MEDIA_CHANGED,
           "%ls: error %lu\n", Name, GetLastError());
        CloseHandle(Device);
    }
    if (!Count)
        skip("no CD-ROM drive\n");
    HeapFree(GetProcessHeap(), 0, Key);
}
