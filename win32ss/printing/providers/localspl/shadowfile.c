/*
 * PROJECT:     ReactOS Local Spooler
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Checks for reading Print Job files from the job directory
 * COPYRIGHT:   Copyright 2027 Tomas Srnka (tomas.srnka@gmail.com)
 */

// This file only depends on the Win32 headers, so that the API tests can build it as well.
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>

#include "shadowfile.h"

// The smallest DEVMODEW: everything up to and including dmDriverExtra.
#define MIN_DEVMODE_SIZE    FIELD_OFFSET(DEVMODEW, dmFields)

static BOOL
_IsString(const SHD_HEADER* pShadowFile, DWORD cbFileSize, DWORD dwOffset, BOOL bOptional)
{
    const BYTE* pBytes = (const BYTE*)pShadowFile;

    if (!dwOffset)
        return bOptional;

    if (dwOffset < sizeof(SHD_HEADER) || dwOffset >= cbFileSize)
        return FALSE;

    // The string has to be terminated within the file. Its offset doesn't need to be even,
    // because it may follow a DEVMODE with an odd number of driver bytes.
    for (; cbFileSize - dwOffset >= sizeof(WCHAR); dwOffset += sizeof(WCHAR))
    {
        if (!pBytes[dwOffset] && !pBytes[dwOffset + 1])
            return TRUE;
    }

    return FALSE;
}

static BOOL
_IsDevMode(const SHD_HEADER* pShadowFile, DWORD cbFileSize, DWORD dwOffset)
{
    const BYTE* pDevMode = (const BYTE*)pShadowFile + dwOffset;
    WORD dmSize;
    WORD dmDriverExtra;

    if (dwOffset < sizeof(SHD_HEADER) || dwOffset > cbFileSize || cbFileSize - dwOffset < MIN_DEVMODE_SIZE)
        return FALSE;

    CopyMemory(&dmSize, pDevMode + FIELD_OFFSET(DEVMODEW, dmSize), sizeof(WORD));
    CopyMemory(&dmDriverExtra, pDevMode + FIELD_OFFSET(DEVMODEW, dmDriverExtra), sizeof(WORD));

    return dmSize >= MIN_DEVMODE_SIZE && (DWORD)dmSize + dmDriverExtra <= cbFileSize - dwOffset;
}

/**
 * @name IsShadowFileComplete
 *
 * Checks that everything the header of a Shadow File refers to is inside the file.
 *
 * @param pShadowFile
 * The contents of the file.
 *
 * @param cbFileSize
 * Size of the file in bytes.
 *
 * @return
 * TRUE if all offsets, lengths and string ends are inside the file.
 */
BOOL
IsShadowFileComplete(const SHD_HEADER* pShadowFile, DWORD cbFileSize)
{
    if (cbFileSize < sizeof(SHD_HEADER) || cbFileSize > MAX_SHADOW_FILE_SIZE)
        return FALSE;

    if (pShadowFile->dwSignature != SHD_WIN2003_SIGNATURE || pShadowFile->cbHeader != sizeof(SHD_HEADER))
        return FALSE;

    if (pShadowFile->offSecurityDescriptor || pShadowFile->cbSecurityDescriptor)
    {
        if (pShadowFile->offSecurityDescriptor < sizeof(SHD_HEADER) ||
            pShadowFile->offSecurityDescriptor > cbFileSize ||
            pShadowFile->cbSecurityDescriptor > cbFileSize - pShadowFile->offSecurityDescriptor)
        {
            return FALSE;
        }
    }

    return _IsDevMode(pShadowFile, cbFileSize, pShadowFile->offDevMode) &&
           _IsString(pShadowFile, cbFileSize, pShadowFile->offPrinterName, FALSE) &&
           _IsString(pShadowFile, cbFileSize, pShadowFile->offPrintProcessor, FALSE) &&
           _IsString(pShadowFile, cbFileSize, pShadowFile->offDatatype, FALSE) &&
           _IsString(pShadowFile, cbFileSize, pShadowFile->offMachineName, FALSE) &&
           _IsString(pShadowFile, cbFileSize, pShadowFile->offDocumentName, TRUE) &&
           _IsString(pShadowFile, cbFileSize, pShadowFile->offNotifyName, TRUE) &&
           _IsString(pShadowFile, cbFileSize, pShadowFile->offPrintProcessorParameters, TRUE) &&
           _IsString(pShadowFile, cbFileSize, pShadowFile->offUserName, TRUE) &&
           _IsString(pShadowFile, cbFileSize, pShadowFile->offDriverName, TRUE) &&
           _IsString(pShadowFile, cbFileSize, pShadowFile->offPort, TRUE);
}

/**
 * @name ParseShadowFileName
 *
 * Gets the Job ID of a Shadow File from its name. Only the names the spooler itself gives are taken:
 * five digits that are not all zero, and ".SHD".
 */
BOOL
ParseShadowFileName(PCWSTR pwszFileName, PDWORD pdwJobID)
{
    DWORD dwJobID = 0;
    DWORD i;

    for (i = 0; i < 5; i++)
    {
        if (pwszFileName[i] < L'0' || pwszFileName[i] > L'9')
            return FALSE;

        dwJobID = dwJobID * 10 + (pwszFileName[i] - L'0');
    }

    if (!dwJobID || pwszFileName[5] != L'.' ||
        (pwszFileName[6] | 0x20) != L's' || (pwszFileName[7] | 0x20) != L'h' || (pwszFileName[8] | 0x20) != L'd' ||
        pwszFileName[9])
    {
        return FALSE;
    }

    *pdwJobID = dwJobID;
    return TRUE;
}

// Keeps the handle if it is one of a plain file with a single name, closes it otherwise.
static HANDLE
_KeepPlainFile(HANDLE hFile)
{
    BY_HANDLE_FILE_INFORMATION Information;
    DWORD dwErrorCode;

    if (hFile == INVALID_HANDLE_VALUE)
        return INVALID_HANDLE_VALUE;

    if (GetFileType(hFile) != FILE_TYPE_DISK)
        dwErrorCode = ERROR_INVALID_DATA;
    else if (!GetFileInformationByHandle(hFile, &Information))
        dwErrorCode = GetLastError();
    else if (Information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT) ||
             Information.nNumberOfLinks != 1)
        dwErrorCode = ERROR_INVALID_DATA;
    else
        return hFile;

    CloseHandle(hFile);
    SetLastError(dwErrorCode);
    return INVALID_HANDLE_VALUE;
}

/**
 * @name OpenJobFile
 *
 * Opens an existing file of the job directory if it is a plain file with a single name.
 *
 * @return
 * A file handle, or INVALID_HANDLE_VALUE with the last error set.
 */
HANDLE
OpenJobFile(PCWSTR pwszFilePath, DWORD dwDesiredAccess, DWORD dwShareMode)
{
    return _KeepPlainFile(CreateFileW(pwszFilePath, dwDesiredAccess, dwShareMode, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL));
}

/**
 * @name OpenJobFileForWriting
 *
 * Opens a file of the job directory to write it anew, or creates it. An existing file is emptied
 * only after it is known to be a plain file with a single name.
 *
 * @return
 * A file handle, or INVALID_HANDLE_VALUE with the last error set.
 */
HANDLE
OpenJobFileForWriting(PCWSTR pwszFilePath)
{
    DWORD dwErrorCode;
    HANDLE hFile;

    hFile = _KeepPlainFile(CreateFileW(pwszFilePath, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, NULL));
    if (hFile == INVALID_HANDLE_VALUE || SetEndOfFile(hFile))
        return hFile;

    dwErrorCode = GetLastError();
    CloseHandle(hFile);
    SetLastError(dwErrorCode);
    return INVALID_HANDLE_VALUE;
}

/**
 * @name IsSpoolFileUsable
 *
 * Checks the Spool File belonging to a Shadow File. A job without a Spool File is accepted.
 */
BOOL
IsSpoolFileUsable(PCWSTR pwszFilePath)
{
    HANDLE hFile;

    hFile = OpenJobFile(pwszFilePath, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    if (hFile == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND;

    CloseHandle(hFile);
    return TRUE;
}
