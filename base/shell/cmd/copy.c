/*
 *  COPY.C -- copy internal command.
 *
 *
 *  History:
 *
 *    01-Aug-98 (Rob Lake z63rrl@morgan.ucs.mun.ca)
 *        started
 *
 *    13-Aug-1998 (John P. Price)
 *        fixed memory leak problem in copy function.
 *        fixed copy function so it would work with wildcards in the source
 *
 *    13-Dec-1998 (Eric Kohl)
 *        Added COPY command to CMD.
 *
 *    26-Jan-1998 (Eric Kohl)
 *        Replaced CRT io functions by Win32 io functions.
 *
 *    27-Oct-1998 (Eric Kohl)
 *        Disabled prompting when used in batch mode.
 *
 *    03-Apr-2005 (Magnus Olsen <magnus@greatlord.com>)
 *        Remove all hardcode string to En.rc
 *
 *    13-Jul-2005 (Brandon Turner <turnerb7@msu.edu>)
 *        Rewrite to clean up copy and support wildcard.
 *
 *    20-Jul-2005 (Brandon Turner <turnerb7@msu.edu>)
 *        Add touch syntax.  "copy arp.exe+,,"
 *        Copy command is now completed.
 */

#include "precomp.h"

#ifdef INCLUDE_CMD_COPY

enum
{
    COPY_ASCII       = 0x001,   /* /A  */
    COPY_DECRYPT     = 0x004,   /* /D  */
    COPY_VERIFY      = 0x008,   /* /V  : Dummy, Never will be Implemented */
    COPY_SHORTNAME   = 0x010,   /* /N  : Dummy, Never will be Implemented */
    COPY_NO_PROMPT   = 0x020,   /* /Y  */
    COPY_PROMPT      = 0x040,   /* /-Y */
    COPY_RESTART     = 0x080,   /* /Z  */
    COPY_BINARY      = 0x100,   /* /B  */
    COPY_NO_EOF      = 0x200,   /* internal: copy() does not append a Ctrl+Z (a joined copy gets one at the very end) */
    COPY_JOINED      = 0x400,   /* internal: the copy is a part of a joined copy */
};

static DWORD CALLBACK
CopyProgress(
    LARGE_INTEGER TotalFileSize,
    LARGE_INTEGER TotalBytesTransferred,
    LARGE_INTEGER StreamSize,
    LARGE_INTEGER StreamBytesTransferred,
    DWORD dwStreamNumber,
    DWORD dwCallbackReason,
    HANDLE hSourceFile,
    HANDLE hDestinationFile,
    LPVOID lpData)
{
    /* Ctrl+C or Ctrl+Break, as for the loop of reads and writes */
    return CheckCtrlBreak (BREAK_INPUT) ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
}

/* Whether two names are the same file, by the volume and the index of the file, not by how they are spelled */
static BOOL
IsSameFile(LPCTSTR pszFirst, LPCTSTR pszSecond)
{
    BY_HANDLE_FILE_INFORMATION First, Second;
    HANDLE hFirst, hSecond;
    BOOL bSame = FALSE;

    hFirst = CreateFile (pszFirst, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                         OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (hFirst == INVALID_HANDLE_VALUE)
        return FALSE;

    hSecond = CreateFile (pszSecond, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                          OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (hSecond != INVALID_HANDLE_VALUE)
    {
        if (GetFileInformationByHandle (hFirst, &First) && GetFileInformationByHandle (hSecond, &Second) &&
            First.dwVolumeSerialNumber == Second.dwVolumeSerialNumber &&
            (First.nFileIndexHigh || First.nFileIndexLow) &&
            First.nFileIndexHigh == Second.nFileIndexHigh && First.nFileIndexLow == Second.nFileIndexLow)
        {
            bSame = TRUE;
        }
        CloseHandle (hSecond);
    }
    CloseHandle (hFirst);
    return bSame;
}

static BOOL
IsDeviceName(LPCTSTR pszName)
{
    TCHAR szFull[MAX_PATH];
    DWORD dwLength = GetFullPathName (pszName, MAX_PATH, szFull, NULL);

    /* A name like CON or NUL comes out as \\.\CON */
    return dwLength != 0 && dwLength < MAX_PATH &&
           szFull[0] == _T('\\') && szFull[1] == _T('\\') && szFull[2] == _T('.') && szFull[3] == _T('\\');
}

/*
 * Set by copy() when it has already told the user why it failed (a read of
 * the source that fails on a byte range locked by another process), so that
 * the caller does not add its own error lines.
 */
static BOOL s_bCopyErrorReported = FALSE;

/*
 * Set by copy() when the failure is a locked byte range of the source: a joined copy
 * stops there (measured on Windows 10). The other failures measured on a part of a
 * joined copy (a source held open exclusively by another process) go on with the next part.
 */
static BOOL s_bCopyStopJoin = FALSE;
/* Set by copy() when a file that was there could not be replaced for lack of space: Windows 10 ends the whole copy
   there (a failure to make a new file goes on with the next one) */
static BOOL s_bCopyStopAll = FALSE;

INT
copy(TCHAR source[MAX_PATH],
     TCHAR dest[MAX_PATH],
     INT append,
     DWORD lpdwFlags,
     BOOL bTouch)
{
    FILETIME srctime,NewFileTime;
    HANDLE hFileSrc;
    HANDLE hFileDest;
    LPBYTE buffer;
    DWORD  dwAttrib;
    DWORD  dwKeepAttr = 0;
    DWORD  dwRead;
    DWORD  dwWritten;
    BOOL   bEof = FALSE;
    TCHAR TrueDest[MAX_PATH];
    TCHAR TempSrc[MAX_PATH];
    TCHAR * FileName;
    SYSTEMTIME CurrentTime;

    /* Check Breaker */
    if (CheckCtrlBreak(BREAK_INPUT))
        return 0;

    TRACE ("checking mode\n");

    if (bTouch)
    {
        hFileSrc = CreateFile (source, GENERIC_WRITE, FILE_SHARE_READ,
            NULL, OPEN_EXISTING, 0, NULL);
        if (hFileSrc == INVALID_HANDLE_VALUE)
        {
            ConOutResPrintf(STRING_COPY_ERROR1, source);
            nErrorLevel = 1;
            return 0;
        }

        GetSystemTime(&CurrentTime);
        SystemTimeToFileTime(&CurrentTime, &NewFileTime);
        if (SetFileTime(hFileSrc,(LPFILETIME) NULL, (LPFILETIME) NULL, &NewFileTime))
        {
            CloseHandle(hFileSrc);
            nErrorLevel = 1;
            return 1;

        }
        else
        {
            CloseHandle(hFileSrc);
            return 0;
        }
    }

    dwAttrib = GetFileAttributes (source);

    /* A source that another process has open for writing can still be read (Windows opens it so too);
       a byte range that process has locked fails the read below, with the system text of the error */
    hFileSrc = CreateFile (source, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL, OPEN_EXISTING, 0, NULL);
    if (hFileSrc == INVALID_HANDLE_VALUE)
    {
        if (GetLastError () == ERROR_SHARING_VIOLATION)
        {
            /* A file that another process holds open exclusively: Windows prints the system text on StdErr
               and, in a joined copy, goes on with the next part */
            ErrorMessage (ERROR_SHARING_VIOLATION, NULL);
            s_bCopyErrorReported = TRUE;
            nErrorLevel = 1;
            return 0;
        }
        ConOutResPrintf(STRING_COPY_ERROR1, source);
        nErrorLevel = 1;
        return 0;
    }

    TRACE ("getting time\n");

    GetFileTime (hFileSrc, &srctime, NULL, NULL);

    TRACE ("copy: flags has %s\n",
        lpdwFlags & COPY_ASCII ? "ASCII" : "BINARY");

    /* Check to see if /D or /Z are true, if so we need a middle
       man to copy the file too to allow us to use CopyFileEx later */
    if (lpdwFlags & COPY_DECRYPT)
    {
        GetEnvironmentVariable(_T("TEMP"),TempSrc,MAX_PATH);
        _tcscat(TempSrc,_T("\\"));
        FileName = _tcsrchr(source,_T('\\'));
        FileName++;
        _tcscat(TempSrc,FileName);
        /* This is needed to be on the end to prevent an error
           if the user did "copy /D /Z foo bar then it would be copied
           too %TEMP%\foo here and when %TEMP%\foo when it sets it up
           for COPY_RESTART, this would mean it is copying to itself
           which would error when it tried to open the handles for ReadFile
           and WriteFile */
        _tcscat(TempSrc,_T(".decrypt"));
        if (!CopyFileEx(source, TempSrc, NULL, NULL, FALSE, COPY_FILE_ALLOW_DECRYPTED_DESTINATION))
        {
            CloseHandle (hFileSrc);
            nErrorLevel = 1;
            return 0;
        }
        _tcscpy(source, TempSrc);
    }


    if (lpdwFlags & COPY_RESTART)
    {
        _tcscpy(TrueDest, dest);
        GetEnvironmentVariable(_T("TEMP"),dest,MAX_PATH);
        _tcscat(dest,_T("\\"));
        FileName = _tcsrchr(TrueDest,_T('\\'));
        FileName++;
        _tcscat(dest,FileName);
    }


    /* A destination that is read-only is not overwritten: Windows says "Access is denied." and copies nothing.
       So is one that is hidden or a system file, unless the copy is a joined one or its source is read in ASCII
       mode (/A in front of it or right behind it); then the copy is made and the file keeps its attributes
       (all measured). A later part of a joined copy writes to the file its first part made, which is never
       read-only. */
    if (!IsDeviceName (dest))
    {
        DWORD dwDestAttr = GetFileAttributes (dest);

        if (dwDestAttr != INVALID_FILE_ATTRIBUTES)
        {
            DWORD dwRefuse = FILE_ATTRIBUTE_READONLY;

            if (!(lpdwFlags & (COPY_JOINED | COPY_ASCII)))
                dwRefuse |= FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
            if (!append && (dwDestAttr & dwRefuse))
            {
                CloseHandle (hFileSrc);
                ErrorMessage (ERROR_ACCESS_DENIED, NULL);
                s_bCopyErrorReported = s_bCopyStopJoin = TRUE;
                nErrorLevel = 1;
                return 0;
            }
            dwKeepAttr = dwDestAttr & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
        }
    }

    /* A plain copy of one file is left to CopyFileEx: it brings the alternate data streams and the extended
       attributes of the file along, which a loop of reads and writes does not. Devices (copy x con, copy con x)
       and the copies that join or convert files go on in the loop below. */
    if (!append && !(lpdwFlags & COPY_ASCII) &&
        GetFileType (hFileSrc) == FILE_TYPE_DISK && !IsDeviceName (source) && !IsDeviceName (dest))
    {
        BOOL bCopied;

        /* A file that is there stays until the new data is in place: CopyFileEx replaces it, and when the copy
           fails for lack of space the file is as it was (measured on Windows 10). A destination that is the source
           under another name is a sharing violation of CopyFileEx, and nothing is lost. */
        BOOL bDestExisted = IsExistingFile (dest);
        DWORD dwOldDestAttr = bDestExisted ? GetFileAttributes (dest) : 0;

        /* A hidden or system file that is let through here (the first part of a joined copy in binary mode) is asked
           for as a plain file, and gets its attributes back below, or here when the copy fails */
        if (dwKeepAttr && bDestExisted)
            SetFileAttributes (dest, FILE_ATTRIBUTE_NORMAL);

        /* Ctrl+C stops the copy (the routine cancels it), which deletes the partial file */
        bCopied = CopyFileEx (source, dest, CopyProgress, NULL, NULL, 0);
        CloseHandle (hFileSrc);
        if (!bCopied)
        {
            DWORD dwCopyError = GetLastError ();

            if (dwKeepAttr && bDestExisted && IsExistingFile (dest))
                SetFileAttributes (dest, dwOldDestAttr);

            if (dwCopyError == ERROR_REQUEST_ABORTED)
                ConOutResPuts (STRING_COPY_ERROR3);
            else
                ErrorMessage (dwCopyError, NULL);
            /* The failure is told once, here: the caller adds no "Error writing destination" after it.
               A locked byte range also stops a joined copy. */
            s_bCopyErrorReported = TRUE;
            if (dwCopyError == ERROR_LOCK_VIOLATION)
                s_bCopyStopJoin = TRUE;
            if (dwCopyError == ERROR_DISK_FULL && bDestExisted)
                s_bCopyStopAll = s_bCopyStopJoin = TRUE;
            nErrorLevel = 1;
            return 0;
        }

        /* For MS-DOS backwards-compatibility, always remove the read-only attribute */
        SetFileAttributes (dest, (dwAttrib & ~FILE_ATTRIBUTE_READONLY) | dwKeepAttr);
        goto FinishCopy;
    }

    if (!IsExistingFile (dest))
    {
        TRACE ("opening/creating\n");
        hFileDest =
            CreateFile (dest, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    }
    else if (!append)
    {
        TRACE ("SetFileAttributes (%s, FILE_ATTRIBUTE_NORMAL);\n", debugstr_aw(dest));
        SetFileAttributes (dest, FILE_ATTRIBUTE_NORMAL);

        /* The file is made empty and written in place, as Windows 10 does: the other names of a file with hard links
           see the new data (measured), and the file is not taken away before there is something to write */
        hFileDest =	CreateFile (dest, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    }
    else
    {
        LONG lFilePosHigh = 0;

        if (!_tcscmp (dest, source))
        {
            CloseHandle (hFileSrc);
            return 0;
        }

        TRACE ("opening/appending\n");
        SetFileAttributes (dest, FILE_ATTRIBUTE_NORMAL);

        hFileDest =
            CreateFile (dest, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);

        /* Move to end of file to start writing */
        SetFilePointer (hFileDest, 0, &lFilePosHigh,FILE_END);
    }


    if (hFileDest == INVALID_HANDLE_VALUE)
    {
        CloseHandle (hFileSrc);
        ConOutResPuts(STRING_ERROR_PATH_NOT_FOUND);
        nErrorLevel = 1;
        return 0;
    }

    /* A page-aligned buffer usually give more speed */
    buffer = VirtualAlloc(NULL, BUFF_SIZE, MEM_COMMIT, PAGE_READWRITE);
    if (buffer == NULL)
    {
        CloseHandle (hFileDest);
        CloseHandle (hFileSrc);
        ConOutResPuts(STRING_ERROR_OUT_OF_MEMORY);
        nErrorLevel = 1;
        return 0;
    }

    do
    {
        if (!ReadFile (hFileSrc, buffer, BUFF_SIZE, &dwRead, NULL) &&
            GetLastError () == ERROR_LOCK_VIOLATION)
        {
            /* The copy stops with the system text of the error on StdOut and leaves no destination
               (as measured on Windows 10 for a joined copy and for "copy x con") */
            ConOutFormatMessage (ERROR_LOCK_VIOLATION, source);
            VirtualFree (buffer, 0, MEM_RELEASE);
            CloseHandle (hFileDest);
            CloseHandle (hFileSrc);
            if (!IsDeviceName (dest))
                DeleteFile (dest);
            s_bCopyErrorReported = s_bCopyStopJoin = TRUE;
            nErrorLevel = 1;
            return 0;
        }
        if (lpdwFlags & COPY_ASCII)
        {
            /* The data in front of the Ctrl+Z is copied, the Ctrl+Z and what follows it are not */
            LPBYTE pEof = memchr(buffer, 0x1A, dwRead);
            if (pEof != NULL)
            {
                bEof = TRUE;
                dwRead = pEof-buffer;
            }
        }

        if (dwRead == 0)
            break;

        if (!WriteFile (hFileDest, buffer, dwRead, &dwWritten, NULL) || dwWritten != dwRead)
        {
            /* The data does not fit, or cannot be written: the system text of the error on StdErr, nothing of the
               file is left (measured on Windows 10 for a copy of ASCII data and for a joined copy: the copy ends,
               in a joined one the other parts are not read) */
            DWORD dwWriteError = GetLastError ();

            VirtualFree (buffer, 0, MEM_RELEASE);
            CloseHandle (hFileDest);
            CloseHandle (hFileSrc);
            if (!IsDeviceName (dest))
                DeleteFile (dest);
            ErrorMessage (dwWriteError, NULL);
            s_bCopyErrorReported = s_bCopyStopJoin = TRUE;
            nErrorLevel = 1;
            return 0;
        }
        if (CheckCtrlBreak(BREAK_INPUT))
        {
            ConOutResPuts(STRING_COPY_ERROR3);

            VirtualFree (buffer, 0, MEM_RELEASE);
            CloseHandle (hFileDest);
            CloseHandle (hFileSrc);
            nErrorLevel = 1;
            return 0;
        }
    }
    while (!bEof);

    TRACE ("setting time\n");
    SetFileTime (hFileDest, &srctime, NULL, NULL);

    if ((lpdwFlags & COPY_ASCII) && !(lpdwFlags & COPY_NO_EOF))
    {
        /* we're dealing with ASCII files: one Ctrl+Z ends the copy */
        buffer[0] = 0x1A;
        TRACE ("appending ^Z\n");
        WriteFile (hFileDest, buffer, sizeof(CHAR), &dwWritten, NULL);
    }

    VirtualFree (buffer, 0, MEM_RELEASE);
    CloseHandle (hFileDest);
    CloseHandle (hFileSrc);

    TRACE ("setting mode\n");
    /* For MS-DOS backwards-compatibility, always remove the read-only attribute */
    SetFileAttributes (dest, (dwAttrib & ~FILE_ATTRIBUTE_READONLY) | dwKeepAttr);

FinishCopy:
    /* Now finish off the copy if needed with CopyFileEx */
    if (lpdwFlags & COPY_RESTART)
    {
        if (!CopyFileEx(dest, TrueDest, NULL, NULL, FALSE, COPY_FILE_RESTARTABLE))
        {
            nErrorLevel = 1;
            DeleteFile(dest);
            return 0;
        }
        /* Take care of file in the temp folder */
        DeleteFile(dest);

    }

    if (lpdwFlags & COPY_DECRYPT)
        DeleteFile(TempSrc);

    return 1;
}


/* TRUE when a wildcard stands in the directory part of a destination (not in its last name) */
static BOOL DestWildcardBeforeName(LPCTSTR pszDest)
{
    LPCTSTR pszName = _tcsrchr(pszDest, _T('\\'));
    SIZE_T cchHead;
    SIZE_T i;

    if (!pszName)
        pszName = _tcschr(pszDest, _T(':'));
    cchHead = pszName ? (SIZE_T)(pszName - pszDest) : 0;
    for (i = 0; i < cchHead; i++)
    {
        if (pszDest[i] == _T('*') || pszDest[i] == _T('?'))
            return TRUE;
    }
    return FALSE;
}

/* The name that the question about a file that is there shows: the destination as it was typed, with the name of the
 * file added when the destination is a directory or has a wildcard (measured on Windows 10: copy /-Y a.txt sub asks
 * about "sub\\a.txt", copy /-Y a.txt .\\b.txt about ".\\b.txt"); with no destination typed it is the full path. */
static VOID CopyPromptName(LPCTSTR pszTyped, LPCTSTR pszFullDest, LPTSTR pszOut, SIZE_T cchOut)
{
    LPCTSTR pszName = _tcsrchr(pszFullDest, _T('\\'));
    SIZE_T cchTyped;
    LPCTSTR pszLast;

    pszName = pszName ? pszName + 1 : pszFullDest;
    if (!pszTyped || !pszTyped[0] || _tcslen(pszTyped) + _tcslen(pszName) + 2 >= cchOut)
    {
        _tcsncpy(pszOut, pszFullDest, cchOut - 1);
        pszOut[cchOut - 1] = _T('\0');
        return;
    }

    cchTyped = _tcslen(pszTyped);
    _tcscpy(pszOut, pszTyped);
    if (pszTyped[cchTyped - 1] == _T('\\') || pszTyped[cchTyped - 1] == _T(':'))
    {
        _tcscat(pszOut, pszName);
    }
    else if (_tcschr(pszTyped, _T('*')) || _tcschr(pszTyped, _T('?')))
    {
        /* the directory part that was typed, and the name that the wildcard gives */
        pszLast = _tcsrchr(pszTyped, _T('\\'));
        if (!pszLast && pszTyped[1] == _T(':'))
            pszLast = pszTyped + 1;
        pszOut[pszLast ? (pszLast + 1 - pszTyped) : 0] = _T('\0');
        _tcscat(pszOut, pszName);
    }
    else if (IsExistingDirectory(pszTyped))
    {
        _tcscat(pszOut, _T("\\"));
        _tcscat(pszOut, pszName);
    }
}

static INT CopyOverwrite (LPTSTR fn)
{
    /*ask the user if they want to override*/
    return FilePromptYNAArg(STRING_COPY_HELP1, fn);
}

/* The following lines of copy were written by someone else
(most likely Eric Kohl) and it was taken from ren.c */
static void
BuildFileName(
    LPTSTR pszSource,
    LPTSTR pszTarget,
    LPTSTR pszOutput)
{
    /* build destination file name */
    while (*pszTarget != 0)
    {
        if (*pszTarget == _T('*'))
        {
            pszTarget++;
            while ((*pszSource != 0) && (*pszSource != *pszTarget))
            {
                *pszOutput++ = *pszSource++;
            }
        }
        else if (*pszTarget == _T('?'))
        {
            pszTarget++;
            if (*pszSource != 0)
            {
                *pszOutput++ = *pszSource++;
            }
        }
        else
        {
            *pszOutput++ = *pszTarget++;
            if (*pszSource != 0)
                pszSource++;
        }
    }

    *pszOutput = 0;
}

INT cmd_copy(LPTSTR param)
{
    LPTSTR *arg;
    INT argc, i, nFiles, nOverwrite = 0, nSrc = -1, nDes = -1;
    /* this is the path up to the folder of the src and dest ie C:\windows\ */
    TCHAR szDestPath[MAX_PATH];
    TCHAR szSrcPath[MAX_PATH];
    DWORD dwFlags = 0;
    /* If this is the type of copy where we are adding files */
    BOOL bAppend = FALSE;
    WIN32_FIND_DATA findBuffer;
    HANDLE hFile = NULL;
    BOOL bTouch = FALSE;
    /* Pointer to keep track of how far through the append input(file1+file2+file3) we are */
    TCHAR  * appendPointer = _T("\0");
    /* The full path to src and dest.  This has drive letter, folders, and filename */
    TCHAR tmpDestPath[MAX_PATH];
    TCHAR tmpSrcPath[MAX_PATH];
    /* A bool to know whether or not the destination name will be taken from the input */
    BOOL bSrcName = FALSE;
    /* Seems like a waste but it is a pointer used to copy from input to PreserveName */
    TCHAR * UseThisName;
    /* for CMDCOPY env */
    TCHAR *evar;
    int size;
    TCHAR * szTouch;
    BOOL bHasWildcard, bDone = FALSE, bMoreFiles = FALSE;
    /* Used for something like "copy c*.exe d*.exe" */
    BOOL bMultipleSource = FALSE, bMultipleDest = FALSE;
    /* A copy failed: a joined copy stops there and counts no file */
    BOOL bCopyFailed = FALSE;
    /* The first part of a joined copy: a part that does not exist is skipped silently, except the first one */
    BOOL bFirstPart = TRUE;
    /* The mode of each part of the source (0 as the user gave none, 1 ASCII /A, 2 binary /B). A /A or /B in front of
       the first file is for all of them; behind a file it is for that file and the ones that follow, the destination
       included: the destination has the mode of the last /A or /B on the line (Windows 10). */
    BYTE *partMode = NULL;
    INT nParts = 0, iPart = 0, iCurPart = 0;
    BYTE curMode = 0;
    BOOL bPastDest = FALSE, bDestAscii;
    /* A part of a joined copy was written (or is the destination itself): the next ones are appended */
    BOOL bJoinStarted = FALSE;
    BOOL bRefusedSingle = FALSE;   /* the first of two parts was refused: what is left is joined on its own */
    BOOL bDirNoSlash = FALSE;      /* the destination of a joined copy is a directory without a backslash at the end */
    BOOL bJoinToDir = FALSE;       /* parts joined into one file in a directory */
    TCHAR szJoinName[MAX_PATH] = _T("");  /* the name of the first part: the name of the joined file */
    DWORD dwPartFlags;


    /* Show help/usage info */
    if (!_tcsncmp(param, _T("/?"), 2))
    {
        /* Windows ends this help with exit code 1 (the help goes to standard output); ERRORLEVEL stays as it was */
        ConOutResPaging(TRUE, STRING_COPY_HELP2);
        return 1;
    }

    nErrorLevel = 0;

    /* Get the env variable value if it exists */
    evar = cmd_alloc(512 * sizeof(TCHAR));
    if (evar == NULL)
        size = 0;
    else
        size = GetEnvironmentVariable (_T("COPYCMD"), evar, 512);

    if (size > 512)
    {
        TCHAR *old_evar = evar;
        evar = cmd_realloc(evar,size * sizeof(TCHAR) );
        if (evar!=NULL)
            size = GetEnvironmentVariable (_T("COPYCMD"), evar, size);
        else
        {
            size=0;
            evar = old_evar;
        }
    }

    /* check see if we did get any env variable */
    if (size != 0)
    {
        int t = 0;

        /* scan and set the flags */
        for (t = 0; t < size; t++)
        {
            if (_tcsncicmp(_T("/A"),&evar[t],2) == 0)
            {
                dwFlags |=COPY_ASCII;
                t++;
            }
            else if (_tcsncicmp(_T("/B"),&evar[t],2) == 0)
            {
                dwFlags |= COPY_BINARY;
                t++;
            }
            else if (_tcsncicmp(_T("/D"),&evar[t],2) == 0)
            {
                dwFlags |= COPY_DECRYPT;
                t++;
            }
            else if (_tcsncicmp(_T("/V"),&evar[t],2) == 0)
            {
                dwFlags |= COPY_VERIFY;
                t++;
            }
            else if (_tcsncicmp(_T("/N"),&evar[t],2) == 0)
            {
                dwFlags |= COPY_SHORTNAME;
                t++;
            }
            else if (_tcsncicmp(_T("/Y"),&evar[t],2) == 0)
            {
                dwFlags |= COPY_NO_PROMPT;
                t++;
            }
            else if (_tcsncicmp(_T("/-Y"),&evar[t],3) == 0)
            {
                dwFlags |= COPY_PROMPT;
                t+=2;
            }
            else if (_tcsncicmp(_T("/Z"),&evar[t],2) == 0)
            {
                dwFlags |= COPY_RESTART;
                t++;
            }
        }
    }
    cmd_free(evar);

    /* The /A and /B of COPYCMD are for all the files */
    if (dwFlags & COPY_ASCII)
        curMode = 1;
    else if (dwFlags & COPY_BINARY)
        curMode = 2;
    dwFlags &= ~(COPY_ASCII | COPY_BINARY);

    /* Split the user input into array */
    arg = split(param, &argc, FALSE, TRUE);
    nFiles = argc;

    partMode = cmd_alloc((argc + 1) * sizeof(BYTE));
    if (partMode == NULL)
    {
        ConErrResPuts(STRING_ERROR_OUT_OF_MEMORY);
        nErrorLevel = 1;
        freep(arg);
        return 1;
    }
    memset(partMode, 0, (argc + 1) * sizeof(BYTE));

    /* Read switches and count files */
    for (i = 0; i < argc; i++)
    {
        if (*arg[i] == _T('/'))
        {
            if (_tcslen(arg[i]) >= 2)
            {
                switch (_totupper(arg[i][1]))
                {
                    case _T('A'):
                    case _T('B'):
                        curMode = (_totupper(arg[i][1]) == _T('A')) ? 1 : 2;
                        if (!bPastDest && nParts > 0)
                            partMode[nParts - 1] = curMode;
                        break;

                    case _T('D'):
                        dwFlags |= COPY_DECRYPT;
                        break;

                    case _T('V'):
                        dwFlags |= COPY_VERIFY;
                        break;

                    case _T('N'):
                        dwFlags |= COPY_SHORTNAME;
                        break;

                    case _T('Y'):
                        dwFlags |= COPY_NO_PROMPT;
                        dwFlags &= ~COPY_PROMPT;
                        break;

                    case _T('-'):
                        if (_tcslen(arg[i]) >= 3)
                        {
                            if (_totupper(arg[i][2]) == _T('Y'))
                            {
                                dwFlags &= ~COPY_NO_PROMPT;
                                dwFlags |= COPY_PROMPT;
                            }
                        }

                        break;

                    case _T('Z'):
                        dwFlags |= COPY_RESTART;
                        break;

                    default:
                        /* Invalid switch */
                        ConOutResPrintf(STRING_ERROR_INVALID_SWITCH, _totupper(arg[i][1]));
                        nErrorLevel = 1;
                        freep (arg);
                        cmd_free(partMode);
                        return 1;
                        break;
                }
            }
            /* If it was a switch, subtract from total arguments */
            nFiles--;
        }
        else
        {
            /* If it isn't a switch then it is the source or destination */
            if (nSrc == -1)
            {
                nSrc = i;
                partMode[nParts++] = curMode;
            }
            else if (*arg[i] == _T('+'))
            {
                /* Next file should be appended */
                bMoreFiles = TRUE;
                nFiles -= 1;
            }
            else if (bMoreFiles)
            {
                /* Add this file to the source string
                   this way we can do all checks
                    directly on source string later on */
                TCHAR * ptr;
                int length = (_tcslen(arg[nSrc]) + _tcslen(arg[i]) + 2) * sizeof(TCHAR);
                ptr = cmd_alloc(length);
                if (ptr)
                {
                    _tcscpy(ptr, arg[nSrc]);
                    _tcscat(ptr, _T("|"));
                    _tcscat(ptr, arg[i]);
                    cmd_free(arg[nSrc]);
                    arg[nSrc] = ptr;
                    nFiles -= 1;
                }
                partMode[nParts++] = curMode;

                bMoreFiles = FALSE;
            }
            else if (nDes == -1)
            {
                nDes = i;
                bPastDest = TRUE;
            }
        }
    }

    /* keep quiet within batch files */
    if (bc != NULL && !(dwFlags & COPY_PROMPT))
    {
        /* a batch file overwrites without asking unless /-Y or COPYCMD=/-Y says to ask (Windows 10) */
        dwFlags |= COPY_NO_PROMPT;
    }
    else if (!(dwFlags & (COPY_NO_PROMPT | COPY_PROMPT)) && IsNonInteractiveCommand())
    {
        /* A command given with /C overwrites without asking unless /-Y or COPYCMD=/-Y says to ask */
        dwFlags |= COPY_NO_PROMPT;
    }

    if (nFiles < 1)
    {
        /* There are not enough files, there has to be at least 1 */
        ConOutResPuts(STRING_ERROR_REQ_PARAM_MISSING);
        freep(arg);
        cmd_free(partMode);
        return 1;
    }

    if (nFiles > 2)
    {
        /* There are too many file names in command */
        ConErrResPrintf(STRING_ERROR_TOO_MANY_PARAMETERS,_T(""));
        nErrorLevel = 1;
        freep(arg);
        cmd_free(partMode);
        return 1;
    }

    if ((_tcschr(arg[nSrc], _T('|')) != NULL) ||
        (_tcschr(arg[nSrc], _T('*')) != NULL) ||
        (_tcschr(arg[nSrc], _T('?')) != NULL) ||
        IsExistingDirectory(arg[nSrc]))
    {
        bMultipleSource = TRUE;
    }

    /* Reuse the number of files variable */
    nFiles = 0;

    /* Check if no destination argument is passed */
    if (nDes == -1)
    {
        /* If no destination was entered then just use
        the current directory as the destination */
        GetCurrentDirectory(ARRAYSIZE(szDestPath), szDestPath);

        /* It is a directory: with the backslash at the end the files of the sources are put into it under their names */
        if (szDestPath[0] && szDestPath[_tcslen(szDestPath) - 1] != _T('\\'))
            _tcscat(szDestPath, _T("\\"));
    }
    else
    {
        /* Check if the destination is 'x:' */
        if ((arg[nDes][1] == _T(':')) && (arg[nDes][2] == _T('\0')))
        {
            GetRootPath(arg[nDes], szDestPath, ARRAYSIZE(szDestPath));
        }
        else
        {
            /* If the user entered two file names then form the full string path */
            GetFullPathName(arg[nDes], ARRAYSIZE(szDestPath), szDestPath, NULL);
        }

        /* Make sure there is an ending slash to the path if the dest is a folder */
        if ((_tcschr(szDestPath, _T('*')) == NULL) &&
            IsExistingDirectory(szDestPath))
        {
            bMultipleDest = TRUE;
            if (szDestPath[_tcslen(szDestPath) -  1] != _T('\\'))
                _tcscat(szDestPath, _T("\\"));
        }

        /* A destination with a backslash at the end is a directory, also one that is not there (measured: copy file*
           nodir\\ copies each file and fails for each, it does not join them) */
        if (arg[nDes][0] && arg[nDes][_tcslen(arg[nDes]) - 1] == _T('\\'))
            bMultipleDest = TRUE;

        /* Check if the destination uses wildcards */
        if ((_tcschr(arg[nDes], _T('*')) != NULL) ||
            (_tcschr(arg[nDes], _T('?')) != NULL))
        {
            bMultipleDest = TRUE;
        }
    }

    if (nDes != -1) /* Append files only when there is a destination */
    {
        if (bMultipleSource && !bMultipleDest)
        {
            /* We have multiple source files, but not multiple destination
               files. This means we are appending the source files. */
            bAppend = TRUE;
            if (_tcschr(arg[nSrc], _T('|')) != NULL)
                appendPointer = arg[nSrc];
        }
    }

    /* Parts joined with '+' onto a directory (or with no destination) make one file in that directory,
       named like the first part (measured on Windows 10: copy fred+file* dir1 makes dir1\fred) */
    if (!bAppend && _tcschr(arg[nSrc], _T('|')) != NULL && _tcschr(arg[nSrc], _T(',')) == NULL &&
        (nDes == -1 || (bMultipleDest && !DestWildcardBeforeName(arg[nDes]))))
    {
        bAppend = TRUE;
        bJoinToDir = TRUE;
        appendPointer = arg[nSrc];
        if (nDes != -1)
        {
            SIZE_T cchDes = _tcslen(arg[nDes]);

            /* "dir1", but not "dir1\\", "." or "dir1\\." */
            bDirNoSlash = cchDes && _tcspbrk(arg[nDes], _T("*?")) == NULL && arg[nDes][cchDes - 1] != _T('\\') && arg[nDes][cchDes - 1] != _T(':') &&
                          !(arg[nDes][cchDes - 1] == _T('.') && (cchDes == 1 || arg[nDes][cchDes - 2] == _T('\\')));
        }
        if (nDes == -1 && szDestPath[0] && szDestPath[_tcslen(szDestPath) - 1] != _T('\\'))
            _tcscat(szDestPath, _T("\\"));
    }

    /* The destination is ASCII when the last /A or /B said so; joining files is ASCII unless told otherwise */
    bDestAscii = curMode ? (curMode == 1) : bAppend;

    /* Save the name the user entered */
    UseThisName = _tcsrchr(szDestPath,_T('\\'));
    if (UseThisName)
    {
        /* Split the name from the path */
        *UseThisName++ = _T('\0');

        /* Check if the dest path ends with '\*' or '\' */
        if (((UseThisName[0] == _T('*')) && (UseThisName[1] == _T('\0'))) ||
            (UseThisName[0] == _T('\0')))
        {
            /* In this case we will be using the same name as the source file
            for the destination file because destination is a folder */
            bSrcName = TRUE;
            UseThisName = NULL;
        }
    }
    else
    {
        /* Something's seriously wrong! */
        UseThisName = szDestPath;
    }

    do
    {
        /* Get the full string of the path to the source file */
        iCurPart = iPart++;
        if (_tcschr(arg[nSrc], _T('|')) != NULL)
        {
            /* Reset the source path */
            szSrcPath[0] = _T('\0');

            /* Loop through the source file name and copy all
               the chars one at a time until we reach the separator */
            while(TRUE)
            {
                if (appendPointer[0] == _T('|'))
                {
                    /* Skip the | and go to the next file name */
                    appendPointer++;
                    break;
                }
                else if (appendPointer[0] == _T('\0'))
                {
                    bDone = TRUE;
                    break;
                }

                _tcsncat(szSrcPath, appendPointer, 1);
                appendPointer++;
            }

            if (_tcschr(arg[nSrc], _T(',')) != NULL)
            {
                /* Only time there is a , in the source is when they are using touch
                   Cant have a destination and can only have on ,, at the end of the string
                   Cant have more than one file name */
                szTouch = _tcsstr(arg[nSrc], _T("|"));
                if (_tcsncmp(szTouch,_T("|,,\0"), 4) || (nDes != -1))
                {
                    ConErrResPrintf(STRING_ERROR_INVALID_PARAM_FORMAT,arg[nSrc]);
                    nErrorLevel = 1;
                    freep (arg);
                    cmd_free(partMode);
                    return 1;
                }
                bTouch = TRUE;
                bDone = TRUE;
            }
        }
        else
        {
            bDone = TRUE;
            _tcscpy(szSrcPath, arg[nSrc]);
        }

        /* "x:" is not a valid source path format. */
        if ((szSrcPath[1] == _T(':')) && (szSrcPath[2] == _T('\0')))
        {
            ConOutPrintf(_T("%s\n"), szSrcPath);
            ConOutFormatMessage(ERROR_FILE_NOT_FOUND, szSrcPath);
            nErrorLevel = 1;
            break;
        }


        /* From this point on, we can assume that the shortest path is
           3 letters long and that would be [DriveLetter]:\ */

        /* Check if the path has a wildcard */
        bHasWildcard = (_tcschr(szSrcPath, _T('*')) != NULL);

        /* If there is no * in the path name and it is a folder then we will
           need to add a wildcard to the pathname so FindFirstFile comes up
           with all the files in that folder */
        if (!bHasWildcard && IsExistingDirectory(szSrcPath))
        {
            /* If it doesnt have a \ at the end already then on needs to be added */
            if (szSrcPath[_tcslen(szSrcPath) -  1] != _T('\\'))
                _tcscat(szSrcPath, _T("\\"));
            _tcscat(szSrcPath, _T("*"));
            bHasWildcard = TRUE;
        }

        /* If the path ends with '\' add a wildcard at the end */
        if (szSrcPath[_tcslen(szSrcPath) -  1] == _T('\\'))
        {
            _tcscat(szSrcPath, _T("*"));
            bHasWildcard = TRUE;
        }

        /* Get a list of all the files */
        hFile = FindFirstFile(szSrcPath, &findBuffer);

        /* If we could not open the file handle, print out the error */
        if (hFile == INVALID_HANDLE_VALUE && bAppend && !bFirstPart && GetLastError() == ERROR_FILE_NOT_FOUND)
        {
            /* Windows 10 skips a missing part of a joined copy without a word (measured) */
            bFirstPart = FALSE;
            continue;
        }

        if (hFile == INVALID_HANDLE_VALUE)
        {
            /* only print source name when more than one file (not for a joined copy: Windows prints the text alone) */
            if (bMultipleSource && !bAppend)
                ConOutPrintf(_T("%s\n"), szSrcPath);

            ConOutFormatMessage(GetLastError(), szSrcPath);
            freep(arg);
            cmd_free(partMode);
            nErrorLevel = 1;
            return 1;
        }

        bFirstPart = FALSE;

        /* Strip the paths back to the folder they are in */
        for (i = (_tcslen(szSrcPath) -  1); i > -1; i--)
        {
            if (szSrcPath[i] != _T('\\'))
                szSrcPath[i] = _T('\0');
            else
                break;
        }

        do
        {
            /* Check Breaker */
            if (CheckCtrlBreak(BREAK_INPUT))
            {
                FindClose(hFile);
                freep(arg);
                cmd_free(partMode);
                return 1;
            }

            /* Set the override to yes each new file */
            nOverwrite = 1;

            /* Ignore the . and .. files */
            if (!_tcscmp(findBuffer.cFileName, _T("."))  ||
                !_tcscmp(findBuffer.cFileName, _T("..")) ||
                findBuffer.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                continue;
            }

            /* Copy the base folder over to a tmp string */
            _tcscpy(tmpDestPath, szDestPath);
            _tcscat(tmpDestPath, _T("\\"));

            /* Copy over the destination path name */
            if (bJoinToDir)
            {
                /* every part goes to the file that the first part names */
                if (!szJoinName[0])
                {
                    /* a wildcard in the last part of the destination shapes that name (copy a+b dir1\\*.txt) */
                    if (UseThisName && _tcspbrk(UseThisName, _T("*?")))
                        BuildFileName(findBuffer.cFileName, UseThisName, szJoinName);
                    else
                        _tcscpy(szJoinName, findBuffer.cFileName);
                }
                _tcscat(tmpDestPath, szJoinName);
            }
            else if (bSrcName)
                _tcscat(tmpDestPath, findBuffer.cFileName);
            else
            {
                /* If there is no wildcard, use the name the user entered */
                if ((_tcschr(UseThisName, _T('*')) == NULL) &&
                    (_tcschr(UseThisName, _T('?')) == NULL))
                {
                    _tcscat(tmpDestPath, UseThisName);
                }
                else
                {
                    TCHAR DoneFile[MAX_PATH];

                    BuildFileName(findBuffer.cFileName,
                                  UseThisName,
                                  DoneFile);


                    /* Add the filename to the tmp string path */
                    _tcscat(tmpDestPath, DoneFile);
                }
            }

            /* Build the string path to the source file */
            _tcscpy(tmpSrcPath,szSrcPath);
            _tcscat (tmpSrcPath, findBuffer.cFileName);

            /* Can't put a file into a folder that isn't there: the path text on the error stream. The source name
               is listed as for any copy of several files, and nothing is copied (measured on Windows 10: a joined
               copy stops here, every file of a wildcard gets its own text, "0 file(s) copied." ends it) */
            {
                TCHAR szDestDir[MAX_PATH];

                _tcscpy(szDestDir, tmpDestPath);
                {
                    LPTSTR pszSlash = _tcsrchr(szDestDir, _T('\\'));
                    if (pszSlash)
                        pszSlash[1] = _T('\0');
                }
                if (!bTouch && _tcscmp(szDestDir, _T("\\\\.\\")) && !IsExistingDirectory(szDestDir))
                {
                    if (bMultipleSource)
                        ConOutPrintf(_T("%s\n"), tmpSrcPath);
                    ErrorMessage(ERROR_PATH_NOT_FOUND, NULL);
                    nErrorLevel = 1;
                    if (bAppend)
                    {
                        bCopyFailed = TRUE;
                        FindClose(hFile);
                        goto CopyDone;
                    }
                    continue;
                }
            }

            /* Check to see if the file is the same file */
            if (!bTouch && (!_tcscmp(tmpSrcPath, tmpDestPath) || IsSameFile(tmpSrcPath, tmpDestPath)))
            {
                /* The first part was refused and the one left is the destination: it counts as a join of one part
                   (measured: echo n| copy /-y fred+file1 file1 lists file1 and ends it with Ctrl+Z, one file copied) */
                if (bRefusedSingle && !bAppend)
                {
                    bAppend = TRUE;
                    bJoinToDir = FALSE;
                }

                /* A part of a joined copy that is the destination, and not the first one, is left out: nothing is
                   said and nothing is read from it, the file is made new from the other parts (measured on Windows 10:
                   copy fred+file1 file1 makes file1 hold fred; the old file1 is gone, as there) */
                if (bAppend && bJoinStarted)
                    continue;

                /* The first part of a joined copy that is the destination itself needs no copy, the other parts
                   are added to it, and nothing is said (measured: copy fred+file* . makes fred hold all of them) */
                if (bAppend && !bJoinStarted)
                {
                    ConOutPrintf(_T("%s\n"), tmpSrcPath);
                    if (!bRefusedSingle && !bDirNoSlash)
                    {
                        DWORD dwDestAttr = GetFileAttributes(tmpDestPath);

                        /* the file that the other parts are added to cannot be written */
                        if (dwDestAttr != INVALID_FILE_ATTRIBUTES && (dwDestAttr & FILE_ATTRIBUTE_READONLY))
                        {
                            ErrorMessage(ERROR_ACCESS_DENIED, NULL);
                            nErrorLevel = 1;
                            bCopyFailed = TRUE;
                            FindClose(hFile);
                            goto CopyDone;
                        }
                    }
                    /* nothing is asked about the parts that are added to it */
                    dwFlags |= COPY_NO_PROMPT;
                    dwFlags &= ~COPY_PROMPT;
                    if (bDirNoSlash)
                    {
                        /* the destination is a directory named without a backslash at the end: Windows opens the
                           first part for writing as it reads it (measured: copy dir1\\fred+file1 dir1) */
                        ErrorMessage(ERROR_SHARING_VIOLATION, NULL);
                        nErrorLevel = 1;
                        bCopyFailed = TRUE;
                        FindClose(hFile);
                        goto CopyDone;
                    }
                    bJoinStarted = TRUE;
                    continue;
                }

                /* the name is listed before the text, as for any file of several */
                if (bMultipleSource && !bAppend)
                    ConOutPrintf(_T("%s\n"), tmpSrcPath);
                ConOutResPrintf(STRING_COPY_ERROR2);

                nErrorLevel = 1;
                /* A joined copy to its own first part goes on and adds the other parts to that file */
                if (bAppend)
                    bJoinStarted = TRUE;
                break;
            }

            /* only print source name when more than one file */
            if (bMultipleSource)
                ConOutPrintf(_T("%s\n"), tmpSrcPath);

            /* Handle any overriding / prompting that needs to be done */
            /* only a file that is there is asked about, with /-Y as well (Windows 10) */
            if (!(dwFlags & COPY_NO_PROMPT) && IsExistingFile (tmpDestPath) && !bTouch)
            {
                TCHAR szPromptName[MAX_PATH];

                CopyPromptName(nDes == -1 ? NULL : arg[nDes], tmpDestPath, szPromptName, ARRAYSIZE(szPromptName));
                nOverwrite = CopyOverwrite(szPromptName);
            }
            if (nOverwrite == PROMPT_NO || nOverwrite == PROMPT_BREAK)
            {
                /* The first part of a joined copy is refused: the copy goes on as if that part had not been
                   given (Windows 10): the parts that are left are joined under the name of the next one, a single
                   one is copied by itself, and an answer is asked again only when the destination is a file that is there. */
                if (bAppend && !bJoinStarted && iCurPart == 0 && !bHasWildcard)
                {
                    szJoinName[0] = _T('\0');
                    if (nParts - 1 < 2)
                    {
                        bAppend = FALSE;
                        bJoinToDir = FALSE;
                        bRefusedSingle = TRUE;
                    }
                }
                continue;
            }
            if (nOverwrite == PROMPT_ALL || (nOverwrite == PROMPT_YES && bAppend))
            {
                /* an answer of yes for a joined copy or all: nothing is asked again */
                dwFlags |= COPY_NO_PROMPT;
                dwFlags &= ~COPY_PROMPT;
            }

            /* The mode of this part: a joined copy is ASCII unless told otherwise, a copy of one file is binary */
            {
                BYTE mode = (iCurPart < nParts) ? partMode[iCurPart] : 0;

                if (mode == 0)
                    mode = bAppend ? 1 : 2;
                dwPartFlags = (dwFlags & ~(COPY_ASCII | COPY_BINARY)) | (mode == 1 ? COPY_ASCII : COPY_BINARY);
                /* A Ctrl+Z ends an ASCII copy of one file when the destination is ASCII too; a joined copy has its
                   one at the very end */
                if (bAppend || !bDestAscii)
                    dwPartFlags |= COPY_NO_EOF;
                if (bAppend)
                    dwPartFlags |= COPY_JOINED;
            }

            /* Tell whether the copy was successful or not. The first part of a joined copy makes the file new,
               the ones that follow are added to it. */
            s_bCopyErrorReported = FALSE;
            s_bCopyStopJoin = FALSE;
            s_bCopyStopAll = FALSE;
            if (copy(tmpSrcPath,tmpDestPath, bAppend && bJoinStarted, dwPartFlags, bTouch))
            {
                nFiles++;
                bJoinStarted = TRUE;
            }
            else
            {
                /* print out the error message, unless copy() has told the user why already */
                if (!s_bCopyErrorReported)
                {
                    ConOutResPrintf(STRING_COPY_ERROR3);
                    ConOutFormatMessage (GetLastError(), szSrcPath);
                }
                nErrorLevel = 1;

                /* A locked byte range stops a joined copy: the rest is not done and nothing is copied. A part held
                   open exclusively by another process only fails itself, the next part is copied (Windows 10) */
                if (s_bCopyStopAll && !bAppend)
                {
                    FindClose(hFile);
                    goto CopyDone;
                }
                if (bAppend && s_bCopyStopJoin)
                {
                    bCopyFailed = TRUE;
                    FindClose(hFile);
                    goto CopyDone;
                }
            }

        /* Loop through all wildcard files */
        } while (FindNextFile(hFile, &findBuffer));

        FindClose(hFile);

    /* Loop through all files in src string with a + */
    } while (!bDone);

CopyDone:
    /* A joined copy to an ASCII destination ends in one Ctrl+Z, whatever the parts held (Windows 10) */
    if (bAppend && bJoinStarted && !bCopyFailed && bDestAscii && !IsDeviceName(tmpDestPath))
    {
        HANDLE hDest = CreateFile(tmpDestPath, FILE_APPEND_DATA, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (hDest != INVALID_HANDLE_VALUE)
        {
            CHAR chEof = 0x1A;
            DWORD dwWr;
            WriteFile(hDest, &chEof, sizeof(chEof), &dwWr, NULL);
            CloseHandle(hDest);
        }
    }

    /* print out the number of files copied (a joined copy that failed copied none) */
    ConOutResPrintf(STRING_COPY_FILE, bAppend ? (bCopyFailed ? 0 : 1) : nFiles);

    if (arg != NULL)
        freep(arg);
    cmd_free(partMode);

    /* The error level is also the exit code of "cmd /c copy" */
    return nErrorLevel;
}

#endif /* INCLUDE_CMD_COPY */
