/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A release that reaches its own container again: released once, and nothing freed under the caller
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <oleauto.h>

typedef struct
{
    IUnknown IUnknown_iface;
    LONG refs;
    ULONG releases;
    VARIANT *variant;
    SAFEARRAY *array;
} TEST_OBJECT;

static HRESULT WINAPI object_QueryInterface(IUnknown *iface, REFIID iid, void **out)
{
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI object_AddRef(IUnknown *iface)
{
    TEST_OBJECT *object = CONTAINING_RECORD(iface, TEST_OBJECT, IUnknown_iface);

    return ++object->refs;
}

static ULONG WINAPI object_Release(IUnknown *iface)
{
    TEST_OBJECT *object = CONTAINING_RECORD(iface, TEST_OBJECT, IUnknown_iface);
    ULONG refs = --object->refs;

    /* Clear the container again, once only so that a repeated release cannot recurse */
    if (++object->releases == 1)
    {
        if (object->variant)
            VariantClear(object->variant);
        if (object->array)
            SafeArrayDestroyData(object->array);
    }
    return refs;
}

static IUnknownVtbl object_vtbl = { object_QueryInterface, object_AddRef, object_Release };

static void init_object(TEST_OBJECT *object)
{
    ZeroMemory(object, sizeof(*object));
    object->IUnknown_iface.lpVtbl = &object_vtbl;
    object->refs = 1;
}

#define check_released(object) do { \
        ok((object).releases == 1, "released %lu times\n", (object).releases); \
        ok((object).refs == 0, "got %ld references\n", (object).refs); \
    } while (0)

static void test_variant(VARTYPE vt)
{
    TEST_OBJECT object;
    VARIANT variant;
    HRESULT hr;

    init_object(&object);
    object.variant = &variant;
    V_VT(&variant) = vt;
    V_UNKNOWN(&variant) = &object.IUnknown_iface;

    hr = VariantClear(&variant);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(V_VT(&variant) == VT_EMPTY, "got type %u\n", V_VT(&variant));
    check_released(object);
}

static SAFEARRAY *create_array(TEST_OBJECT *object)
{
    SAFEARRAY *array = SafeArrayCreateVector(VT_UNKNOWN, 0, 1);
    LONG index = 0;
    HRESULT hr;

    ok(array != NULL, "SafeArrayCreateVector failed\n");
    if (!array)
        return NULL;

    hr = SafeArrayPutElement(array, &index, &object->IUnknown_iface);
    ok(hr == S_OK, "got %#lx\n", hr);

    /* The array now holds the only reference */
    object->refs--;
    return array;
}

static void test_variant_array(void)
{
    TEST_OBJECT object;
    VARIANT variant;
    HRESULT hr;

    init_object(&object);
    V_VT(&variant) = VT_ARRAY | VT_UNKNOWN;
    V_ARRAY(&variant) = create_array(&object);
    if (!V_ARRAY(&variant))
        return;
    object.variant = &variant;

    hr = VariantClear(&variant);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(V_VT(&variant) == VT_EMPTY, "got type %u\n", V_VT(&variant));
    check_released(object);
}

static void test_destroy_data(void)
{
    TEST_OBJECT object;
    SAFEARRAY *array;
    HRESULT hr;

    init_object(&object);
    array = create_array(&object);
    if (!array)
        return;
    object.array = array;

    hr = SafeArrayDestroyData(array);
    ok(hr == S_OK, "got %#lx\n", hr);
    check_released(object);

    object.array = NULL;
    SafeArrayDestroy(array);
}

/* Arrays with several cells, reached again from the release of each cell. Every
 * call that would free the array from there must be refused as locked. */

#define MAX_CELLS 8

enum cell_kind { CELL_UNKNOWN, CELL_DISPATCH, CELL_VARIANT, CELL_RECORD };
enum outer_call { CALL_DESTROY, CALL_DESTROY_DATA, CALL_SHRINK, CALL_VARIANT_CLEAR };

typedef struct
{
    IUnknown IUnknown_iface;
    LONG refs;
    ULONG releases;
} CELL_OBJECT;

typedef struct
{
    IUnknown *object;
} CELL_RECORD_DATA;

static CELL_OBJECT cells[MAX_CELLS];
static SAFEARRAY *reached;

static void reach_again(void)
{
    SAFEARRAYBOUND bound = { 0, 0 };
    VARIANT variant;
    HRESULT hr;

    hr = SafeArrayDestroyData(reached);
    ok(hr == DISP_E_ARRAYISLOCKED, "SafeArrayDestroyData: got %#lx\n", hr);
    hr = SafeArrayDestroy(reached);
    ok(hr == DISP_E_ARRAYISLOCKED, "SafeArrayDestroy: got %#lx\n", hr);
    hr = SafeArrayDestroyDescriptor(reached);
    ok(hr == DISP_E_ARRAYISLOCKED, "SafeArrayDestroyDescriptor: got %#lx\n", hr);
    hr = SafeArrayRedim(reached, &bound);
    ok(hr == DISP_E_ARRAYISLOCKED, "SafeArrayRedim: got %#lx\n", hr);

    V_VT(&variant) = VT_ARRAY | VT_VARIANT;
    V_ARRAY(&variant) = reached;
    hr = VariantClear(&variant);
    ok(hr == DISP_E_ARRAYISLOCKED, "VariantClear: got %#lx\n", hr);
    ok(V_VT(&variant) == VT_EMPTY, "got type %u\n", V_VT(&variant));
}

static ULONG WINAPI cell_AddRef(IUnknown *iface)
{
    CELL_OBJECT *object = CONTAINING_RECORD(iface, CELL_OBJECT, IUnknown_iface);

    return ++object->refs;
}

static ULONG WINAPI cell_Release(IUnknown *iface)
{
    CELL_OBJECT *object = CONTAINING_RECORD(iface, CELL_OBJECT, IUnknown_iface);
    ULONG refs = --object->refs;

    if (++object->releases == 1 && reached)
        reach_again();
    return refs;
}

static IUnknownVtbl cell_vtbl = { object_QueryInterface, cell_AddRef, cell_Release };

static void init_cell(CELL_OBJECT *object)
{
    object->IUnknown_iface.lpVtbl = &cell_vtbl;
    object->refs = 1;
    object->releases = 0;
}

static HRESULT WINAPI record_QueryInterface(IRecordInfo *iface, REFIID iid, void **out)
{
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI record_AddRef(IRecordInfo *iface)
{
    return 2;
}

static ULONG WINAPI record_Release(IRecordInfo *iface)
{
    return 1;
}

static HRESULT WINAPI record_RecordClear(IRecordInfo *iface, PVOID data)
{
    CELL_RECORD_DATA *record = data;
    IUnknown *object = record->object;

    record->object = NULL;
    if (object)
        IUnknown_Release(object);
    return S_OK;
}

static HRESULT WINAPI record_GetSize(IRecordInfo *iface, ULONG *size)
{
    *size = sizeof(CELL_RECORD_DATA);
    return S_OK;
}

static IRecordInfoVtbl record_vtbl =
{
    .QueryInterface = record_QueryInterface,
    .AddRef = record_AddRef,
    .Release = record_Release,
    .RecordClear = record_RecordClear,
    .GetSize = record_GetSize,
};

static IRecordInfo record_info = { &record_vtbl };

/* The array owns the only reference to each of the first 'count' objects */
static SAFEARRAY *create_cells(enum cell_kind kind, BOOL vector, ULONG count)
{
    static const VARTYPE types[] = { VT_UNKNOWN, VT_DISPATCH, VT_VARIANT, VT_RECORD };
    SAFEARRAYBOUND bound = { count, 0 };
    SAFEARRAY *array;
    VARTYPE vt = types[kind];
    void *data;
    ULONG i;
    HRESULT hr;

    if (kind == CELL_RECORD)
        array = vector ? SafeArrayCreateVectorEx(vt, 0, count, &record_info)
                       : SafeArrayCreateEx(vt, 1, &bound, &record_info);
    else
        array = vector ? SafeArrayCreateVector(vt, 0, count) : SafeArrayCreate(vt, 1, &bound);
    ok(array != NULL, "no array\n");
    if (!array)
        return NULL;

    hr = SafeArrayAccessData(array, &data);
    ok(hr == S_OK, "got %#lx\n", hr);
    for (i = 0; i < count; i++)
    {
        init_cell(&cells[i]);
        if (kind == CELL_VARIANT)
        {
            V_VT(&((VARIANT *)data)[i]) = VT_UNKNOWN;
            V_UNKNOWN(&((VARIANT *)data)[i]) = &cells[i].IUnknown_iface;
        }
        else if (kind == CELL_RECORD)
            ((CELL_RECORD_DATA *)data)[i].object = &cells[i].IUnknown_iface;
        else
            ((IUnknown **)data)[i] = &cells[i].IUnknown_iface;
    }
    SafeArrayUnaccessData(array);
    return array;
}

static void test_cells(enum cell_kind kind, BOOL vector, ULONG count, enum outer_call call)
{
    SAFEARRAYBOUND bound = { 1, 0 };
    SAFEARRAY *array;
    VARIANT variant;
    ULONG i, released = 0;
    HRESULT hr;

    winetest_push_context("kind %u, vector %u, %lu cells, call %u", kind, vector, count, call);

    array = create_cells(kind, vector, count);
    if (!array)
        goto done;
    reached = array;

    switch (call)
    {
        case CALL_DESTROY:
            hr = SafeArrayDestroy(array);
            break;
        case CALL_DESTROY_DATA:
            hr = SafeArrayDestroyData(array);
            break;
        case CALL_SHRINK:
            hr = SafeArrayRedim(array, &bound);
            break;
        default:
            V_VT(&variant) = VT_ARRAY | VT_VARIANT;
            V_ARRAY(&variant) = array;
            hr = VariantClear(&variant);
            break;
    }
    ok(hr == S_OK, "got %#lx\n", hr);

    if (call == CALL_DESTROY_DATA || call == CALL_SHRINK)
    {
        ok(array->cLocks == 0, "got %lu locks\n", array->cLocks);
        for (i = 0; i < count; i++)
            released += cells[i].releases;
        ok(released == (call == CALL_SHRINK ? count - 1 : count), "got %lu releases\n", released);
        hr = SafeArrayDestroy(array);
        ok(hr == S_OK, "got %#lx\n", hr);
    }
    reached = NULL;

    /* A shortened record array is cleared from its first record: only counted above */
    if (!(kind == CELL_RECORD && call == CALL_SHRINK))
    {
        for (i = 0; i < count; i++)
            check_released(cells[i]);
    }

done:
    winetest_pop_context();
}

/* The target's old objects reach the target while it is being copied to */
static void test_copy_data(BOOL vector, ULONG count)
{
    SAFEARRAY *source, *target;
    ULONG i;
    HRESULT hr;

    source = SafeArrayCreateVector(VT_UNKNOWN, 0, count);
    target = create_cells(CELL_UNKNOWN, vector, count);
    ok(source != NULL, "no array\n");
    if (!source || !target)
        return;

    reached = target;
    hr = SafeArrayCopyData(source, target);
    ok(hr == S_OK, "got %#lx\n", hr);
    reached = NULL;

    ok(target->cLocks == 0, "got %lu locks\n", target->cLocks);
    for (i = 0; i < count; i++)
        check_released(cells[i]);
    SafeArrayDestroy(source);
    SafeArrayDestroy(target);
}

typedef struct
{
    IUnknown IUnknown_iface;
    LONG refs;
    ULONG releases;
    SAFEARRAY *array;
    IUnknown *next;
} PUT_OBJECT;

static ULONG WINAPI put_AddRef(IUnknown *iface)
{
    PUT_OBJECT *object = CONTAINING_RECORD(iface, PUT_OBJECT, IUnknown_iface);

    return ++object->refs;
}

static ULONG WINAPI put_Release(IUnknown *iface)
{
    PUT_OBJECT *object = CONTAINING_RECORD(iface, PUT_OBJECT, IUnknown_iface);
    ULONG refs = --object->refs;
    LONG index = 1;

    if (++object->releases == 1 && object->array)
        SafeArrayPutElement(object->array, &index, object->next);
    return refs;
}

static IUnknownVtbl put_vtbl = { object_QueryInterface, put_AddRef, put_Release };

/* The release of a replaced object puts to the same cell again */
static void test_put_element(void)
{
    PUT_OBJECT first = { { &put_vtbl }, 1 }, second = { { &put_vtbl }, 1 }, third = { { &put_vtbl }, 1 };
    SAFEARRAY *array = SafeArrayCreateVector(VT_UNKNOWN, 0, 3);
    LONG index = 1;
    HRESULT hr;

    ok(array != NULL, "no array\n");
    if (!array)
        return;

    hr = SafeArrayPutElement(array, &index, &first.IUnknown_iface);
    ok(hr == S_OK, "got %#lx\n", hr);
    first.array = array;
    first.next = &third.IUnknown_iface;

    hr = SafeArrayPutElement(array, &index, &second.IUnknown_iface);
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(first.releases == 1, "released %lu times\n", first.releases);
    ok(first.refs == 1, "got %ld references\n", first.refs);
    ok(second.releases == 1, "released %lu times\n", second.releases);
    ok(second.refs == 1, "got %ld references\n", second.refs);
    ok(third.refs == 2, "got %ld references\n", third.refs);

    SafeArrayDestroy(array);
    ok(third.refs == 1, "got %ld references\n", third.refs);
}

/* A release that unlocks the array it is released from, without a lock of its own */
static HRESULT unlock_hr;

static ULONG WINAPI unlocking_Release(IUnknown *iface)
{
    CELL_OBJECT *object = CONTAINING_RECORD(iface, CELL_OBJECT, IUnknown_iface);
    ULONG refs = --object->refs;
    HRESULT hr;

    if (++object->releases == 1 && reached)
    {
        unlock_hr = SafeArrayUnlock(reached);
        hr = SafeArrayDestroy(reached);
        ok(hr == DISP_E_ARRAYISLOCKED, "SafeArrayDestroy after the unlock: got %#lx\n", hr);
    }
    return refs;
}

static IUnknownVtbl unlocking_vtbl = { object_QueryInterface, cell_AddRef, unlocking_Release };

static void test_surplus_unlock(void)
{
    CELL_OBJECT object = { { &unlocking_vtbl }, 1, 0 };
    SAFEARRAY *array;
    IUnknown **data;
    HRESULT hr;
    ULONG i;

    array = SafeArrayCreateVector(VT_UNKNOWN, 0, 2);
    ok(array != NULL, "no array\n");
    if (!array)
        return;
    SafeArrayAccessData(array, (void **)&data);
    data[0] = &object.IUnknown_iface;
    SafeArrayUnaccessData(array);

    reached = array;
    unlock_hr = E_FAIL;
    hr = SafeArrayDestroyData(array);
    reached = NULL;
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(object.releases == 1, "released %lu times\n", object.releases);
    ok(unlock_hr == E_UNEXPECTED, "SafeArrayUnlock: got %#lx\n", unlock_hr);
    ok(array->cLocks == 0, "got %lu locks\n", array->cLocks);

    hr = SafeArrayUnlock(array);
    ok(hr == E_UNEXPECTED, "got %#lx\n", hr);
    ok(array->cLocks == 0, "got %lu locks\n", array->cLocks);

    /* the most locks an array takes */
    for (i = 0; i < 0xffff; i++)
    {
        if (SafeArrayLock(array) != S_OK)
            break;
    }
    ok(i == 0xffff, "got %lu locks\n", i);
    hr = SafeArrayLock(array);
    ok(hr == E_UNEXPECTED, "got %#lx\n", hr);
    ok(array->cLocks == 0xffff, "got %lu locks\n", array->cLocks);
    while (i--)
        SafeArrayUnlock(array);
    ok(array->cLocks == 0, "got %lu locks\n", array->cLocks);

    SafeArrayDestroy(array);
}

/* A record info whose release reaches the descriptor that is being destroyed */
static ULONG record_clears;
static BOOL record_destroying;

static HRESULT WINAPI reaching_QueryInterface(IRecordInfo *iface, REFIID riid, void **out)
{
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI reaching_AddRef(IRecordInfo *iface) { return 2; }

static ULONG WINAPI reaching_Release(IRecordInfo *iface)
{
    HRESULT hr;

    if (record_destroying && reached)
    {
        record_destroying = FALSE;
        hr = SafeArrayDestroyDescriptor(reached);
        ok(hr == DISP_E_ARRAYISLOCKED, "SafeArrayDestroyDescriptor: got %#lx\n", hr);
    }
    return 1;
}

static HRESULT WINAPI reaching_RecordClear(IRecordInfo *iface, void *data)
{
    record_clears++;
    return S_OK;
}

static HRESULT WINAPI reaching_GetSize(IRecordInfo *iface, ULONG *size)
{
    *size = 8;
    return S_OK;
}

static IRecordInfoVtbl reaching_vtbl;

static void test_destroy_descriptor(BOOL vector)
{
    IRecordInfo info = { &reaching_vtbl };
    SAFEARRAYBOUND bound = { 3, 0 };
    SAFEARRAY *array;
    HRESULT hr;

    array = vector ? SafeArrayCreateVectorEx(VT_RECORD, 0, 3, &info)
                   : SafeArrayCreateEx(VT_RECORD, 1, &bound, &info);
    ok(array != NULL, "no array\n");
    if (!array)
        return;
    if (!vector)
        SafeArrayDestroyData(array);

    record_clears = 0;
    record_destroying = TRUE;
    reached = array;
    hr = SafeArrayDestroyDescriptor(array);
    reached = NULL;
    ok(hr == S_OK, "got %#lx\n", hr);
    ok(record_clears == (vector ? 3 : 0), "%lu records cleared\n", record_clears);
}

START_TEST(VariantClearOrder)
{
    static const ULONG counts[] = { 3, 8 };
    enum cell_kind kind;
    enum outer_call call;
    BOOL vector;
    ULONG i;

    test_variant(VT_UNKNOWN);
    test_variant(VT_DISPATCH);
    test_variant_array();
    test_destroy_data();
    test_put_element();
    test_surplus_unlock();

    reaching_vtbl.QueryInterface = reaching_QueryInterface;
    reaching_vtbl.AddRef = reaching_AddRef;
    reaching_vtbl.Release = reaching_Release;
    reaching_vtbl.RecordClear = reaching_RecordClear;
    reaching_vtbl.GetSize = reaching_GetSize;
    test_destroy_descriptor(FALSE);
    test_destroy_descriptor(TRUE);

    for (i = 0; i < ARRAYSIZE(counts); i++)
    {
        for (vector = FALSE; vector <= TRUE; vector++)
        {
            for (kind = CELL_UNKNOWN; kind <= CELL_RECORD; kind++)
            {
                for (call = CALL_DESTROY; call <= CALL_VARIANT_CLEAR; call++)
                    test_cells(kind, vector, counts[i], call);
            }
            test_copy_data(vector, counts[i]);
        }
    }
}
