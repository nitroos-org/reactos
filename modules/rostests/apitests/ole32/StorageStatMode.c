/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The mode IStorage::Stat reports for a temporary storage
 */

#include <apitest.h>

#define COBJMACROS
#include <objbase.h>
#include <ole2.h>

#define ELEMENT_MODE (STGM_READWRITE | STGM_SHARE_EXCLUSIVE)

static void test_temporary(const char *name, DWORD transacted)
{
    IStorage *stg = NULL;
    IStream *stm;
    STATSTG stat;
    HRESULT hr;

    winetest_push_context("%s", name);

    hr = StgCreateDocfile(NULL, ELEMENT_MODE | STGM_CREATE | STGM_DELETEONRELEASE | transacted, 0, &stg);
    ok(hr == S_OK, "StgCreateDocfile returned %#lx\n", hr);
    if (FAILED(hr))
    {
        winetest_pop_context();
        return;
    }

    memset(&stat, 0, sizeof(stat));
    hr = IStorage_Stat(stg, &stat, STATFLAG_NONAME);
    ok(hr == S_OK, "Stat returned %#lx\n", hr);
    ok(stat.grfMode == (ELEMENT_MODE | transacted), "the mode is %#lx\n", stat.grfMode);

    /* A program can use that mode for a stream of its own */
    stm = NULL;
    hr = IStorage_CreateStream(stg, L"stream", (stat.grfMode & ~STGM_TRANSACTED) | STGM_CREATE, 0, 0, &stm);
    ok(hr == S_OK, "CreateStream returned %#lx\n", hr);
    if (stm)
        IStream_Release(stm);

    /* The flag itself is not for a stream */
    stm = NULL;
    hr = IStorage_CreateStream(stg, L"other", ELEMENT_MODE | STGM_DELETEONRELEASE, 0, 0, &stm);
    ok(hr == STG_E_INVALIDFUNCTION, "CreateStream returned %#lx\n", hr);
    if (stm)
        IStream_Release(stm);

    IStorage_Release(stg);
    winetest_pop_context();
}

START_TEST(StorageStatMode)
{
    test_temporary("direct", STGM_DIRECT);
    test_temporary("transacted", STGM_TRANSACTED);
}
