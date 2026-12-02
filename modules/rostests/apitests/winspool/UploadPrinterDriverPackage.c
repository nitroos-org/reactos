/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tests for UploadPrinterDriverPackageA/UploadPrinterDriverPackageW
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winspool.h>

typedef HRESULT (WINAPI *PUPLOADA)(LPCSTR, LPCSTR, LPCSTR, DWORD, HWND, LPSTR, PULONG);
typedef HRESULT (WINAPI *PUPLOADW)(LPCWSTR, LPCWSTR, LPCWSTR, DWORD, HWND, LPWSTR, PULONG);

START_TEST(UploadPrinterDriverPackage)
{
    HMODULE hWinspool = LoadLibraryW(L"winspool.drv");
    PUPLOADA pUploadA;
    PUPLOADW pUploadW;
    WCHAR wszDest[MAX_PATH];
    CHAR szDest[MAX_PATH];
    ULONG cchDest;
    HRESULT hr;

    ok(hWinspool != NULL, "Could not load winspool.drv, error %lu\n", GetLastError());
    if (!hWinspool)
        return;

    /* A module that imports these functions (installer custom actions do) does not load without the exports. */
    pUploadA = (PUPLOADA)GetProcAddress(hWinspool, "UploadPrinterDriverPackageA");
    pUploadW = (PUPLOADW)GetProcAddress(hWinspool, "UploadPrinterDriverPackageW");
    ok(pUploadA != NULL, "UploadPrinterDriverPackageA is not exported\n");
    ok(pUploadW != NULL, "UploadPrinterDriverPackageW is not exported\n");

    /* A package that does not exist is not uploaded: any implementation reports a failure. */
    if (pUploadW)
    {
        cchDest = RTL_NUMBER_OF(wszDest);
        wszDest[0] = L'\0';
        hr = pUploadW(NULL, L"C:\\no\\such\\folder\\package.inf", NULL, 0, NULL, wszDest, &cchDest);
        ok(FAILED(hr), "UploadPrinterDriverPackageW of a missing INF returned 0x%08lx\n", hr);
    }

    if (pUploadA)
    {
        cchDest = RTL_NUMBER_OF(szDest);
        szDest[0] = '\0';
        hr = pUploadA(NULL, "C:\\no\\such\\folder\\package.inf", NULL, 0, NULL, szDest, &cchDest);
        ok(FAILED(hr), "UploadPrinterDriverPackageA of a missing INF returned 0x%08lx\n", hr);
    }

    FreeLibrary(hWinspool);
}
