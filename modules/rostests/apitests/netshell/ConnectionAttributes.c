/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GetAttributesOf of the network connections folder returns for items that are not connections
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The results for such items are printed and not checked: they are not measured on Windows.
 */

#define COBJMACROS
#include <apitest.h>
#include <shlobj.h>

#define WAIT_MS 10000

static const CLSID CLSID_Connections =
    { 0x7007ACC7, 0x3202, 0x11D1, { 0xAA, 0xD2, 0x00, 0x80, 0x5F, 0xC1, 0x27, 0x0E } };

/* Two items of another folder: one is too short for a connection, one is long enough and has another signature */
static struct { USHORT cb; BYTE Data[6]; USHORT End; } Short = { 8, { 1, 2, 3, 4, 5, 6 }, 0 };
static struct { USHORT cb; BYTE Data[126]; USHORT End; } Long = { 128, { 1, 2, 3, 4, 5, 6 }, 0 };

static volatile LONG Returned;
static HRESULT CreateResult;

/* The folder is used by one thread only. A call that does not return keeps that thread, not the test */
static DWORD WINAPI FolderThread(PVOID Context)
{
    LPCITEMIDLIST One[] = { (LPCITEMIDLIST)&Short };
    LPCITEMIDLIST Two[] = { (LPCITEMIDLIST)&Long, (LPCITEMIDLIST)&Short };
    LPCITEMIDLIST Mixed[3] = { (LPCITEMIDLIST)&Long, NULL, (LPCITEMIDLIST)&Short };
    LPITEMIDLIST Item = NULL;
    IShellFolder *Folder = NULL;
    IEnumIDList *Items = NULL;
    SFGAOF Alone, Attributes;
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    CreateResult = CoCreateInstance(&CLSID_Connections, NULL, CLSCTX_INPROC_SERVER, &IID_IShellFolder, (void **)&Folder);
    if (CreateResult == S_OK)
    {
        Attributes = SFGAO_CANRENAME | SFGAO_HASPROPSHEET;
        hr = IShellFolder_GetAttributesOf(Folder, 1, One, &Attributes);
        trace("one other item: %lx, attributes %lx\n", hr, Attributes);
        InterlockedIncrement(&Returned);

        Attributes = SFGAO_CANRENAME | SFGAO_HASPROPSHEET;
        hr = IShellFolder_GetAttributesOf(Folder, 2, Two, &Attributes);
        trace("two other items: %lx, attributes %lx\n", hr, Attributes);
        InterlockedIncrement(&Returned);

        /* A connection between two of them */
        hr = IShellFolder_EnumObjects(Folder, NULL, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS, &Items);
        if (hr == S_OK && IEnumIDList_Next(Items, 1, &Item, NULL) == S_OK)
        {
            Alone = SFGAO_CANRENAME;
            Mixed[1] = Item;
            hr = IShellFolder_GetAttributesOf(Folder, 1, &Mixed[1], &Alone);
            ok(hr == S_OK, "the connection alone: %lx\n", hr);
            Attributes = SFGAO_CANRENAME;
            hr = IShellFolder_GetAttributesOf(Folder, 3, Mixed, &Attributes);
            trace("a connection between two other items: %lx, attributes %lx, alone %lx\n", hr, Attributes, Alone);
            if (is_reactos())
                ok((Attributes & SFGAO_CANRENAME) == (Alone & SFGAO_CANRENAME), "the connection was not looked at: %lx, %lx\n",
                   Attributes, Alone);
            CoTaskMemFree(Item);
        }
        else
        {
            skip("no connections\n");
        }
        if (Items)
            IEnumIDList_Release(Items);
        InterlockedIncrement(&Returned);
        IShellFolder_Release(Folder);
    }
    CoUninitialize();
    return 0;
}

START_TEST(ConnectionAttributes)
{
    BOOL Wow64 = FALSE;
    HANDLE Thread;
    DWORD Wait;

    Thread = CreateThread(NULL, 0, FolderThread, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        return;
    Wait = WaitForSingleObject(Thread, WAIT_MS);
    ok(Wait == WAIT_OBJECT_0, "GetAttributesOf did not return, %ld calls did\n", Returned);
    CloseHandle(Thread);
    if (Wait != WAIT_OBJECT_0)
        return;

    /* The folder may be registered for 64-bit programs only */
    IsWow64Process(GetCurrentProcess(), &Wow64);
    if (Wow64 && CreateResult == REGDB_E_CLASSNOTREG)
        skip("no network connections folder for 32-bit programs\n");
    else
        ok(CreateResult == S_OK && Returned == 3, "the folder: %lx, %ld calls returned\n", CreateResult, Returned);
}
