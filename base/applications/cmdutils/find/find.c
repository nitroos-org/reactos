/*
 * PROJECT:     ReactOS Find Command
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Prints all lines of a file that contain a string.
 * COPYRIGHT:   Copyright 1994-2002 Jim Hall (jhall@freedos.org)
 *              Copyright 2019 Paweł Cholewa (DaMcpg@protonmail.com)
 *              Copyright 2019 Hermes Belusca-Maito
 */

#include <stdio.h>
#include <stdlib.h>

#include <windef.h>
#include <winbase.h>
#include <winnls.h>

#include <conutils.h>
#include <strsafe.h>

#include "resource.h"

#define FIND_LINE_BUFFER_SIZE 4096

static BOOL bInvertSearch = FALSE;
static BOOL bCountLines = FALSE;
static BOOL bDisplayLineNumbers = FALSE;
static BOOL bIgnoreCase = FALSE;
static BOOL bDoNotSkipOfflineFiles = FALSE;

/**
 * @name StrStrCase
 * @implemented
 *
 * Locates a substring inside a NULL-terminated wide string.
 *
 * @param[in] pszStr
 *     The NULL-terminated string to be scanned.
 *
 * @param[in] pszSearch
 *     The NULL-terminated string to search for.
 *
 * @param[in] bIgnoreCase
 *     TRUE if case has to be ignored, FALSE otherwise.
 *
 * @return
 *     Returns a pointer to the first occurrence of pszSearch in pszStr,
 *     or NULL if pszSearch does not appear in pszStr. A string of zero
 *     length is never found, as in Windows' FIND.
 */
static PWSTR
StrStrCase(
    IN PCWSTR pszStr,
    IN PCWSTR pszSearch,
    IN BOOL bIgnoreCase)
{
    if (*pszSearch == UNICODE_NULL)
        return NULL;

    if (bIgnoreCase)
    {
        LCID LocaleId;
        UINT cch1, cch2;
        UINT i;

        LocaleId = GetThreadLocale();

        cch1 = (UINT)wcslen(pszStr);
        cch2 = (UINT)wcslen(pszSearch);

        if (cch2 > cch1)
            return NULL;

        for (i = 0; i <= cch1 - cch2; ++i)
        {
            if (CompareStringW(LocaleId /* LOCALE_SYSTEM_DEFAULT */,
                               NORM_IGNORECASE /* | NORM_LINGUISTIC_CASING */,
                               pszStr + i, cch2, pszSearch, cch2) == CSTR_EQUAL)
            {
                return (PWSTR)(pszStr + i);
            }
        }
        return NULL;
    }
    else
    {
        return wcsstr(pszStr, pszSearch);
    }
}

/*
 * A UTF-16 little-endian input (a byte order mark, or text that looks like it)
 * is converted to the console code page, as Windows' FIND does, and its lines
 * end in CR LF however they ended in the file. Only a disk file is looked at:
 * a pipe is read as before. A big-endian input is not recognized.
 */
#define UTF16_PROBE_SIZE 4096

typedef struct _LINESRC
{
    FILE* fp;           /* The C stream for the 8-bit case, otherwise NULL */
    HANDLE hFile;       /* The handle for the UTF-16 case */
    BYTE bRaw[8192];
    DWORD dwRawLen;
    DWORD dwRawPos;
    BOOL bEof;
    BOOL bHavePending;
    WCHAR wcPending;
} LINESRC;

static BOOL
ProbeUtf16(
    IN HANDLE hFile)
{
    BYTE bProbe[UTF16_PROBE_SIZE];
    DWORD dwRead = 0;
    LARGE_INTEGER liStart, liZero;
    BOOL bResult = FALSE;
    BOOL bMark = FALSE;

    if ((GetFileType(hFile) & ~FILE_TYPE_REMOTE) != FILE_TYPE_DISK)
        return FALSE;

    liZero.QuadPart = 0;
    if (!SetFilePointerEx(hFile, liZero, &liStart, FILE_CURRENT))
        return FALSE;

    if (ReadFile(hFile, bProbe, sizeof(bProbe), &dwRead, NULL) && dwRead >= 2)
    {
        if (bProbe[0] == 0xFF && bProbe[1] == 0xFE)
        {
            bResult = bMark = TRUE;
        }
        else
        {
            INT iFlags = IS_TEXT_UNICODE_UNICODE_MASK;

            bResult = IsTextUnicode(bProbe, dwRead & ~1, &iFlags) &&
                      (iFlags & IS_TEXT_UNICODE_UNICODE_MASK);
        }
    }

    /* Continue after the mark if there is one, otherwise from where we started */
    if (bMark)
        liStart.QuadPart += 2;
    SetFilePointerEx(hFile, liStart, NULL, FILE_BEGIN);
    return bResult;
}

static BOOL
SrcGetWchar(
    IN OUT LINESRC* pSrc,
    OUT PWCHAR pwc)
{
    if (pSrc->bHavePending)
    {
        pSrc->bHavePending = FALSE;
        *pwc = pSrc->wcPending;
        return TRUE;
    }

    if (pSrc->dwRawPos + 2 > pSrc->dwRawLen)
    {
        DWORD dwKeep = pSrc->dwRawLen - pSrc->dwRawPos;
        DWORD dwRead = 0;

        if (pSrc->bEof)
            return FALSE;
        if (dwKeep)
            pSrc->bRaw[0] = pSrc->bRaw[pSrc->dwRawPos];
        pSrc->dwRawPos = 0;
        pSrc->dwRawLen = dwKeep;
        if (!ReadFile(pSrc->hFile, pSrc->bRaw + dwKeep, sizeof(pSrc->bRaw) - dwKeep, &dwRead, NULL) ||
            dwRead == 0)
        {
            pSrc->bEof = TRUE;
            return FALSE;
        }
        pSrc->dwRawLen += dwRead;
        if (pSrc->dwRawLen < 2)
            return SrcGetWchar(pSrc, pwc);
    }

    *pwc = (WCHAR)(pSrc->bRaw[pSrc->dwRawPos] | (pSrc->bRaw[pSrc->dwRawPos + 1] << 8));
    pSrc->dwRawPos += 2;
    return TRUE;
}

/* Reads the next line, ended by a line feed whatever the file has (CR LF is one), like fgetws() */
static BOOL
SrcGetLine(
    IN OUT LINESRC* pSrc,
    OUT PWSTR pszBuffer,
    IN SIZE_T cchBuffer)
{
    SIZE_T n = 0;
    WCHAR wc;

    if (pSrc->fp)
    {
        /* An 8-bit line goes through as it is: it is read in the code page the output is written in,
         * so that it comes out with the same bytes (Windows' FIND does not convert it) */
        CHAR szLine[FIND_LINE_BUFFER_SIZE];
        UINT uCodePage = GetConsoleOutputCP();

        if (uCodePage == 0)
            uCodePage = GetOEMCP();
        if (fgets(szLine, (int)(cchBuffer < sizeof(szLine) ? cchBuffer : sizeof(szLine)), pSrc->fp) == NULL)
            return FALSE;
        if (MultiByteToWideChar(uCodePage, 0, szLine, -1, pszBuffer, (int)cchBuffer) == 0)
        {
            /* Unmappable: fall back to the bytes themselves */
            SIZE_T k;

            for (k = 0; szLine[k] && k + 1 < cchBuffer; k++)
                pszBuffer[k] = (UCHAR)szLine[k];
            pszBuffer[k] = UNICODE_NULL;
        }
        return TRUE;
    }

    while (n + 2 < cchBuffer)
    {
        if (!SrcGetWchar(pSrc, &wc))
        {
            if (n == 0)
                return FALSE;
            /* An unterminated last line gets its line end */
            pszBuffer[n++] = L'\n';
            break;
        }
        if (wc == L'\r')
        {
            WCHAR wcNext;

            if (SrcGetWchar(pSrc, &wcNext))
            {
                if (wcNext == L'\n')
                {
                    pszBuffer[n++] = L'\n';
                    break;
                }
                pSrc->bHavePending = TRUE;
                pSrc->wcPending = wcNext;
            }
        }
        pszBuffer[n++] = wc;
        if (wc == L'\n')
            break;
    }
    pszBuffer[n] = UNICODE_NULL;
    return TRUE;
}

/**
 * @name FindString
 * @implemented
 *
 * Prints all lines of the stream that contain a string.
 *
 * @param[in,out] pSrc
 *     The source to read lines from.
 *
 * @param[in] pszFilePath
 *     The file name to print out. Can be NULL.
 *
 * @param[in] pszSearchString
 *     The NULL-terminated string to search for.
 *
 * @return
 *     0 if the string was found at least once, 1 otherwise.
 */
static int
FindString(
    IN OUT LINESRC* pSrc,
    IN PCWSTR pszFilePath OPTIONAL,
    IN PCWSTR pszSearchString)
{
    LONG lLineCount = 0;
    LONG lLineNumber = 0;
    BOOL bSubstringFound;
    int iReturnValue = 1;
    WCHAR szLineBuffer[FIND_LINE_BUFFER_SIZE];

    if (pszFilePath != NULL)
    {
        /* Print the file's header */
        ConPrintf(StdOut, L"\n---------- %s%s",
                  pszFilePath, bCountLines ? L": " : L"\n");
    }

    /* Loop through every line in the file */
    // FIXME: What if the string we search for crosses the boundary of our szLineBuffer ?
    while (SrcGetLine(pSrc, szLineBuffer, _countof(szLineBuffer)))
    {
        ++lLineNumber;

        bSubstringFound = (StrStrCase(szLineBuffer, pszSearchString, bIgnoreCase) != NULL);

        /* Check if this line can be counted */
        if (bSubstringFound != bInvertSearch)
        {
            iReturnValue = 0;

            if (bCountLines)
            {
                ++lLineCount;
            }
            else
            {
                /* Display the line number if needed */
                if (bDisplayLineNumbers)
                {
                    ConPrintf(StdOut, L"[%ld]", lLineNumber);
                }
                ConPrintf(StdOut, L"%s", szLineBuffer);
            }
        }
    }

    if (bCountLines)
    {
        /* Print the matching line count */
        ConPrintf(StdOut, L"%ld\n", lLineCount);
    }
#if 0
    else if (pszFilePath != NULL && iReturnValue == 0)
    {
        /* Print a newline for formatting */
        ConPrintf(StdOut, L"\n");
    }
#endif

    return iReturnValue;
}

int wmain(int argc, WCHAR* argv[])
{
    int i;
    int iReturnValue = 2;
    int iSearchedStringIndex = -1;
    BOOL bFoundFileParameter = FALSE;
    HANDLE hFindFile;
    WIN32_FIND_DATAW FindData;
    FILE* pOpenedFile;
    HANDLE hUtf16;
    LINESRC Src;
    PWCHAR ptr;
    WCHAR szFullFilePath[MAX_PATH];

    /* Initialize the Console Standard Streams */
    ConInitStdStreams();

    if (argc == 1)
    {
        /* If no argument were provided by the user, display program usage and exit */
        ConResPuts(StdOut, IDS_USAGE);
        return 0;
    }

    /* Parse the command line arguments */
    for (i = 1; i < argc; ++i)
    {
        /* Check if this argument contains a switch */
        if (wcslen(argv[i]) == 2 && argv[i][0] == L'/')
        {
            switch (towupper(argv[i][1]))
            {
                case L'?':
                    ConResPuts(StdOut, IDS_USAGE);
                    return 0;
                case L'V':
                    bInvertSearch = TRUE;
                    break;
                case L'C':
                    bCountLines = TRUE;
                    break;
                case L'N':
                    bDisplayLineNumbers = TRUE;
                    break;
                case L'I':
                    bIgnoreCase = TRUE;
                    break;
                default:
                    /* Report invalid switch error */
                    ConResPuts(StdErr, IDS_INVALID_SWITCH);
                    return 2;
            }
        }
        else if (wcslen(argv[i]) > 2 && argv[i][0] == L'/')
        {
            /* Check if this parameter is /OFF or /OFFLINE */
            if (_wcsicmp(argv[i], L"/off") == 0 || _wcsicmp(argv[i], L"/offline") == 0)
            {
                bDoNotSkipOfflineFiles = TRUE;
            }
            else
            {
                /* Report invalid switch error */
                ConResPuts(StdErr, IDS_INVALID_SWITCH);
                return 2;
            }
        }
        else
        {
            if (iSearchedStringIndex == -1)
            {
                iSearchedStringIndex = i;
            }
            else
            {
                /* There's a file specified in the parameters, no need to read from stdin */
                bFoundFileParameter = TRUE;
            }
        }
    }

    if (iSearchedStringIndex == -1)
    {
        /* User didn't provide the string to search for, display program usage and exit */
        ConResPuts(StdErr, IDS_USAGE);
        return 2;
    }

    if (bFoundFileParameter)
    {
        /* After the command line arguments were parsed, iterate through them again to get the filenames */
        for (i = 1; i < argc; ++i)
        {
            /* If the value is a switch or the searched string, continue */
            if ((wcslen(argv[i]) > 0 && argv[i][0] == L'/') || i == iSearchedStringIndex)
            {
                continue;
            }

            hFindFile = FindFirstFileW(argv[i], &FindData);
            if (hFindFile == INVALID_HANDLE_VALUE)
            {
                ConResPrintf(StdErr, IDS_NO_SUCH_FILE, argv[i]);
                continue;
            }

            do
            {
                /* Check if the file contains offline attribute and should be skipped */
                if ((FindData.dwFileAttributes & FILE_ATTRIBUTE_OFFLINE) && !bDoNotSkipOfflineFiles)
                {
                    continue;
                }

                /* Skip directory */
                // FIXME: Implement recursivity?
                if (FindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                {
                    continue;
                }

                /*
                 * Build the full file path from the file specification pattern.
                 *
                 * Note that we could use GetFullPathName() instead, however
                 * we want to keep compatibility with Windows' find.exe utility
                 * that does not use this function as it keeps the file name
                 * directly based on the pattern.
                 */
                ptr = wcsrchr(argv[i], L'\\');    // Check for last directory.
                if (!ptr)
                    ptr = wcsrchr(argv[i], L':'); // Check for drive.
                if (ptr)
                {
                    /* The pattern contains a drive or directory part: keep it and concatenate the full file name */
                    StringCchCopyNW(szFullFilePath, _countof(szFullFilePath),
                                    argv[i], ptr + 1 - argv[i]);
                    StringCchCatW(szFullFilePath, _countof(szFullFilePath),
                                  FindData.cFileName);
                }
                else
                {
                    /* The pattern does not contain any drive or directory part: just copy the full file name */
                    StringCchCopyW(szFullFilePath, _countof(szFullFilePath),
                                   FindData.cFileName);
                }

                RtlZeroMemory(&Src, sizeof(Src));
                hUtf16 = CreateFileW(szFullFilePath, GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                if (hUtf16 != INVALID_HANDLE_VALUE && ProbeUtf16(hUtf16))
                {
                    Src.hFile = hUtf16;
                    pOpenedFile = NULL;
                }
                else
                {
                    if (hUtf16 != INVALID_HANDLE_VALUE)
                        CloseHandle(hUtf16);
                    hUtf16 = INVALID_HANDLE_VALUE;

                    // FIXME: Windows' find.exe supports searching inside binary files.
                    pOpenedFile = _wfopen(szFullFilePath, L"r");
                    if (pOpenedFile == NULL)
                    {
                        ConResPrintf(StdErr, IDS_CANNOT_OPEN, szFullFilePath);
                        continue;
                    }
                    Src.fp = pOpenedFile;
                }

                /* NOTE: Convert the file path to uppercase for formatting */
                if (FindString(&Src, _wcsupr(szFullFilePath), argv[iSearchedStringIndex]) == 0)
                {
                    iReturnValue = 0;
                }
                else if (iReturnValue != 0)
                {
                    iReturnValue = 1;
                }

                if (pOpenedFile)
                    fclose(pOpenedFile);
                if (hUtf16 != INVALID_HANDLE_VALUE)
                    CloseHandle(hUtf16);
            } while (FindNextFileW(hFindFile, &FindData));

            FindClose(hFindFile);
        }
    }
    else
    {
        RtlZeroMemory(&Src, sizeof(Src));
        if (ProbeUtf16(GetStdHandle(STD_INPUT_HANDLE)))
            Src.hFile = GetStdHandle(STD_INPUT_HANDLE);
        else
            Src.fp = stdin;
        iReturnValue = FindString(&Src, NULL, argv[iSearchedStringIndex]);
    }

    return iReturnValue;
}
