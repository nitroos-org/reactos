/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     SafeArray creation and resizing with bounds whose data size does not fit in a ULONG
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <oleauto.h>

/* Only the results of the calls are checked; no element is ever accessed */

static void check_create(UINT line, VARTYPE vt, UINT dims, SAFEARRAYBOUND *bounds)
{
    SAFEARRAY *array = SafeArrayCreate(vt, dims, bounds);

    ok_(__FILE__, line)(array == NULL, "SafeArrayCreate succeeded\n");
    if (array)
        SafeArrayDestroy(array);
}

static void check_vector(UINT line, VARTYPE vt, ULONG elements)
{
    SAFEARRAY *array = SafeArrayCreateVector(vt, 0, elements);

    ok_(__FILE__, line)(array == NULL, "SafeArrayCreateVector succeeded\n");
    if (array)
        SafeArrayDestroy(array);
}

static void test_create(void)
{
    SAFEARRAYBOUND bounds[3];

    /* cell count times element size */
    bounds[0].lLbound = 0;
    bounds[0].cElements = 0x40000000;
    check_create(__LINE__, VT_I4, 1, bounds);
    check_vector(__LINE__, VT_I4, 0x40000000);
    check_vector(__LINE__, VT_VARIANT, 0x10000000);

    /* the elements fit, but not together with the array header */
    check_vector(__LINE__, VT_UI1, 0xffffffff);

    /* cell count */
    bounds[0].cElements = 0x10000;
    bounds[1] = bounds[0];
    check_create(__LINE__, VT_UI1, 2, bounds);
    bounds[1].cElements = 0x10001;
    bounds[2] = bounds[0];
    check_create(__LINE__, VT_UI1, 3, bounds);
}

static void test_alloc_data(void)
{
    SAFEARRAY *array;
    HRESULT hr;

    hr = SafeArrayAllocDescriptor(1, &array);
    ok(hr == S_OK, "got %#lx\n", hr);
    if (FAILED(hr))
        return;

    array->cbElements = 4;
    array->rgsabound[0].lLbound = 0;
    array->rgsabound[0].cElements = 0x40000000;
    hr = SafeArrayAllocData(array);
    ok(hr == E_OUTOFMEMORY, "got %#lx\n", hr);
    ok(array->pvData == NULL, "got %p\n", array->pvData);
    if (SUCCEEDED(hr))
        SafeArrayDestroyData(array);
    SafeArrayDestroyDescriptor(array);
}

static void check_redim(UINT line, ULONG elements)
{
    SAFEARRAYBOUND bound;
    SAFEARRAY *array;
    HRESULT hr;

    bound.lLbound = 1;
    bound.cElements = elements;
    array = SafeArrayCreate(VT_I4, 1, &bound);
    ok_(__FILE__, line)(array != NULL, "SafeArrayCreate failed\n");
    if (!array)
        return;

    bound.lLbound = 5;
    bound.cElements = 0x40000000;
    hr = SafeArrayRedim(array, &bound);
    ok_(__FILE__, line)(hr == E_OUTOFMEMORY, "got %#lx\n", hr);
    ok_(__FILE__, line)(array->rgsabound[0].cElements == elements, "got %lu elements\n",
                        array->rgsabound[0].cElements);
    ok_(__FILE__, line)(array->rgsabound[0].lLbound == 1, "got lower bound %ld\n", array->rgsabound[0].lLbound);
    ok_(__FILE__, line)(array->cLocks == 0, "got %lu locks\n", array->cLocks);

    SafeArrayDestroy(array);
}

START_TEST(SafeArraySize)
{
    test_create();
    test_alloc_data();
    check_redim(__LINE__, 2);
    check_redim(__LINE__, 0);
}
