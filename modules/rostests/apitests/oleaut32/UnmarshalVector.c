/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Unmarshalling an array into a vector of the caller with the same or another number of cells
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <objbase.h>
#include <oleauto.h>
#include <propidl.h>
#include <pseh/pseh2.h>

static void init_user_marshal(USER_MARSHAL_CB *umcb, MIDL_STUB_MESSAGE *stub_msg, RPC_MESSAGE *rpc_msg,
                              unsigned char *buffer, ULONG size)
{
    ZeroMemory(rpc_msg, sizeof(*rpc_msg));
    rpc_msg->Buffer = buffer;
    rpc_msg->BufferLength = size;

    ZeroMemory(stub_msg, sizeof(*stub_msg));
    stub_msg->RpcMsg = rpc_msg;
    stub_msg->Buffer = buffer;

    ZeroMemory(umcb, sizeof(*umcb));
    umcb->Flags = MAKELONG(MSHCTX_DIFFERENTMACHINE, NDR_LOCAL_DATA_REPRESENTATION);
    umcb->pStubMsg = stub_msg;
    umcb->Signature = USER_MARSHAL_CB_SIGNATURE;
    umcb->CBType = buffer ? USER_MARSHAL_CB_UNMARSHALL : USER_MARSHAL_CB_BUFFER_SIZE;
}

static SAFEARRAY *create_vector(VARTYPE vt, ULONG count, LONG first)
{
    SAFEARRAY *array = SafeArrayCreateVector(vt, 0, count);
    WCHAR text[32];
    ULONG i;
    void *data;

    ok(array != NULL, "SafeArrayCreateVector failed\n");
    if (!array || FAILED(SafeArrayAccessData(array, &data)))
        return NULL;

    for (i = 0; i < count; i++)
    {
        _snwprintf(text, ARRAYSIZE(text), L"cell %ld", first + i);
        if (vt == VT_I4)
            ((LONG *)data)[i] = first + i;
        else if (vt == VT_BSTR)
            ((BSTR *)data)[i] = SysAllocString(text);
        else
        {
            V_VT(&((VARIANT *)data)[i]) = VT_BSTR;
            V_BSTR(&((VARIANT *)data)[i]) = SysAllocString(text);
        }
    }
    SafeArrayUnaccessData(array);
    return array;
}

static void check_cells(VARTYPE vt, SAFEARRAY *array, ULONG count, LONG first)
{
    WCHAR text[32];
    ULONG i;
    void *data;

    ok(array->cDims == 1, "got %u dimensions\n", array->cDims);
    ok(array->rgsabound[0].cElements == count, "got %lu cells\n", array->rgsabound[0].cElements);
    if (array->rgsabound[0].cElements != count || FAILED(SafeArrayAccessData(array, &data)))
        return;

    for (i = 0; i < count; i++)
    {
        _snwprintf(text, ARRAYSIZE(text), L"cell %ld", first + i);
        if (vt == VT_I4)
            ok(((LONG *)data)[i] == first + i, "got %ld\n", ((LONG *)data)[i]);
        else if (vt == VT_BSTR)
            ok(!lstrcmpW(((BSTR *)data)[i], text), "got %s\n", wine_dbgstr_w(((BSTR *)data)[i]));
        else
            ok(V_VT(&((VARIANT *)data)[i]) == VT_BSTR && !lstrcmpW(V_BSTR(&((VARIANT *)data)[i]), text),
               "wrong value in cell %lu\n", i);
    }
    SafeArrayUnaccessData(array);
}

/* Receive 'received' cells into a vector of the caller that has 'held' cells */
static void test_receive(VARTYPE vt, ULONG held, ULONG received)
{
    USER_MARSHAL_CB umcb;
    MIDL_STUB_MESSAGE stub_msg;
    RPC_MESSAGE rpc_msg;
    SAFEARRAY *source, *target, *old;
    unsigned char *buffer, *end;
    ULONG size, byte;

    winetest_push_context("type %u, %lu cells into %lu", vt, received, held);

    source = create_vector(vt, received, 100);
    target = create_vector(vt, held, 500);
    if (!source || !target)
        goto done;

    init_user_marshal(&umcb, &stub_msg, &rpc_msg, NULL, 0);
    size = LPSAFEARRAY_UserSize(&umcb.Flags, 0, &source);
    buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
    ok(buffer != NULL, "no buffer\n");
    if (!buffer)
        goto done;

    init_user_marshal(&umcb, &stub_msg, &rpc_msg, buffer, size);
    end = LPSAFEARRAY_UserMarshal(&umcb.Flags, buffer, &source);
    ok(end <= buffer + size, "marshalled past the size\n");

    old = target;
    init_user_marshal(&umcb, &stub_msg, &rpc_msg, buffer, size);
    LPSAFEARRAY_UserUnmarshal(&umcb.Flags, buffer, &target);
    ok(target != NULL, "no array\n");
    if (target)
    {
        /* a vector takes what fits in its block, and is replaced by an array with separate data otherwise */
        if (received <= held)
        {
            ok(target == old, "the vector was replaced\n");
            ok(target->fFeatures & FADF_CREATEVECTOR, "got features %#x\n", target->fFeatures);
        }
        else
            ok(!(target->fFeatures & FADF_CREATEVECTOR), "got features %#x\n", target->fFeatures);
        check_cells(vt, target, received, 100);

        /* nothing of the old cells stays in the rest of the block */
        if (received < held && target == old)
        {
            const BYTE *data = target->pvData;

            for (byte = received * target->cbElements; byte < held * target->cbElements; byte++)
            {
                if (data[byte])
                    break;
            }
            ok(byte == held * target->cbElements, "byte %lu of the block is left over\n", byte);
        }
    }
    HeapFree(GetProcessHeap(), 0, buffer);

done:
    SafeArrayDestroy(source);
    SafeArrayDestroy(target);
    winetest_pop_context();
}

/* Marshals 'source' and receives it into '*target'; returns the exception raised, or S_OK */
static HRESULT receive(SAFEARRAY *source, SAFEARRAY **target)
{
    USER_MARSHAL_CB umcb;
    MIDL_STUB_MESSAGE stub_msg;
    RPC_MESSAGE rpc_msg;
    unsigned char *buffer;
    HRESULT hr = S_OK;
    ULONG size;

    init_user_marshal(&umcb, &stub_msg, &rpc_msg, NULL, 0);
    size = LPSAFEARRAY_UserSize(&umcb.Flags, 0, &source);
    buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
    ok(buffer != NULL, "no buffer\n");
    if (!buffer)
        return E_OUTOFMEMORY;

    init_user_marshal(&umcb, &stub_msg, &rpc_msg, buffer, size);
    LPSAFEARRAY_UserMarshal(&umcb.Flags, buffer, &source);

    init_user_marshal(&umcb, &stub_msg, &rpc_msg, buffer, size);
    _SEH2_TRY
    {
        LPSAFEARRAY_UserUnmarshal(&umcb.Flags, buffer, target);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        hr = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    HeapFree(GetProcessHeap(), 0, buffer);
    return hr;
}

/* An array that is the caller's own memory is not freed, neither for an empty reply nor for one with
 * another number of dimensions */
static void test_callers_array(USHORT feature)
{
    struct
    {
        SAFEARRAY array;
        SAFEARRAYBOUND second;
    } own, before;
    LONG data[4] = { 1, 2, 3, 4 };
    SAFEARRAY *source, *target;
    HRESULT hr;

    memset(&own, 0, sizeof(own));
    own.array.cDims = 2;
    own.array.fFeatures = feature;
    own.array.cbElements = sizeof(LONG);
    own.array.pvData = data;
    own.array.rgsabound[0].cElements = 2;
    own.second.cElements = 2;
    before = own;

    source = create_vector(VT_I4, 4, 100);
    target = &own.array;
    hr = receive(source, &target);
    ok(hr == DISP_E_BADCALLEE, "%#x, other dimensions: got %08lx\n", feature, hr);
    ok(target == &own.array && !memcmp(&own, &before, sizeof(own)) && data[0] == 1 && data[3] == 4,
       "%#x, other dimensions: the array was changed\n", feature);
    SafeArrayDestroy(source);

    target = &own.array;
    hr = receive(NULL, &target);
    ok(hr == DISP_E_BADCALLEE, "%#x, empty reply: got %08lx\n", feature, hr);
    ok(target == &own.array && !memcmp(&own, &before, sizeof(own)) && data[0] == 1 && data[3] == 4,
       "%#x, empty reply: the array was changed\n", feature);
}

/* A record description with a given size, for record arrays */
typedef struct
{
    IRecordInfo IRecordInfo_iface;
    ULONG size;
} RecordInfo;

static HRESULT WINAPI Record_QueryInterface(IRecordInfo *iface, REFIID riid, void **ppv)
{
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Record_AddRef(IRecordInfo *iface) { return 2; }
static ULONG WINAPI Record_Release(IRecordInfo *iface) { return 1; }
static HRESULT WINAPI Record_RecordClear(IRecordInfo *iface, void *data) { return S_OK; }

static HRESULT WINAPI Record_GetSize(IRecordInfo *iface, ULONG *size)
{
    *size = CONTAINING_RECORD(iface, RecordInfo, IRecordInfo_iface)->size;
    return S_OK;
}

static IRecordInfoVtbl Record_Vtbl;

static void test_records(BOOL vector)
{
    RecordInfo narrow = { { &Record_Vtbl }, 8 }, wide = { { &Record_Vtbl }, 24 };
    SAFEARRAY *source, *target, *old;
    SAFEARRAYBOUND bound = { 0, 0 };
    BYTE copy[4 * 24];
    HRESULT hr;

    /* 12 records of 8 bytes take as many bytes as 4 of 24 */
    bound.cElements = 12;
    source = SafeArrayCreateEx(VT_RECORD, 1, &bound, &narrow.IRecordInfo_iface);
    bound.cElements = 4;
    target = vector ? SafeArrayCreateVectorEx(VT_RECORD, 0, 4, &wide.IRecordInfo_iface)
                    : SafeArrayCreateEx(VT_RECORD, 1, &bound, &wide.IRecordInfo_iface);
    ok(source && target, "no record array\n");
    if (!source || !target)
        return;

    memset(target->pvData, 0x5a, sizeof(copy));
    memcpy(copy, target->pvData, sizeof(copy));
    old = target;
    hr = receive(source, &target);
    ok(hr == DISP_E_BADCALLEE, "vector %d: got %08lx\n", vector, hr);
    ok(target == old && target->cbElements == 24 && target->rgsabound[0].cElements == 4 &&
       !memcmp(target->pvData, copy, sizeof(copy)), "vector %d: the array was changed\n", vector);

    SafeArrayDestroy(source);
    SafeArrayDestroy(target);
}

START_TEST(UnmarshalVector)
{
    static const VARTYPE types[] = { VT_I4, VT_BSTR, VT_VARIANT };
    ULONG i;

    for (i = 0; i < ARRAYSIZE(types); i++)
    {
        test_receive(types[i], 4, 4);
        test_receive(types[i], 4, 2);
        test_receive(types[i], 4, 8);
    }

    test_callers_array(FADF_AUTO);
    test_callers_array(FADF_STATIC);
    test_callers_array(FADF_EMBEDDED);
    test_callers_array(FADF_FIXEDSIZE);

    Record_Vtbl.QueryInterface = Record_QueryInterface;
    Record_Vtbl.AddRef = Record_AddRef;
    Record_Vtbl.Release = Record_Release;
    Record_Vtbl.RecordClear = Record_RecordClear;
    Record_Vtbl.GetSize = Record_GetSize;
    test_records(FALSE);
    test_records(TRUE);
}
