/*
 * PROJECT:     ReactOS Local Spooler API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tests for the checks of Print Job files (the checker is built into this test)
 * COPYRIGHT:   Copyright 2027 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include <apitest.h>

#include <stddef.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>

#include <shadowfile.h>

#define MAX_IMAGE 1024

static BYTE Image[MAX_IMAGE];
static DWORD cbImage;

static DWORD
Append(const void* pData, DWORD cbData)
{
    DWORD dwOffset = cbImage;

    memcpy(&Image[cbImage], pData, cbData);
    cbImage += cbData;
    return dwOffset;
}

#define APPEND_STRING(s) Append(s, sizeof(s))

/* Builds a Shadow File in the way the spooler writes it, with the user name at the end. */
static void
BuildImage(WORD cbDriverExtra)
{
    PSHD_HEADER pHeader = (PSHD_HEADER)Image;
    BYTE DevMode[sizeof(DEVMODEW) + 8] = { 0 };
    PDEVMODEW pDevMode = (PDEVMODEW)DevMode;

    memset(Image, 0, sizeof(Image));
    cbImage = sizeof(SHD_HEADER);
    pHeader->dwSignature = SHD_WIN2003_SIGNATURE;
    pHeader->cbHeader = sizeof(SHD_HEADER);
    pDevMode->dmSize = sizeof(DEVMODEW);
    pDevMode->dmDriverExtra = cbDriverExtra;

    pHeader->offDatatype = APPEND_STRING(L"RAW");
    pHeader->offDevMode = Append(DevMode, sizeof(DEVMODEW) + cbDriverExtra);
    pHeader->offDriverName = APPEND_STRING(L"Driver");
    pHeader->offMachineName = APPEND_STRING(L"\\\\Machine");
    pHeader->offPrinterName = APPEND_STRING(L"Printer");
    pHeader->offPrintProcessor = APPEND_STRING(L"winprint");
    pHeader->offDocumentName = APPEND_STRING(L"Document");
    pHeader->offNotifyName = APPEND_STRING(L"Notify");
    pHeader->offPrintProcessorParameters = APPEND_STRING(L"Parameters");
    pHeader->offUserName = APPEND_STRING(L"User");
}

/* Checks a copy of the image in a buffer of exactly the given size. */
static BOOL
Check(DWORD cbSize)
{
    PBYTE pCopy;
    BOOL bResult;

    pCopy = HeapAlloc(GetProcessHeap(), 0, cbSize);
    memcpy(pCopy, Image, cbSize);
    bResult = IsShadowFileComplete((const SHD_HEADER*)pCopy, cbSize);
    HeapFree(GetProcessHeap(), 0, pCopy);
    return bResult;
}

static void
TestContents(void)
{
    static const struct
    {
        const char* pszName;
        size_t Offset;
        BOOL bOptional;
    }
    Fields[] =
    {
#define FIELD(name, optional) { #name, offsetof(SHD_HEADER, name), optional }
        FIELD(offDevMode, FALSE),
        FIELD(offPrinterName, FALSE),
        FIELD(offPrintProcessor, FALSE),
        FIELD(offDatatype, FALSE),
        FIELD(offMachineName, FALSE),
        FIELD(offDocumentName, TRUE),
        FIELD(offNotifyName, TRUE),
        FIELD(offPrintProcessorParameters, TRUE),
        FIELD(offUserName, TRUE),
        FIELD(offDriverName, TRUE),
        FIELD(offPort, TRUE),
#undef FIELD
    };
    PSHD_HEADER pHeader = (PSHD_HEADER)Image;
    PDEVMODEW pDevMode;
    DWORD cbSize, dwAccepted, i, j;
    DWORD* pdwField;
    DWORD dwSaved;

    BuildImage(0);
    ok(Check(cbImage), "Complete file refused\n");
    BuildImage(3);
    ok(Check(cbImage), "File with an odd number of driver bytes refused\n");

    /* Every shorter file lacks something. */
    BuildImage(0);
    dwAccepted = 0;
    for (cbSize = 1; cbSize < cbImage; cbSize++)
    {
        if (Check(cbSize))
            dwAccepted++;
    }
    ok(dwAccepted == 0, "%lu shortened files accepted\n", dwAccepted);

    for (i = 0; i < ARRAYSIZE(Fields); i++)
    {
        DWORD Values[] = { 1, sizeof(SHD_HEADER) - 2, 0, 0, 0x80000000, 0xFFFFFFFE };

        BuildImage(0);
        Values[2] = cbImage - 1;
        Values[3] = cbImage;
        pdwField = (DWORD*)&Image[Fields[i].Offset];
        dwSaved = *pdwField;

        for (j = 0; j < ARRAYSIZE(Values); j++)
        {
            *pdwField = Values[j];
            ok(!Check(cbImage), "%s = 0x%lx accepted\n", Fields[i].pszName, Values[j]);
        }

        *pdwField = 0;
        ok(Check(cbImage) == Fields[i].bOptional, "%s = 0 gave %d\n", Fields[i].pszName, !Fields[i].bOptional);
        *pdwField = dwSaved;
    }

    BuildImage(0);
    memset(&Image[cbImage - sizeof(WCHAR)], 'x', sizeof(WCHAR));
    ok(!Check(cbImage), "Unterminated string accepted\n");

    BuildImage(0);
    pDevMode = (PDEVMODEW)&Image[pHeader->offDevMode];
    pDevMode->dmSize = 0xFFFF;
    ok(!Check(cbImage), "Too large dmSize accepted\n");
    pDevMode->dmSize = 8;
    ok(!Check(cbImage), "Too small dmSize accepted\n");
    pDevMode->dmSize = sizeof(DEVMODEW);
    pDevMode->dmDriverExtra = 0xFFFF;
    ok(!Check(cbImage), "Too large dmDriverExtra accepted\n");

    BuildImage(0);
    pHeader->offSecurityDescriptor = sizeof(SHD_HEADER);
    pHeader->cbSecurityDescriptor = cbImage - sizeof(SHD_HEADER);
    ok(Check(cbImage), "Security descriptor inside the file refused\n");
    pHeader->cbSecurityDescriptor++;
    ok(!Check(cbImage), "Security descriptor longer than the file accepted\n");
    pHeader->cbSecurityDescriptor = 0xFFFFFFFF;
    ok(!Check(cbImage), "Huge cbSecurityDescriptor accepted\n");

    BuildImage(0);
    pHeader->dwSignature++;
    ok(!Check(cbImage), "Wrong signature accepted\n");

    BuildImage(0);
    pHeader->cbHeader--;
    ok(!Check(cbImage), "Wrong header size accepted\n");
}

static void
TestLimits(void)
{
    static const struct
    {
        PCWSTR pwszName;
        DWORD dwJobID;
    }
    Names[] =
    {
        { L"00001.SHD", 1 }, { L"99999.shd", 99999 }, { L"00000.SHD", 0 }, { L"5.SHD", 0 },
        { L"+0005.SHD", 0 }, { L" 0005.SHD", 0 }, { L"-0005.SHD", 0 }, { L"000005.SHD", 0 },
        { L"00005.SHDX", 0 }, { L"00005.SPL", 0 }, { L"0000x.SHD", 0 }, { L"", 0 }
    };
    PBYTE pLarge;
    DWORD dwJobID, i;
    BOOL bResult;

    for (i = 0; i < ARRAYSIZE(Names); i++)
    {
        dwJobID = 0;
        bResult = ParseShadowFileName(Names[i].pwszName, &dwJobID);
        ok(bResult == (Names[i].dwJobID != 0) && dwJobID == Names[i].dwJobID,
           "Name %lu gave %d, job %lu\n", i, bResult, dwJobID);
    }

    BuildImage(0);
    pLarge = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MAX_SHADOW_FILE_SIZE + 1);
    if (!pLarge)
    {
        skip("Out of memory\n");
        return;
    }

    memcpy(pLarge, Image, cbImage);
    ok(IsShadowFileComplete((const SHD_HEADER*)pLarge, MAX_SHADOW_FILE_SIZE), "File of the largest size refused\n");
    ok(!IsShadowFileComplete((const SHD_HEADER*)pLarge, MAX_SHADOW_FILE_SIZE + 1), "Too large file accepted\n");
    HeapFree(GetProcessHeap(), 0, pLarge);
}

static BOOL
CreatePlainFile(PCWSTR pwszPath)
{
    HANDLE hFile;

    hFile = CreateFileW(pwszPath, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;

    CloseHandle(hFile);
    return TRUE;
}

static BOOL
CanOpen(PCWSTR pwszPath)
{
    HANDLE hFile;

    hFile = OpenJobFile(pwszPath, GENERIC_READ, FILE_SHARE_READ);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;

    CloseHandle(hFile);
    return TRUE;
}

/* Writes a file anew and returns its size afterwards, or INVALID_FILE_SIZE when it was not opened */
static DWORD
WriteAnew(PCWSTR pwszPath, DWORD cbData)
{
    HANDLE hFile;
    DWORD cbWritten, cbSize;

    hFile = OpenJobFileForWriting(pwszPath);
    if (hFile == INVALID_HANDLE_VALUE)
        return INVALID_FILE_SIZE;

    if (!WriteFile(hFile, "0123456789", cbData, &cbWritten, NULL) || cbWritten != cbData)
        cbSize = INVALID_FILE_SIZE;
    else
        cbSize = GetFileSize(hFile, NULL);

    CloseHandle(hFile);
    return cbSize;
}

/* pwszFile is an existing empty file, pwszSecond is not there */
static void
TestWriting(PCWSTR pwszFile, PCWSTR pwszSecond)
{
    ok(WriteAnew(pwszFile, 10) == 10, "File not written, error %lu\n", GetLastError());
    ok(WriteAnew(pwszFile, 4) == 4, "File not written anew, error %lu\n", GetLastError());
    ok(WriteAnew(pwszSecond, 3) == 3, "New file not written, error %lu\n", GetLastError());
    DeleteFileW(pwszSecond);

    if (CreateHardLinkW(pwszSecond, pwszFile, NULL))
    {
        HANDLE hFile;

        ok(WriteAnew(pwszFile, 2) == INVALID_FILE_SIZE, "File with two links opened for writing\n");
        hFile = CreateFileW(pwszSecond, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        ok(GetFileSize(hFile, NULL) == 4, "File with two links was changed\n");
        CloseHandle(hFile);
        DeleteFileW(pwszSecond);
    }
    else
    {
        skip("CreateHardLinkW failed with error %lu\n", GetLastError());
    }
}

static void
TestFiles(void)
{
    WCHAR wszTemp[MAX_PATH], wszDirectory[MAX_PATH], wszFile[MAX_PATH], wszSecond[MAX_PATH], wszSubDirectory[MAX_PATH];

    GetTempPathW(ARRAYSIZE(wszTemp), wszTemp);
    wsprintfW(wszDirectory, L"%sshadowfile-%lu", wszTemp, GetCurrentProcessId());
    if (!CreateDirectoryW(wszDirectory, NULL))
    {
        skip("Cannot create a test directory, error %lu\n", GetLastError());
        return;
    }

    wsprintfW(wszFile, L"%s\\00001.SPL", wszDirectory);
    wsprintfW(wszSecond, L"%s\\second", wszDirectory);
    wsprintfW(wszSubDirectory, L"%s\\00002.SPL", wszDirectory);

    ok(IsSpoolFileUsable(wszFile), "Missing file refused\n");
    ok(!CanOpen(wszFile), "Missing file opened\n");

    ok(CreatePlainFile(wszFile), "CreatePlainFile failed with error %lu\n", GetLastError());
    ok(IsSpoolFileUsable(wszFile), "Plain file refused\n");
    ok(CanOpen(wszFile), "Plain file not opened, error %lu\n", GetLastError());

    if (CreateHardLinkW(wszSecond, wszFile, NULL))
    {
        ok(!IsSpoolFileUsable(wszFile), "File with two links accepted\n");
        ok(!CanOpen(wszFile), "File with two links opened\n");
        DeleteFileW(wszSecond);
        ok(CanOpen(wszFile), "File with one link again not opened, error %lu\n", GetLastError());
    }
    else
    {
        skip("CreateHardLinkW failed with error %lu\n", GetLastError());
    }

    TestWriting(wszFile, wszSecond);

    ok(CreateDirectoryW(wszSubDirectory, NULL), "CreateDirectoryW failed with error %lu\n", GetLastError());
    ok(!IsSpoolFileUsable(wszSubDirectory), "Directory accepted\n");
    ok(!CanOpen(wszSubDirectory), "Directory opened\n");
    ok(OpenJobFileForWriting(wszSubDirectory) == INVALID_HANDLE_VALUE, "Directory opened for writing\n");

    RemoveDirectoryW(wszSubDirectory);
    DeleteFileW(wszFile);
    RemoveDirectoryW(wszDirectory);
}

START_TEST(shadowfile)
{
    TestContents();
    TestLimits();
    TestFiles();
}
