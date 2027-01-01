/*
 * PROJECT:     ReactOS Local Spooler
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Format of Print Job Shadow Files and checks for reading them
 * COPYRIGHT:   Copyright 2015-2018 Colin Finck (colin@reactos.org)
 */

#pragma once

#define SHD_WIN2003_SIGNATURE   0x4968

// Far above what the spooler writes: a DEVMODE is at most 128 KB, the rest are names.
#define MAX_SHADOW_FILE_SIZE    (1024 * 1024)

/**
 * Describes the header of a print job serialized into a shadow file (.SHD)
 * Documented in http://www.undocprint.org/formats/winspool/shd
 * Compatible with Windows Server 2003
 */
typedef struct _SHD_HEADER
{
    DWORD dwSignature;
    DWORD cbHeader;
    WORD wStatus;
    WORD wUnknown1;
    DWORD dwJobID;
    DWORD dwPriority;
    DWORD offUserName;
    DWORD offNotifyName;
    DWORD offDocumentName;
    DWORD offPort;
    DWORD offPrinterName;
    DWORD offDriverName;
    DWORD offDevMode;
    DWORD offPrintProcessor;
    DWORD offDatatype;
    DWORD offPrintProcessorParameters;
    SYSTEMTIME stSubmitted;
    DWORD dwStartTime;
    DWORD dwUntilTime;
    DWORD dwUnknown6;
    DWORD dwTotalPages;
    DWORD cbSecurityDescriptor;
    DWORD offSecurityDescriptor;
    DWORD dwUnknown3;
    DWORD dwUnknown4;
    DWORD dwUnknown5;
    DWORD offMachineName;
    DWORD dwSPLSize;
}
SHD_HEADER, *PSHD_HEADER;

// shadowfile.c
BOOL IsShadowFileComplete(const SHD_HEADER* pShadowFile, DWORD cbFileSize);
HANDLE OpenJobFile(PCWSTR pwszFilePath, DWORD dwDesiredAccess, DWORD dwShareMode);
BOOL IsSpoolFileUsable(PCWSTR pwszFilePath);
HANDLE OpenJobFileForWriting(PCWSTR pwszFilePath);
BOOL ParseShadowFileName(PCWSTR pwszFileName, PDWORD pdwJobID);
