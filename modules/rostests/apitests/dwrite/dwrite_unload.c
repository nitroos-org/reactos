/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Unloading dwrite.dll while the shared factory, its system font collection and its system font
 *              fallback exist releases them in the DLL's detach routine: that must not touch freed memory
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <dwrite_2.h>

#include "wine/test.h"

static LONG access_violations;

static LONG CALLBACK count_access_violations(EXCEPTION_POINTERS *info)
{
    /* The loader catches an exception of a detach routine and goes on, so the unload itself looks fine:
     * the first-chance exception is the only trace. */
    if (info->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION)
        InterlockedIncrement(&access_violations);
    return EXCEPTION_CONTINUE_SEARCH;
}

START_TEST(dwrite_unload)
{
    typedef HRESULT (WINAPI *create_factory_t)(DWRITE_FACTORY_TYPE, REFIID, IUnknown **);
    create_factory_t create_factory;
    IDWriteFontCollection *collection;
    IDWriteFontFallback *fallback;
    IDWriteFactory2 *factory2;
    IDWriteFactory *factory;
    PVOID handler;
    HMODULE dwrite;
    ULONG refs;
    HRESULT hr;

    dwrite = LoadLibraryW(L"dwrite.dll");
    if (!dwrite)
    {
        skip("dwrite.dll is not available\n");
        return;
    }
    create_factory = (create_factory_t)GetProcAddress(dwrite, "DWriteCreateFactory");
    ok(create_factory != NULL, "DWriteCreateFactory not found\n");

    hr = create_factory(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory, (IUnknown **)&factory);
    ok(hr == S_OK, "DWriteCreateFactory failed, hr %#lx\n", hr);

    hr = IDWriteFactory_GetSystemFontCollection(factory, &collection, FALSE);
    ok(hr == S_OK, "GetSystemFontCollection failed, hr %#lx\n", hr);

    hr = IDWriteFactory_QueryInterface(factory, &IID_IDWriteFactory2, (void **)&factory2);
    ok(hr == S_OK, "QueryInterface(IDWriteFactory2) failed, hr %#lx\n", hr);
    hr = IDWriteFactory2_GetSystemFontFallback(factory2, &fallback);
    ok(hr == S_OK, "GetSystemFontFallback failed, hr %#lx\n", hr);

    /* The program lets go of everything it has: what is left belongs to the DLL. */
    IDWriteFontFallback_Release(fallback);
    IDWriteFactory2_Release(factory2);
    IDWriteFontCollection_Release(collection);
    refs = IDWriteFactory_Release(factory);
    ok(refs == 1, "the shared factory has %lu references\n", refs);

    handler = AddVectoredExceptionHandler(1, count_access_violations);
    ok(handler != NULL, "AddVectoredExceptionHandler failed, error %lu\n", GetLastError());

    ok(FreeLibrary(dwrite), "FreeLibrary failed, error %lu\n", GetLastError());
    if (GetModuleHandleW(L"dwrite.dll"))
        skip("dwrite.dll is still loaded: nothing was unloaded\n");
    else
        ok(access_violations == 0, "unloading dwrite.dll raised %ld access violations\n", access_violations);

    RemoveVectoredExceptionHandler(handler);
}
