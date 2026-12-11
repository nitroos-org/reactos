/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the Windows Runtime classes Windows.Data.Json.JsonObject, JsonArray and JsonValue
 *              (windows.web.dll): parsing and stringifying, numbers, strings, malformed documents, the collection
 *              interfaces, error codes, a loop over mutated documents
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The interfaces, their IIDs and the member order are those of the public Windows Runtime IDL of Wine
 * (include/windows.data.json.idl); the contract is the public documentation of the Windows.Data.Json namespace on
 * learn.microsoft.com. Where that documentation is silent the tests pin the behaviour this implementation chose, and
 * say so in a comment (they are not measurements of Windows).
 */

#define COBJMACROS
#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <objbase.h>
#include <initguid.h>
#include <winstring.h>
#include <roapi.h>
#include <activation.h>

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include <windows.foundation.h>
#define WIDL_using_Windows_Data_Json
#include <windows.data.json.h>

#define CLASS_OBJECT L"Windows.Data.Json.JsonObject"
#define CLASS_ARRAY L"Windows.Data.Json.JsonArray"
#define CLASS_VALUE L"Windows.Data.Json.JsonValue"
#define CLASS_ERROR L"Windows.Data.Json.JsonError"

static BOOL Inited;
static BOOL Available;
static IJsonValueStatics *Statics;

static HSTRING mkstr(const WCHAR *text, UINT32 len)
{
    HSTRING str = NULL;
    HRESULT hr = WindowsCreateString(text, len, &str);
    ok(hr == S_OK, "WindowsCreateString returned %lx\n", hr);
    return str;
}

static HSTRING mkstrz(const WCHAR *text)
{
    return mkstr(text, (UINT32)wcslen(text));
}

/* the text of an HSTRING as a new buffer; free() it */
static WCHAR *dup_text(HSTRING str, UINT32 *plen)
{
    UINT32 len;
    const WCHAR *raw = WindowsGetStringRawBuffer(str, &len);
    WCHAR *copy = malloc((len + 1) * sizeof(WCHAR));
    if (len)
        memcpy(copy, raw, len * sizeof(WCHAR));
    copy[len] = 0;
    if (plen)
        *plen = len;
    return copy;
}

static IJsonObjectStatics *ObjectStatics;
static IJsonArrayStatics *ArrayStatics;
static IJsonValueStatics2 *Statics2;
static IJsonErrorStatics2 *ErrorStatics;

static void *class_statics(const WCHAR *cls, REFIID iid)
{
    IActivationFactory *factory = NULL;
    void *statics = NULL;
    HSTRING name = mkstrz(cls);
    HRESULT hr = RoGetActivationFactory(name, &IID_IActivationFactory, (void **)&factory);

    WindowsDeleteString(name);
    ok(hr == S_OK, "%ls: RoGetActivationFactory returned %lx\n", cls, hr);
    if (factory)
    {
        hr = IActivationFactory_QueryInterface(factory, iid, &statics);
        ok(hr == S_OK, "%ls: QueryInterface of the statics returned %lx\n", cls, hr);
        IActivationFactory_Release(factory);
    }
    return statics;
}

static BOOL Init(void)
{
    HSTRING cls;
    IActivationFactory *factory;
    HRESULT hr;

    if (Inited)
        return Available;
    Inited = TRUE;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(hr) && hr != S_FALSE)
        return FALSE;

    cls = mkstrz(CLASS_VALUE);
    hr = RoGetActivationFactory(cls, &IID_IActivationFactory, (void **)&factory);
    WindowsDeleteString(cls);
    if (hr == REGDB_E_CLASSNOTREG)
        return FALSE; /* not registered on this system */
    ok(hr == S_OK, "RoGetActivationFactory(JsonValue) returned %lx\n", hr);
    if (hr != S_OK)
        return FALSE;
    hr = IActivationFactory_QueryInterface(factory, &IID_IJsonValueStatics, (void **)&Statics);
    IActivationFactory_Release(factory);
    ok(hr == S_OK, "QueryInterface(IJsonValueStatics) returned %lx\n", hr);
    Available = hr == S_OK;
    if (Available)
    {
        ObjectStatics = class_statics(CLASS_OBJECT, &IID_IJsonObjectStatics);
        ArrayStatics = class_statics(CLASS_ARRAY, &IID_IJsonArrayStatics);
        Statics2 = class_statics(CLASS_VALUE, &IID_IJsonValueStatics2);
        ErrorStatics = class_statics(CLASS_ERROR, &IID_IJsonErrorStatics2);
        Available = ObjectStatics && ArrayStatics && Statics2 && ErrorStatics;
    }
    return Available;
}

#define REQUIRE_CLASSES() do { if (!Init()) { skip("Windows.Data.Json is not registered\n"); return; } } while (0)

static HRESULT parse_len(const WCHAR *text, UINT32 len, IJsonValue **value)
{
    HSTRING str = mkstr(text, len);
    HRESULT hr = IJsonValueStatics_Parse(Statics, str, value);
    WindowsDeleteString(str);
    return hr;
}

static HRESULT parse(const WCHAR *text, IJsonValue **value)
{
    return parse_len(text, (UINT32)wcslen(text), value);
}

/* Stringify() as a new buffer, NULL on failure */
static WCHAR *stringify(IJsonValue *value, HRESULT *phr, UINT32 *plen)
{
    HSTRING str = NULL;
    WCHAR *text = NULL;
    HRESULT hr = IJsonValue_Stringify(value, &str);

    if (phr)
        *phr = hr;
    if (SUCCEEDED(hr))
    {
        text = dup_text(str, plen);
        WindowsDeleteString(str);
    }
    return text;
}

static IJsonObject *object_of(IJsonValue *value)
{
    IJsonObject *object = NULL;
    HRESULT hr = IJsonValue_GetObject(value, &object);
    ok(hr == S_OK, "GetObject returned %lx\n", hr);
    return object;
}

static IJsonArray *array_of(IJsonValue *value)
{
    IJsonArray *array = NULL;
    HRESULT hr = IJsonValue_GetArray(value, &array);
    ok(hr == S_OK, "GetArray returned %lx\n", hr);
    return array;
}

static IJsonValue *make_number(double number)
{
    IJsonValue *value = NULL;
    HRESULT hr = IJsonValueStatics_CreateNumberValue(Statics, number, &value);
    ok(hr == S_OK, "CreateNumberValue returned %lx\n", hr);
    return value;
}

static IJsonValue *make_string(const WCHAR *text)
{
    IJsonValue *value = NULL;
    HSTRING str = mkstrz(text);
    HRESULT hr = IJsonValueStatics_CreateStringValue(Statics, str, &value);
    ok(hr == S_OK, "CreateStringValue returned %lx\n", hr);
    WindowsDeleteString(str);
    return value;
}

static IJsonObject *new_object(void)
{
    IJsonObject *object = NULL;
    HSTRING cls = mkstrz(CLASS_OBJECT);
    IInspectable *inspectable = NULL;
    HRESULT hr = RoActivateInstance(cls, &inspectable);
    WindowsDeleteString(cls);
    ok(hr == S_OK, "RoActivateInstance(JsonObject) returned %lx\n", hr);
    if (inspectable)
    {
        hr = IInspectable_QueryInterface(inspectable, &IID_IJsonObject, (void **)&object);
        ok(hr == S_OK, "QueryInterface(IJsonObject) returned %lx\n", hr);
        IInspectable_Release(inspectable);
    }
    return object;
}

static IJsonArray *new_array(void)
{
    IJsonArray *array = NULL;
    HSTRING cls = mkstrz(CLASS_ARRAY);
    IInspectable *inspectable = NULL;
    HRESULT hr = RoActivateInstance(cls, &inspectable);
    WindowsDeleteString(cls);
    ok(hr == S_OK, "RoActivateInstance(JsonArray) returned %lx\n", hr);
    if (inspectable)
    {
        hr = IInspectable_QueryInterface(inspectable, &IID_IJsonArray, (void **)&array);
        ok(hr == S_OK, "QueryInterface(IJsonArray) returned %lx\n", hr);
        IInspectable_Release(inspectable);
    }
    return array;
}

static void expect_text(IJsonValue *value, const WCHAR *expected, int line)
{
    HRESULT hr;
    UINT32 len;
    WCHAR *text = stringify(value, &hr, &len);

    ok(hr == S_OK, "line %d: Stringify returned %lx\n", line, hr);
    if (text)
    {
        ok(!wcscmp(text, expected) && len == wcslen(expected), "line %d: Stringify gave '%ls', expected '%ls'\n",
           line, text, expected);
        free(text);
    }
}

START_TEST(Activation)
{
    static const WCHAR *classes[] = { CLASS_OBJECT, CLASS_ARRAY, CLASS_VALUE, CLASS_ERROR };
    IInspectable *inspectable;
    IActivationFactory *factory;
    IJsonObject *object;
    IJsonArray *array;
    IUnknown *unk;
    HSTRING cls, name;
    TrustLevel trust;
    IID *iids;
    ULONG count, i;
    HRESULT hr;

    REQUIRE_CLASSES();

    for (i = 0; i < ARRAYSIZE(classes); i++)
    {
        cls = mkstrz(classes[i]);
        hr = RoGetActivationFactory(cls, &IID_IActivationFactory, (void **)&factory);
        ok(hr == S_OK, "%ls: RoGetActivationFactory returned %lx\n", classes[i], hr);
        if (hr == S_OK)
        {
            hr = IActivationFactory_QueryInterface(factory, &IID_IAgileObject, (void **)&unk);
            ok(hr == S_OK, "%ls: IAgileObject returned %lx\n", classes[i], hr);
            if (hr == S_OK)
                IUnknown_Release(unk);
            hr = IActivationFactory_QueryInterface(factory, &IID_IJsonObject, (void **)&unk);
            ok(hr == E_NOINTERFACE, "%ls: QueryInterface(IJsonObject) returned %lx\n", classes[i], hr);

            name = NULL;
            hr = IActivationFactory_GetRuntimeClassName(factory, &name);
            ok(hr == S_OK, "%ls: GetRuntimeClassName returned %lx\n", classes[i], hr);
            if (hr == S_OK)
            {
                ok(!wcscmp(WindowsGetStringRawBuffer(name, NULL), classes[i]), "%ls: class name %ls\n", classes[i],
                   WindowsGetStringRawBuffer(name, NULL));
                WindowsDeleteString(name);
            }
            trust = 99;
            hr = IActivationFactory_GetTrustLevel(factory, &trust);
            ok(hr == S_OK && trust == BaseTrust, "%ls: GetTrustLevel returned %lx, %d\n", classes[i], hr, trust);
            iids = NULL;
            count = 0;
            hr = IActivationFactory_GetIids(factory, &count, &iids);
            ok(hr == S_OK && count >= 1 && iids, "%ls: GetIids returned %lx, %lu\n", classes[i], hr, count);
            CoTaskMemFree(iids);
            IActivationFactory_Release(factory);
        }
        WindowsDeleteString(cls);
    }

    /* JsonObject and JsonArray are activatable, JsonValue is not */
    cls = mkstrz(CLASS_OBJECT);
    inspectable = NULL;
    hr = RoActivateInstance(cls, &inspectable);
    WindowsDeleteString(cls);
    ok(hr == S_OK, "RoActivateInstance(JsonObject) returned %lx\n", hr);
    if (hr == S_OK)
    {
        static const IID *object_iids[] = { &IID_IJsonObject, &IID_IJsonValue, &IID_IJsonObjectWithDefaultValues, &IID_IMap_HSTRING_IJsonValue,
                                            &IID_IIterable_IKeyValuePair_HSTRING_IJsonValue, &IID_IStringable,
                                            &IID_IAgileObject, &IID_IInspectable, &IID_IUnknown };
        for (i = 0; i < ARRAYSIZE(object_iids); i++)
        {
            hr = IInspectable_QueryInterface(inspectable, object_iids[i], (void **)&unk);
            ok(hr == S_OK, "JsonObject interface %lu: %lx\n", i, hr);
            if (hr == S_OK)
                IUnknown_Release(unk);
        }
        hr = IInspectable_QueryInterface(inspectable, &IID_IJsonArray, (void **)&unk);
        ok(hr == E_NOINTERFACE, "JsonObject QueryInterface(IJsonArray) returned %lx\n", hr);
        hr = IInspectable_QueryInterface(inspectable, &IID_IVector_IJsonValue, (void **)&unk);
        ok(hr == E_NOINTERFACE, "JsonObject QueryInterface(IVector) returned %lx\n", hr);

        name = NULL;
        hr = IInspectable_GetRuntimeClassName(inspectable, &name);
        ok(hr == S_OK, "GetRuntimeClassName returned %lx\n", hr);
        if (hr == S_OK)
        {
            ok(!wcscmp(WindowsGetStringRawBuffer(name, NULL), CLASS_OBJECT), "class name %ls\n",
               WindowsGetStringRawBuffer(name, NULL));
            WindowsDeleteString(name);
        }
        iids = NULL;
        count = 0;
        hr = IInspectable_GetIids(inspectable, &count, &iids);
        ok(hr == S_OK && count == 6 && iids, "JsonObject GetIids returned %lx, %lu\n", hr, count);
        CoTaskMemFree(iids);
        trust = 99;
        hr = IInspectable_GetTrustLevel(inspectable, &trust);
        ok(hr == S_OK && trust == BaseTrust, "GetTrustLevel returned %lx\n", hr);
        IInspectable_Release(inspectable);
    }

    cls = mkstrz(CLASS_ARRAY);
    inspectable = NULL;
    hr = RoActivateInstance(cls, &inspectable);
    WindowsDeleteString(cls);
    ok(hr == S_OK, "RoActivateInstance(JsonArray) returned %lx\n", hr);
    if (hr == S_OK)
    {
        static const IID *array_iids[] = { &IID_IJsonArray, &IID_IJsonValue, &IID_IVector_IJsonValue,
                                           &IID_IIterable_IJsonValue, &IID_IStringable, &IID_IAgileObject };
        for (i = 0; i < ARRAYSIZE(array_iids); i++)
        {
            hr = IInspectable_QueryInterface(inspectable, array_iids[i], (void **)&unk);
            ok(hr == S_OK, "JsonArray interface %lu: %lx\n", i, hr);
            if (hr == S_OK)
                IUnknown_Release(unk);
        }
        hr = IInspectable_QueryInterface(inspectable, &IID_IJsonObject, (void **)&unk);
        ok(hr == E_NOINTERFACE, "JsonArray QueryInterface(IJsonObject) returned %lx\n", hr);
        iids = NULL;
        count = 0;
        hr = IInspectable_GetIids(inspectable, &count, &iids);
        ok(hr == S_OK && count == 5 && iids, "JsonArray GetIids returned %lx, %lu\n", hr, count);
        CoTaskMemFree(iids);
        IInspectable_Release(inspectable);
    }

    cls = mkstrz(CLASS_VALUE);
    inspectable = (IInspectable *)(ULONG_PTR)0xdeadbeef;
    hr = RoActivateInstance(cls, &inspectable);
    WindowsDeleteString(cls);
    ok(FAILED(hr), "RoActivateInstance(JsonValue) returned %lx\n", hr);

    /* an empty object and an empty array stringify as such; a value made by the statics has IStringable */
    object = new_object();
    array = new_array();
    if (object && array)
    {
        IJsonValue *value;

        hr = IJsonObject_QueryInterface(object, &IID_IJsonValue, (void **)&value);
        ok(hr == S_OK, "IJsonValue of the object returned %lx\n", hr);
        if (hr == S_OK)
        {
            JsonValueType type = 99;
            expect_text(value, L"{}", __LINE__);
            hr = IJsonValue_get_ValueType(value, &type);
            ok(hr == S_OK && type == JsonValueType_Object, "ValueType %lx %d\n", hr, type);
            IJsonValue_Release(value);
        }
        hr = IJsonArray_QueryInterface(array, &IID_IJsonValue, (void **)&value);
        ok(hr == S_OK, "IJsonValue of the array returned %lx\n", hr);
        if (hr == S_OK)
        {
            JsonValueType type = 99;
            expect_text(value, L"[]", __LINE__);
            hr = IJsonValue_get_ValueType(value, &type);
            ok(hr == S_OK && type == JsonValueType_Array, "ValueType %lx %d\n", hr, type);
            IJsonValue_Release(value);
        }
    }
    if (object)
        IJsonObject_Release(object);
    if (array)
        IJsonArray_Release(array);
}

static const struct
{
    const WCHAR *input;
    const WCHAR *output;
} RoundTrips[] =
{
    { L"null", L"null" },
    { L"true", L"true" },
    { L"false", L"false" },
    { L" \t\r\n null \t\r\n", L"null" },
    { L"0", L"0" },
    { L"-0", L"-0" },
    { L"1", L"1" },
    { L"-1", L"-1" },
    { L"1.5", L"1.5" },
    { L"-1.25e2", L"-125" },
    { L"1E2", L"100" },
    { L"1e+2", L"100" },
    { L"1.0", L"1" },
    { L"0.1", L"0.1" },
    { L"1e21", L"1e+21" },
    { L"1000000", L"1000000" },
    { L"123456789012345", L"123456789012345" },
    { L"3.141592653589793", L"3.141592653589793" },
    { L"\"\"", L"\"\"" },
    { L"\"a\"", L"\"a\"" },
    { L"\"\\u0041\\u00e9\"", L"\"A\u00e9\"" },
    { L"\"\\ud83d\\ude00\"", L"\"\U0001f600\"" },
    { L"\"\\/\"", L"\"/\"" },
    { L"\"\\b\\f\\n\\r\\t\"", L"\"\\b\\f\\n\\r\\t\"" },
    { L"\"\\u0001\\u001F\\u0000\"", L"\"\\u0001\\u001f\\u0000\"" },
    { L"\"\\\"\\\\\"", L"\"\\\"\\\\\"" },
    { L"\"\u00e9\u4e2d\U0001f600\"", L"\"\u00e9\u4e2d\U0001f600\"" },
    { L"[]", L"[]" },
    { L"{}", L"{}" },
    { L"[ ]", L"[]" },
    { L"{ }", L"{}" },
    { L"  [ 1 ,\r\n 2 ]\t", L"[1,2]" },
    { L"[[],{},[[]],[{}]]", L"[[],{},[[]],[{}]]" },
    { L"[1,[2,[3,[]]]]", L"[1,[2,[3,[]]]]" },
    { L"{\"a\":{\"b\":[true,false,null]}}", L"{\"a\":{\"b\":[true,false,null]}}" },
    { L"{\"\":1}", L"{\"\":1}" },
    { L"{\"a\\\"b\":1}", L"{\"a\\\"b\":1}" },
    /* members are written in the order of their names (code units), whatever the order of the text */
    { L"{\"b\":1,\"a\":2}", L"{\"a\":2,\"b\":1}" },
    { L"{\"\u00e9\":1,\"z\":2}", L"{\"z\":2,\"\u00e9\":1}" },
    { L"{\"ab\":1,\"a\":2}", L"{\"a\":2,\"ab\":1}" },
    /* a duplicate name: the last value wins */
    { L"{\"a\":1,\"a\":2}", L"{\"a\":2}" },
    { L"{\"a\":1,\"b\":2,\"a\":[3]}", L"{\"a\":[3],\"b\":2}" },
};

START_TEST(RoundTrip)
{
    UINT32 i;

    REQUIRE_CLASSES();

    for (i = 0; i < ARRAYSIZE(RoundTrips); i++)
    {
        IJsonValue *value = NULL, *again = NULL;
        HRESULT hr = parse(RoundTrips[i].input, &value);
        boolean succeeded = FALSE;
        HSTRING str;

        ok(hr == S_OK, "row %lu '%ls': Parse returned %lx\n", i, RoundTrips[i].input, hr);
        if (hr != S_OK)
            continue;
        expect_text(value, RoundTrips[i].output, __LINE__ * 1000 + i);

        /* the text it wrote parses again and writes the same text */
        str = mkstrz(RoundTrips[i].output);
        hr = IJsonValueStatics_TryParse(Statics, str, &again, &succeeded);
        WindowsDeleteString(str);
        ok(hr == S_OK && succeeded && again, "row %lu: TryParse of the output returned %lx %d\n", i, hr, succeeded);
        if (again)
        {
            expect_text(again, RoundTrips[i].output, __LINE__ * 1000 + i);
            IJsonValue_Release(again);
        }
        ok(IJsonValue_Release(value) == 0, "row %lu: value is not released by the last Release\n", i);
    }
}

START_TEST(Numbers)
{
    static const struct
    {
        const WCHAR *text;
        double number;
    } edges[] =
    {
        { L"0", 0.0 },
        { L"1", 1.0 },
        { L"-1", -1.0 },
        { L"0.5", 0.5 },
        { L"1e308", 1e308 },
        { L"1.7976931348623157e308", 1.7976931348623157e308 },
        { L"-1.7976931348623157e308", -1.7976931348623157e308 },
        { L"2.2250738585072014e-308", 2.2250738585072014e-308 },
        { L"4.9406564584124654e-324", 4.9406564584124654e-324 },
        { L"9007199254740992", 9007199254740992.0 },
        { L"9007199254740993", 9007199254740992.0 }, /* odd integers above 2^53 round to even */
        { L"1e-7", 1e-7 },
        { L"123456789.123456789", 123456789.123456789 },
        { L"0.1", 0.1 },
        { L"0.30000000000000004", 0.30000000000000004 },
        { L"100000000000000000000000", 1e23 },
    };
    UINT32 i;
    HRESULT hr;

    REQUIRE_CLASSES();

    for (i = 0; i < ARRAYSIZE(edges); i++)
    {
        IJsonValue *value = NULL, *again = NULL;
        JsonValueType type = 99;
        double number = -12345, number2 = -12345;
        WCHAR *text;

        hr = parse(edges[i].text, &value);
        ok(hr == S_OK, "row %lu '%ls': Parse returned %lx\n", i, edges[i].text, hr);
        if (hr != S_OK)
            continue;
        hr = IJsonValue_get_ValueType(value, &type);
        ok(hr == S_OK && type == JsonValueType_Number, "row %lu: type %d\n", i, type);
        hr = IJsonValue_GetNumber(value, &number);
        ok(hr == S_OK, "row %lu: GetNumber returned %lx\n", i, hr);
        ok(!memcmp(&number, &edges[i].number, sizeof(number)), "row %lu '%ls': got %.17g, expected %.17g\n", i,
           edges[i].text, number, edges[i].number);

        /* what Stringify writes reads back as the very same double */
        text = stringify(value, &hr, NULL);
        ok(text != NULL, "row %lu: Stringify returned %lx\n", i, hr);
        if (text)
        {
            hr = parse(text, &again);
            ok(hr == S_OK, "row %lu: the output '%ls' does not parse: %lx\n", i, text, hr);
            if (hr == S_OK)
            {
                hr = IJsonValue_GetNumber(again, &number2);
                ok(hr == S_OK && !memcmp(&number, &number2, sizeof(number)), "row %lu: '%ls' reads back as %.17g, not %.17g\n",
                   i, text, number2, number);
                IJsonValue_Release(again);
            }
            free(text);
        }
        IJsonValue_Release(value);
    }

    /* the digits are the fewest that read back */
    {
        static const struct { double number; const WCHAR *text; } shortest[] =
        {
            { 0.1, L"0.1" }, { 0.5, L"0.5" }, { 100.0, L"100" }, { -2.5, L"-2.5" }, { 1e21, L"1e+21" },
            { 3.141592653589793, L"3.141592653589793" }, { 0.30000000000000004, L"0.30000000000000004" },
        };
        for (i = 0; i < ARRAYSIZE(shortest); i++)
        {
            IJsonValue *value = make_number(shortest[i].number);
            if (value)
            {
                expect_text(value, shortest[i].text, __LINE__ * 1000 + i);
                IJsonValue_Release(value);
            }
        }
    }

    /* NaN and the infinities are not JSON: they can be created but not written (this implementation's choice) */
    {
        static const double zero = 0.0;
        double bad[3];
        bad[0] = zero / zero;
        bad[1] = 1.0 / zero;
        bad[2] = -1.0 / zero;
        for (i = 0; i < 3; i++)
        {
            IJsonValue *value = make_number(bad[i]);
            if (value)
            {
                HSTRING str = (HSTRING)(ULONG_PTR)0xdeadbeef;
                hr = IJsonValue_Stringify(value, &str);
                ok(hr == WEB_E_INVALID_JSON_NUMBER, "non-finite %lu: Stringify returned %lx\n", i, hr);
                IJsonValue_Release(value);
            }
        }
    }
}

static const struct
{
    const WCHAR *input;
    HRESULT hr;
} Malformed[] =
{
    { L"", WEB_E_INVALID_JSON_STRING },
    { L" \t\r\n", WEB_E_INVALID_JSON_STRING },
    { L"nul", WEB_E_INVALID_JSON_STRING },
    { L"nulll", WEB_E_INVALID_JSON_STRING },
    { L"nullx", WEB_E_INVALID_JSON_STRING },
    { L"Null", WEB_E_INVALID_JSON_STRING },
    { L"True", WEB_E_INVALID_JSON_STRING },
    { L"TRUE", WEB_E_INVALID_JSON_STRING },
    { L"tru", WEB_E_INVALID_JSON_STRING },
    { L"falsee", WEB_E_INVALID_JSON_STRING },
    { L"'a'", WEB_E_INVALID_JSON_STRING },
    { L"\"abc", WEB_E_INVALID_JSON_STRING },
    { L"\"", WEB_E_INVALID_JSON_STRING },
    { L"\"\\", WEB_E_INVALID_JSON_STRING },
    { L"\"\\\"", WEB_E_INVALID_JSON_STRING },
    { L"\"a\\x\"", WEB_E_INVALID_JSON_STRING },
    { L"\"\\u12\"", WEB_E_INVALID_JSON_STRING },
    { L"\"\\u123\"", WEB_E_INVALID_JSON_STRING },
    { L"\"\\u12G4\"", WEB_E_INVALID_JSON_STRING },
    { L"\"\\u", WEB_E_INVALID_JSON_STRING },
    { L"\"a\tb\"", WEB_E_INVALID_JSON_STRING },
    { L"\"a\nb\"", WEB_E_INVALID_JSON_STRING },
    { L"\"a\x01\"", WEB_E_INVALID_JSON_STRING },
    { L"\" \"\"", WEB_E_INVALID_JSON_STRING },
    { L"[", WEB_E_INVALID_JSON_STRING },
    { L"]", WEB_E_INVALID_JSON_STRING },
    { L"[1", WEB_E_INVALID_JSON_STRING },
    { L"[1,", WEB_E_INVALID_JSON_STRING },
    { L"[1,]", WEB_E_INVALID_JSON_STRING },
    { L"[,1]", WEB_E_INVALID_JSON_STRING },
    { L"[,]", WEB_E_INVALID_JSON_STRING },
    { L"[1 2]", WEB_E_INVALID_JSON_STRING },
    { L"[1,,2]", WEB_E_INVALID_JSON_STRING },
    { L"[1]]", WEB_E_INVALID_JSON_STRING },
    { L"[\"a\" \"b\"]", WEB_E_INVALID_JSON_STRING },
    { L"[[]", WEB_E_INVALID_JSON_STRING },
    { L"{", WEB_E_INVALID_JSON_STRING },
    { L"}", WEB_E_INVALID_JSON_STRING },
    { L"{\"a\"", WEB_E_INVALID_JSON_STRING },
    { L"{\"a\"}", WEB_E_INVALID_JSON_STRING },
    { L"{\"a\":", WEB_E_INVALID_JSON_STRING },
    { L"{\"a\":}", WEB_E_INVALID_JSON_STRING },
    { L"{\"a\":1", WEB_E_INVALID_JSON_STRING },
    { L"{\"a\":1,}", WEB_E_INVALID_JSON_STRING },
    { L"{\"a\":1,\"b\"}", WEB_E_INVALID_JSON_STRING },
    { L"{,}", WEB_E_INVALID_JSON_STRING },
    { L"{a:1}", WEB_E_INVALID_JSON_STRING },
    { L"{'a':1}", WEB_E_INVALID_JSON_STRING },
    { L"{1:2}", WEB_E_INVALID_JSON_STRING },
    { L"{\"a\" 1}", WEB_E_INVALID_JSON_STRING },
    { L"{\"a\":1 \"b\":2}", WEB_E_INVALID_JSON_STRING },
    { L"{\"a\":1}}", WEB_E_INVALID_JSON_STRING },
    { L"{} {}", WEB_E_INVALID_JSON_STRING },
    { L"1 2", WEB_E_INVALID_JSON_STRING },
    { L"1,2", WEB_E_INVALID_JSON_STRING },
    { L"01", WEB_E_INVALID_JSON_STRING },
    { L"+1", WEB_E_INVALID_JSON_STRING },
    { L".5", WEB_E_INVALID_JSON_STRING },
    { L"0x10", WEB_E_INVALID_JSON_STRING },
    { L"NaN", WEB_E_INVALID_JSON_STRING },
    { L"Infinity", WEB_E_INVALID_JSON_STRING },
    { L"inf", WEB_E_INVALID_JSON_STRING },
    { L"1..5", WEB_E_INVALID_JSON_NUMBER },
    { L"-", WEB_E_INVALID_JSON_NUMBER },
    { L"--1", WEB_E_INVALID_JSON_NUMBER },
    { L"-x", WEB_E_INVALID_JSON_NUMBER },
    { L"-Infinity", WEB_E_INVALID_JSON_NUMBER },
    { L"1.", WEB_E_INVALID_JSON_NUMBER },
    { L"1.e5", WEB_E_INVALID_JSON_NUMBER },
    { L"1e", WEB_E_INVALID_JSON_NUMBER },
    { L"1e+", WEB_E_INVALID_JSON_NUMBER },
    { L"1.5.5", WEB_E_INVALID_JSON_STRING },
    { L"1e5e5", WEB_E_INVALID_JSON_STRING },
    { L"1e999", WEB_E_INVALID_JSON_NUMBER },
    { L"-1e999", WEB_E_INVALID_JSON_NUMBER },
    { L"1.7976931348623158e+3080", WEB_E_INVALID_JSON_NUMBER },
    { L"1e-999", WEB_E_INVALID_JSON_NUMBER },
    { L"2.2250738585072014e-3080", WEB_E_INVALID_JSON_NUMBER },
    { L"[1e999]", WEB_E_INVALID_JSON_NUMBER },
    { L"{\"a\":-}", WEB_E_INVALID_JSON_NUMBER },
    { L"// c\n1", WEB_E_INVALID_JSON_STRING },
    { L"/* c */1", WEB_E_INVALID_JSON_STRING },
    { L"# c\n1", WEB_E_INVALID_JSON_STRING },
    { L"\v1", WEB_E_INVALID_JSON_STRING },
    { L"1\f", WEB_E_INVALID_JSON_STRING },
    { L"\xa0" L"1", WEB_E_INVALID_JSON_STRING },
    { L"\xfeff" L"1", WEB_E_INVALID_JSON_STRING },
    { L"[1] x", WEB_E_INVALID_JSON_STRING },
    { L"\"a\" \"b\"", WEB_E_INVALID_JSON_STRING },
};

START_TEST(Malformed)
{
    UINT32 i;
    HRESULT hr;

    REQUIRE_CLASSES();

    for (i = 0; i < ARRAYSIZE(Malformed); i++)
    {
        IJsonValue *value = (IJsonValue *)(ULONG_PTR)0xdeadbeef;
        boolean succeeded = TRUE;
        HSTRING str;

        hr = parse(Malformed[i].input, &value);
        ok(hr == Malformed[i].hr, "row %lu '%ls': Parse returned %lx, expected %lx\n", i, Malformed[i].input, hr,
           Malformed[i].hr);
        ok(value == NULL, "row %lu: Parse left %p in the result\n", i, value);
        if (value && value != (IJsonValue *)(ULONG_PTR)0xdeadbeef)
            IJsonValue_Release(value);

        /* TryParse reports a malformed document through its boolean, not through the status */
        value = (IJsonValue *)(ULONG_PTR)0xdeadbeef;
        str = mkstrz(Malformed[i].input);
        hr = IJsonValueStatics_TryParse(Statics, str, &value, &succeeded);
        WindowsDeleteString(str);
        ok(hr == S_OK, "row %lu: TryParse returned %lx\n", i, hr);
        ok(!succeeded, "row %lu: TryParse succeeded\n", i);
        ok(value == NULL, "row %lu: TryParse left %p in the result\n", i, value);
    }

    /* an embedded NUL character is not white space and not part of a value */
    {
        static const WCHAR nul_after[] = { '1', 0 };
        static const WCHAR nul_inside[] = { '"', 'a', 0, 'b', '"' };
        IJsonValue *value = NULL;

        hr = parse_len(nul_after, 2, &value);
        ok(hr == WEB_E_INVALID_JSON_STRING, "NUL after a number: %lx\n", hr);
        hr = parse_len(nul_inside, 5, &value);
        ok(hr == WEB_E_INVALID_JSON_STRING, "NUL inside a string: %lx\n", hr);
    }

    /* the length of the HSTRING decides, there is no read past it */
    {
        static const WCHAR text[] = { '[', '1', ',', '2', ']', ']' };
        IJsonValue *value = NULL;

        hr = parse_len(text, 5, &value);
        ok(hr == S_OK, "the first five characters: %lx\n", hr);
        if (value)
            IJsonValue_Release(value);
        hr = parse_len(text, 4, &value);
        ok(hr == WEB_E_INVALID_JSON_STRING, "the first four characters: %lx\n", hr);
    }

    /* a null HSTRING is an empty document */
    {
        IJsonValue *value = (IJsonValue *)(ULONG_PTR)0xdeadbeef;
        boolean succeeded = TRUE;

        hr = IJsonValueStatics_Parse(Statics, NULL, &value);
        ok(hr == WEB_E_INVALID_JSON_STRING, "Parse(NULL) returned %lx\n", hr);
        hr = IJsonValueStatics_Parse(Statics, NULL, NULL);
        ok(hr == E_POINTER, "Parse(NULL, NULL) returned %lx\n", hr);
        hr = IJsonValueStatics_TryParse(Statics, NULL, &value, &succeeded);
        ok(hr == S_OK && !succeeded && !value, "TryParse(NULL) returned %lx, %d, %p\n", hr, succeeded, value);
        hr = IJsonValueStatics_TryParse(Statics, NULL, NULL, &succeeded);
        ok(hr == E_POINTER, "TryParse(NULL result) returned %lx\n", hr);
        hr = IJsonValueStatics_TryParse(Statics, NULL, &value, NULL);
        ok(hr == E_POINTER, "TryParse(NULL succeeded) returned %lx\n", hr);
    }

    /* the nesting limit: 1024 levels parse, 1025 do not (the documented limit of 1024 nested objects), and neither crashes */
    {
        WCHAR *text = malloc(2 * 1100 * sizeof(WCHAR));
        UINT32 depth, k;

        for (depth = 1022; depth <= 1027; depth++)
        {
            IJsonValue *value = NULL;

            for (k = 0; k < depth; k++)
            {
                text[k] = '[';
                text[depth + k] = ']';
            }
            hr = parse_len(text, depth * 2, &value);
            if (depth <= 1024)
                ok(hr == S_OK, "depth %lu: Parse returned %lx\n", depth, hr);
            else
                ok(hr == WEB_E_INVALID_JSON_STRING, "depth %lu: Parse returned %lx\n", depth, hr);
            if (value)
            {
                HRESULT hr2;
                WCHAR *out = stringify(value, &hr2, NULL);
                ok(out != NULL && !memcmp(out, text, depth * 2 * sizeof(WCHAR)), "depth %lu: Stringify %lx\n", depth, hr2);
                free(out);
                IJsonValue_Release(value);
            }
        }
        for (k = 0; k < 1100; k++)
            text[k] = '{';
        {
            IJsonValue *value = NULL;

            hr = parse_len(text, 1100, &value);
            ok(FAILED(hr) && !value, "1100 open braces: %lx\n", hr);
        }
        free(text);
    }
}

START_TEST(Values)
{
    IJsonValue *value;
    JsonValueType type;
    HSTRING str, out;
    boolean boolean_value;
    double number;
    HRESULT hr;
    IJsonObject *object;
    IJsonArray *array;

    REQUIRE_CLASSES();

    /* Create*Value */
    hr = IJsonValueStatics_CreateBooleanValue(Statics, TRUE, NULL);
    ok(hr == E_POINTER, "CreateBooleanValue(NULL) returned %lx\n", hr);
    hr = IJsonValueStatics_CreateNumberValue(Statics, 1.0, NULL);
    ok(hr == E_POINTER, "CreateNumberValue(NULL) returned %lx\n", hr);
    hr = IJsonValueStatics_CreateStringValue(Statics, NULL, NULL);
    ok(hr == E_POINTER, "CreateStringValue(NULL) returned %lx\n", hr);

    value = NULL;
    hr = IJsonValueStatics_CreateBooleanValue(Statics, 7, &value);
    ok(hr == S_OK, "CreateBooleanValue returned %lx\n", hr);
    boolean_value = 0;
    hr = IJsonValue_GetBoolean(value, &boolean_value);
    ok(hr == S_OK && boolean_value == TRUE, "GetBoolean %lx %d\n", hr, boolean_value);
    expect_text(value, L"true", __LINE__);
    IJsonValue_Release(value);

    value = make_string(L"a\"b");
    type = 99;
    hr = IJsonValue_get_ValueType(value, &type);
    ok(hr == S_OK && type == JsonValueType_String, "ValueType %lx %d\n", hr, type);
    hr = IJsonValue_get_ValueType(value, NULL);
    ok(hr == E_POINTER, "get_ValueType(NULL) returned %lx\n", hr);
    expect_text(value, L"\"a\\\"b\"", __LINE__);
    out = NULL;
    hr = IJsonValue_GetString(value, &out);
    ok(hr == S_OK && out && !wcscmp(WindowsGetStringRawBuffer(out, NULL), L"a\"b"), "GetString %lx\n", hr);
    WindowsDeleteString(out);

    /* the documented error for a value of another type: E_ILLEGAL_METHOD_CALL (the type is checked first for the
     * scalar getters, the pointer first for GetArray and GetObject) */
    hr = IJsonValue_GetNumber(value, NULL);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetNumber(NULL) of a string returned %lx\n", hr);
    hr = IJsonValue_GetNumber(value, &number);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetNumber of a string returned %lx\n", hr);
    hr = IJsonValue_GetBoolean(value, &boolean_value);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetBoolean of a string returned %lx\n", hr);
    hr = IJsonValue_GetArray(value, NULL);
    ok(hr == E_POINTER, "GetArray(NULL) of a string returned %lx\n", hr);
    hr = IJsonValue_GetArray(value, &array);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetArray of a string returned %lx\n", hr);
    hr = IJsonValue_GetObject(value, NULL);
    ok(hr == E_POINTER, "GetObject(NULL) of a string returned %lx\n", hr);
    hr = IJsonValue_GetObject(value, &object);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetObject of a string returned %lx\n", hr);
    hr = IJsonValue_Stringify(value, NULL);
    ok(hr == E_POINTER, "Stringify(NULL) returned %lx\n", hr);
    IJsonValue_Release(value);

    value = make_number(2.5);
    hr = IJsonValue_GetString(value, &out);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetString of a number returned %lx\n", hr);
    hr = IJsonValue_GetString(value, NULL);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetString(NULL) of a number returned %lx\n", hr);
    number = 0;
    hr = IJsonValue_GetNumber(value, &number);
    ok(hr == S_OK && number == 2.5, "GetNumber %lx %f\n", hr, number);
    hr = IJsonValue_GetNumber(value, NULL);
    ok(hr == E_POINTER, "GetNumber(NULL) returned %lx\n", hr);
    IJsonValue_Release(value);

    hr = parse(L"null", &value);
    ok(hr == S_OK, "Parse(null) returned %lx\n", hr);
    type = 99;
    hr = IJsonValue_get_ValueType(value, &type);
    ok(hr == S_OK && type == JsonValueType_Null, "ValueType %lx %d\n", hr, type);
    hr = IJsonValue_GetString(value, &out);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetString of null returned %lx\n", hr);
    hr = IJsonValue_GetNumber(value, &number);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetNumber of null returned %lx\n", hr);
    hr = IJsonValue_GetBoolean(value, &boolean_value);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetBoolean of null returned %lx\n", hr);
    IJsonValue_Release(value);

    /* parsed containers: the value is the container */
    hr = parse(L"{\"k\":[1,\"x\"]}", &value);
    ok(hr == S_OK, "Parse returned %lx\n", hr);
    if (hr == S_OK)
    {
        type = 99;
        hr = IJsonValue_get_ValueType(value, &type);
        ok(hr == S_OK && type == JsonValueType_Object, "ValueType %lx %d\n", hr, type);
        object = object_of(value);
        hr = IJsonValue_GetArray(value, &array);
        ok(hr == E_ILLEGAL_METHOD_CALL, "GetArray of an object returned %lx\n", hr);
        hr = IJsonValue_GetString(value, &out);
        ok(hr == E_ILLEGAL_METHOD_CALL, "GetString of an object returned %lx\n", hr);
        if (object)
        {
            IJsonArray *inner = NULL;
            hr = IJsonObject_GetNamedArray(object, str = mkstrz(L"k"), &inner);
            WindowsDeleteString(str);
            ok(hr == S_OK, "GetNamedArray returned %lx\n", hr);
            if (inner)
            {
                double first = 0;
                HSTRING second = NULL;
                hr = IJsonArray_GetNumberAt(inner, 0, &first);
                ok(hr == S_OK && first == 1.0, "GetNumberAt(0) %lx %f\n", hr, first);
                hr = IJsonArray_GetStringAt(inner, 1, &second);
                ok(hr == S_OK && !wcscmp(WindowsGetStringRawBuffer(second, NULL), L"x"), "GetStringAt(1) %lx\n", hr);
                WindowsDeleteString(second);
                hr = IJsonArray_GetNumberAt(inner, 1, &first);
                ok(hr == E_ILLEGAL_METHOD_CALL, "GetNumberAt of a string returned %lx\n", hr);
                hr = IJsonArray_GetStringAt(inner, 2, &second);
                ok(hr == E_BOUNDS, "GetStringAt(2) returned %lx\n", hr);
                hr = IJsonArray_GetStringAt(inner, 0, NULL);
                ok(hr == E_INVALIDARG, "GetStringAt(NULL) returned %lx\n", hr);
                IJsonArray_Release(inner);
            }
            IJsonObject_Release(object);
        }
        IJsonValue_Release(value);
    }

    /* the IStringable of a scalar and of a container give the Stringify text */
    hr = parse(L"[1,{\"a\":true}]", &value);
    ok(hr == S_OK, "Parse returned %lx\n", hr);
    if (hr == S_OK)
    {
        IStringable *stringable = NULL;
        HSTRING text = NULL;

        hr = IJsonValue_QueryInterface(value, &IID_IStringable, (void **)&stringable);
        ok(hr == S_OK, "QueryInterface(IStringable) returned %lx\n", hr);
        if (stringable)
        {
            hr = IStringable_ToString(stringable, &text);
            ok(hr == S_OK && text && !wcscmp(WindowsGetStringRawBuffer(text, NULL), L"[1,{\"a\":true}]"), "ToString %lx\n", hr);
            WindowsDeleteString(text);
            hr = IStringable_ToString(stringable, NULL);
            ok(hr == E_POINTER, "ToString(NULL) returned %lx\n", hr);
            IStringable_Release(stringable);
        }
        IJsonValue_Release(value);
    }
    value = make_number(7);
    {
        IStringable *stringable = NULL;
        HSTRING text = NULL;

        hr = IJsonValue_QueryInterface(value, &IID_IStringable, (void **)&stringable);
        ok(hr == S_OK, "QueryInterface(IStringable) of a number returned %lx\n", hr);
        if (stringable)
        {
            hr = IStringable_ToString(stringable, &text);
            ok(hr == S_OK && text && !wcscmp(WindowsGetStringRawBuffer(text, NULL), L"7"), "ToString of a number %lx\n", hr);
            WindowsDeleteString(text);
            IStringable_Release(stringable);
        }
        IJsonValue_Release(value);
    }
}

START_TEST(Object)
{
    IJsonObject *object;
    IJsonValue *value, *got;
    IJsonValue *as_value = NULL;
    IMap_HSTRING_IJsonValue *map = NULL;
    HSTRING name, out;
    HRESULT hr;
    double number;
    boolean flag;
    IJsonObject *sub;
    IJsonArray *arr;
    UINT32 size;

    REQUIRE_CLASSES();

    object = new_object();
    if (!object)
        return;
    hr = IJsonObject_QueryInterface(object, &IID_IMap_HSTRING_IJsonValue, (void **)&map);
    ok(hr == S_OK, "QueryInterface(IMap) returned %lx\n", hr);
    hr = IJsonObject_QueryInterface(object, &IID_IJsonValue, (void **)&as_value);
    ok(hr == S_OK, "QueryInterface(IJsonValue) returned %lx\n", hr);
    if (!map || !as_value)
        return;

    size = 99;
    hr = IMap_HSTRING_IJsonValue_get_Size(map, &size);
    ok(hr == S_OK && size == 0, "empty object Size %lx %u\n", hr, size);
    hr = IMap_HSTRING_IJsonValue_get_Size(map, NULL);
    ok(hr == E_POINTER, "get_Size(NULL) returned %lx\n", hr);

    /* missing member */
    name = mkstrz(L"n");
    got = (IJsonValue *)(ULONG_PTR)0xdeadbeef;
    hr = IJsonObject_GetNamedValue(object, name, &got);
    ok(hr == WEB_E_JSON_VALUE_NOT_FOUND, "GetNamedValue of a missing member returned %lx\n", hr);
    hr = IJsonObject_GetNamedValue(object, name, NULL);
    ok(hr == E_POINTER, "GetNamedValue(NULL) returned %lx\n", hr);
    hr = IJsonObject_GetNamedNumber(object, name, &number);
    ok(hr == WEB_E_JSON_VALUE_NOT_FOUND, "GetNamedNumber of a missing member returned %lx\n", hr);
    hr = IMap_HSTRING_IJsonValue_Lookup(map, name, &got);
    ok(hr == E_BOUNDS, "Lookup of a missing key returned %lx\n", hr);
    hr = IMap_HSTRING_IJsonValue_Remove(map, name);
    ok(hr == E_BOUNDS, "Remove of a missing key returned %lx\n", hr);
    flag = TRUE;
    hr = IMap_HSTRING_IJsonValue_HasKey(map, name, &flag);
    ok(hr == S_OK && !flag, "HasKey of a missing key %lx %d\n", hr, flag);
    hr = IJsonObject_SetNamedValue(object, name, NULL);
    ok(hr == E_POINTER, "SetNamedValue(NULL value) returned %lx\n", hr);

    /* typed members */
    value = make_number(4);
    hr = IJsonObject_SetNamedValue(object, name, value);
    ok(hr == S_OK, "SetNamedValue returned %lx\n", hr);
    IJsonValue_Release(value);
    number = 0;
    hr = IJsonObject_GetNamedNumber(object, name, &number);
    ok(hr == S_OK && number == 4.0, "GetNamedNumber %lx %f\n", hr, number);
    hr = IJsonObject_GetNamedNumber(object, name, NULL);
    ok(hr == E_POINTER, "GetNamedNumber(NULL) returned %lx\n", hr);
    hr = IJsonObject_GetNamedString(object, name, &out);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetNamedString of a number returned %lx\n", hr);
    hr = IJsonObject_GetNamedBoolean(object, name, &flag);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetNamedBoolean of a number returned %lx\n", hr);
    hr = IJsonObject_GetNamedObject(object, name, &sub);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetNamedObject of a number returned %lx\n", hr);
    hr = IJsonObject_GetNamedArray(object, name, &arr);
    ok(hr == E_ILLEGAL_METHOD_CALL, "GetNamedArray of a number returned %lx\n", hr);

    /* IMap: Insert reports a replaced member, the member count does not grow */
    value = make_string(L"s");
    flag = TRUE;
    hr = IMap_HSTRING_IJsonValue_Insert(map, name, value, &flag);
    ok(hr == S_OK && flag, "Insert over a member %lx %d\n", hr, flag);
    hr = IMap_HSTRING_IJsonValue_Insert(map, name, value, NULL);
    ok(hr == E_POINTER, "Insert(NULL replaced) returned %lx\n", hr);
    hr = IMap_HSTRING_IJsonValue_Insert(map, name, NULL, &flag);
    ok(hr == E_POINTER, "Insert(NULL value) returned %lx\n", hr);
    IJsonValue_Release(value);
    out = NULL;
    hr = IJsonObject_GetNamedString(object, name, &out);
    ok(hr == S_OK && !wcscmp(WindowsGetStringRawBuffer(out, NULL), L"s"), "GetNamedString %lx\n", hr);
    WindowsDeleteString(out);
    size = 99;
    IMap_HSTRING_IJsonValue_get_Size(map, &size);
    ok(size == 1, "Size %u\n", size);
    WindowsDeleteString(name);

    /* several members, set in no particular order, are listed and written by name */
    {
        static const WCHAR *names[] = { L"pear", L"apple", L"Zed", L"", L"apple2", L"fig" };
        UINT32 i;

        for (i = 0; i < ARRAYSIZE(names); i++)
        {
            HSTRING key = mkstrz(names[i]);
            IJsonValue *num = make_number(i);

            flag = TRUE;
            hr = IMap_HSTRING_IJsonValue_Insert(map, key, num, &flag);
            ok(hr == S_OK && !flag, "Insert '%ls' %lx %d\n", names[i], hr, flag);
            IJsonValue_Release(num);
            WindowsDeleteString(key);
        }
        expect_text(as_value, L"{\"\":3,\"Zed\":2,\"apple\":1,\"apple2\":4,\"fig\":5,\"n\":\"s\",\"pear\":0}", __LINE__);

        /* iteration yields pairs in that order */
        {
            IIterable_IKeyValuePair_HSTRING_IJsonValue *iterable = NULL;
            IIterator_IKeyValuePair_HSTRING_IJsonValue *it = NULL;
            static const WCHAR *order[] = { L"", L"Zed", L"apple", L"apple2", L"fig", L"n", L"pear" };
            UINT32 seen = 0;
            boolean has = FALSE;

            hr = IJsonObject_QueryInterface(object, &IID_IIterable_IKeyValuePair_HSTRING_IJsonValue, (void **)&iterable);
            ok(hr == S_OK, "QueryInterface(IIterable) returned %lx\n", hr);
            hr = IIterable_IKeyValuePair_HSTRING_IJsonValue_First(iterable, &it);
            ok(hr == S_OK && it, "First returned %lx\n", hr);
            hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_get_HasCurrent(it, &has);
            ok(hr == S_OK && has, "HasCurrent %lx %d\n", hr, has);
            while (has && seen < 20)
            {
                IKeyValuePair_HSTRING_IJsonValue *pair = NULL;
                HSTRING key = NULL;
                IJsonValue *val = NULL;

                hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_get_Current(it, &pair);
                ok(hr == S_OK && pair, "Current returned %lx\n", hr);
                if (pair)
                {
                    hr = IKeyValuePair_HSTRING_IJsonValue_get_Key(pair, &key);
                    ok(hr == S_OK, "get_Key returned %lx\n", hr);
                    hr = IKeyValuePair_HSTRING_IJsonValue_get_Value(pair, &val);
                    ok(hr == S_OK && val, "get_Value returned %lx\n", hr);
                    if (seen < ARRAYSIZE(order) && key)
                        ok(!wcscmp(WindowsGetStringRawBuffer(key, NULL), order[seen]), "pair %u is '%ls', expected '%ls'\n", seen,
                           WindowsGetStringRawBuffer(key, NULL), order[seen]);
                    WindowsDeleteString(key);
                    if (val)
                        IJsonValue_Release(val);
                    IKeyValuePair_HSTRING_IJsonValue_Release(pair);
                }
                seen++;
                hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_MoveNext(it, &has);
                ok(hr == S_OK, "MoveNext returned %lx\n", hr);
            }
            ok(seen == ARRAYSIZE(order), "iterated %u members\n", seen);
            {
                IKeyValuePair_HSTRING_IJsonValue *pair = NULL;
                hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_get_Current(it, &pair);
                ok(hr == E_BOUNDS && !pair, "Current past the end returned %lx\n", hr);
                hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_MoveNext(it, &has);
                ok(hr == S_OK && !has, "MoveNext past the end %lx %d\n", hr, has);
            }
            IIterator_IKeyValuePair_HSTRING_IJsonValue_Release(it);

            /* GetMany */
            hr = IIterable_IKeyValuePair_HSTRING_IJsonValue_First(iterable, &it);
            {
                IKeyValuePair_HSTRING_IJsonValue *pairs[4] = { 0 };
                UINT32 got_count = 99, k;

                hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_GetMany(it, 4, pairs, &got_count);
                ok(hr == S_OK && got_count == 4, "GetMany(4) %lx %u\n", hr, got_count);
                for (k = 0; k < got_count; k++)
                    IKeyValuePair_HSTRING_IJsonValue_Release(pairs[k]);
                hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_GetMany(it, 4, pairs, &got_count);
                ok(hr == S_OK && got_count == 3, "GetMany(4) again %lx %u\n", hr, got_count);
                for (k = 0; k < got_count; k++)
                    IKeyValuePair_HSTRING_IJsonValue_Release(pairs[k]);
                hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_GetMany(it, 4, pairs, &got_count);
                ok(hr == S_OK && got_count == 0, "GetMany(4) at the end %lx %u\n", hr, got_count);
            }

            /* an iterator does not survive a change of the members */
            IIterator_IKeyValuePair_HSTRING_IJsonValue_Release(it);
            hr = IIterable_IKeyValuePair_HSTRING_IJsonValue_First(iterable, &it);
            {
                HSTRING key = mkstrz(L"later");
                IJsonValue *num = make_number(1);
                IKeyValuePair_HSTRING_IJsonValue *pair = NULL;

                IMap_HSTRING_IJsonValue_Insert(map, key, num, &flag);
                IJsonValue_Release(num);
                WindowsDeleteString(key);
                hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_get_Current(it, &pair);
                ok(hr == E_CHANGED_STATE, "Current after a change returned %lx\n", hr);
                hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_MoveNext(it, &has);
                ok(hr == E_CHANGED_STATE, "MoveNext after a change returned %lx\n", hr);
                hr = IIterator_IKeyValuePair_HSTRING_IJsonValue_get_HasCurrent(it, &has);
                ok(hr == E_CHANGED_STATE, "HasCurrent after a change returned %lx\n", hr);
            }
            IIterator_IKeyValuePair_HSTRING_IJsonValue_Release(it);
            IIterable_IKeyValuePair_HSTRING_IJsonValue_Release(iterable);
        }
    }

    /* the view sees the object */
    {
        IMapView_HSTRING_IJsonValue *view = NULL;
        HSTRING key = mkstrz(L"fig");
        IJsonValue *found = NULL;
        IMapView_HSTRING_IJsonValue *first = (void *)(ULONG_PTR)1, *second = (void *)(ULONG_PTR)1;

        hr = IMap_HSTRING_IJsonValue_GetView(map, &view);
        ok(hr == S_OK && view, "GetView returned %lx\n", hr);
        if (view)
        {
            size = 0;
            hr = IMapView_HSTRING_IJsonValue_get_Size(view, &size);
            ok(hr == S_OK && size == 8, "view Size %lx %u\n", hr, size);
            hr = IMapView_HSTRING_IJsonValue_Lookup(view, key, &found);
            ok(hr == S_OK && found, "view Lookup returned %lx\n", hr);
            if (found)
                IJsonValue_Release(found);
            flag = FALSE;
            hr = IMapView_HSTRING_IJsonValue_HasKey(view, key, &flag);
            ok(hr == S_OK && flag, "view HasKey %lx %d\n", hr, flag);
            hr = IMap_HSTRING_IJsonValue_Remove(map, key);
            ok(hr == S_OK, "Remove returned %lx\n", hr);
            hr = IMapView_HSTRING_IJsonValue_Lookup(view, key, &found);
            ok(hr == E_BOUNDS, "view Lookup after Remove returned %lx\n", hr);
            hr = IMapView_HSTRING_IJsonValue_Split(view, &first, &second);
            ok(hr == S_OK && !first && !second, "Split %lx %p %p\n", hr, first, second);
            IMapView_HSTRING_IJsonValue_Release(view);
        }
        WindowsDeleteString(key);
    }

    /* Clear */
    hr = IMap_HSTRING_IJsonValue_Clear(map);
    ok(hr == S_OK, "Clear returned %lx\n", hr);
    size = 99;
    IMap_HSTRING_IJsonValue_get_Size(map, &size);
    ok(size == 0, "Size after Clear %u\n", size);
    expect_text(as_value, L"{}", __LINE__);

    /* GetNamedObject / GetNamedArray / Boolean of the right type */
    {
        IJsonValue *inner = NULL;
        HSTRING key;

        hr = parse(L"{\"o\":{\"x\":1},\"a\":[true],\"b\":false}", &inner);
        ok(hr == S_OK, "Parse returned %lx\n", hr);
        if (inner)
        {
            IJsonObject *top = object_of(inner);

            if (top)
            {
                key = mkstrz(L"o");
                sub = NULL;
                hr = IJsonObject_GetNamedObject(top, key, &sub);
                ok(hr == S_OK && sub, "GetNamedObject returned %lx\n", hr);
                if (sub)
                    IJsonObject_Release(sub);
                WindowsDeleteString(key);
                key = mkstrz(L"a");
                arr = NULL;
                hr = IJsonObject_GetNamedArray(top, key, &arr);
                ok(hr == S_OK && arr, "GetNamedArray returned %lx\n", hr);
                if (arr)
                    IJsonArray_Release(arr);
                WindowsDeleteString(key);
                key = mkstrz(L"b");
                flag = TRUE;
                hr = IJsonObject_GetNamedBoolean(top, key, &flag);
                ok(hr == S_OK && !flag, "GetNamedBoolean %lx %d\n", hr, flag);
                WindowsDeleteString(key);
                IJsonObject_Release(top);
            }
            IJsonValue_Release(inner);
        }
    }

    /* a member that is a container made by the activation (the object itself is a value) */
    {
        IJsonObject *child = new_object();
        IJsonValue *child_value = NULL;
        HSTRING key = mkstrz(L"child");

        if (child)
        {
            IJsonObject_QueryInterface(child, &IID_IJsonValue, (void **)&child_value);
            hr = IJsonObject_SetNamedValue(object, key, child_value);
            ok(hr == S_OK, "SetNamedValue(child) returned %lx\n", hr);
            sub = NULL;
            hr = IJsonObject_GetNamedObject(object, key, &sub);
            ok(hr == S_OK && sub == child, "GetNamedObject(child) %lx %p %p\n", hr, sub, child);
            if (sub)
                IJsonObject_Release(sub);
            expect_text(as_value, L"{\"child\":{}}", __LINE__);
            IJsonValue_Release(child_value);
            IJsonObject_Release(child);
        }
        WindowsDeleteString(key);
    }

    /* a cycle is cut with an error, not followed until the stack ends */
    {
        HSTRING key = mkstrz(L"self");
        HSTRING text = NULL;

        hr = IJsonObject_SetNamedValue(object, key, as_value);
        ok(hr == S_OK, "SetNamedValue(self) returned %lx\n", hr);
        hr = IJsonValue_Stringify(as_value, &text);
        ok(FAILED(hr), "Stringify of a cycle returned %lx\n", hr);
        /* break the cycle so that the object can be freed */
        IMap_HSTRING_IJsonValue_Remove(map, key);
        WindowsDeleteString(key);
    }

    IJsonValue_Release(as_value);
    IMap_HSTRING_IJsonValue_Release(map);
    ok(IJsonObject_Release(object) == 0, "the object is not freed by its last Release\n");
}

START_TEST(Array)
{
    IJsonArray *array;
    IVector_IJsonValue *vector = NULL;
    IJsonValue *as_value = NULL, *value, *got;
    HRESULT hr;
    UINT32 size, index;
    boolean found;

    REQUIRE_CLASSES();

    array = new_array();
    if (!array)
        return;
    hr = IJsonArray_QueryInterface(array, &IID_IVector_IJsonValue, (void **)&vector);
    ok(hr == S_OK, "QueryInterface(IVector) returned %lx\n", hr);
    hr = IJsonArray_QueryInterface(array, &IID_IJsonValue, (void **)&as_value);
    ok(hr == S_OK, "QueryInterface(IJsonValue) returned %lx\n", hr);
    if (!vector || !as_value)
        return;

    size = 99;
    hr = IVector_IJsonValue_get_Size(vector, &size);
    ok(hr == S_OK && size == 0, "empty Size %lx %u\n", hr, size);
    hr = IVector_IJsonValue_get_Size(vector, NULL);
    ok(hr == E_POINTER, "get_Size(NULL) returned %lx\n", hr);
    hr = IVector_IJsonValue_GetAt(vector, 0, &got);
    ok(hr == E_BOUNDS, "GetAt(0) of an empty array returned %lx\n", hr);
    hr = IVector_IJsonValue_RemoveAtEnd(vector);
    ok(hr == E_BOUNDS, "RemoveAtEnd of an empty array returned %lx\n", hr);
    hr = IVector_IJsonValue_RemoveAt(vector, 0);
    ok(hr == E_BOUNDS, "RemoveAt(0) of an empty array returned %lx\n", hr);
    hr = IVector_IJsonValue_SetAt(vector, 0, as_value);
    ok(hr == E_BOUNDS, "SetAt(0) of an empty array returned %lx\n", hr);
    hr = IVector_IJsonValue_InsertAt(vector, 1, as_value);
    ok(hr == E_BOUNDS, "InsertAt(1) of an empty array returned %lx\n", hr);
    hr = IVector_IJsonValue_Append(vector, NULL);
    ok(hr == E_POINTER, "Append(NULL) returned %lx\n", hr);

    /* Append, InsertAt (also at the end), SetAt, RemoveAt */
    {
        IJsonValue *one = make_number(1), *two = make_number(2), *three = make_number(3), *four = make_number(4);

        hr = IVector_IJsonValue_Append(vector, two);
        ok(hr == S_OK, "Append returned %lx\n", hr);
        hr = IVector_IJsonValue_InsertAt(vector, 0, one);
        ok(hr == S_OK, "InsertAt(0) returned %lx\n", hr);
        hr = IVector_IJsonValue_InsertAt(vector, 2, four);
        ok(hr == S_OK, "InsertAt(end) returned %lx\n", hr);
        hr = IVector_IJsonValue_InsertAt(vector, 2, three);
        ok(hr == S_OK, "InsertAt(2) returned %lx\n", hr);
        expect_text(as_value, L"[1,2,3,4]", __LINE__);

        found = FALSE;
        index = 99;
        hr = IVector_IJsonValue_IndexOf(vector, three, &index, &found);
        ok(hr == S_OK && found && index == 2, "IndexOf(three) %lx %d %u\n", hr, found, index);
        hr = IVector_IJsonValue_IndexOf(vector, NULL, &index, &found);
        ok(hr == E_POINTER, "IndexOf(NULL) returned %lx\n", hr);
        {
            IJsonValue *other = make_number(3);
            hr = IVector_IJsonValue_IndexOf(vector, other, &index, &found);
            ok(hr == S_OK && !found && index == 0, "IndexOf(another 3) %lx %d %u (identity, not equality)\n", hr, found, index);
            IJsonValue_Release(other);
        }

        hr = IVector_IJsonValue_SetAt(vector, 1, four);
        ok(hr == S_OK, "SetAt returned %lx\n", hr);
        expect_text(as_value, L"[1,4,3,4]", __LINE__);
        hr = IVector_IJsonValue_RemoveAt(vector, 0);
        ok(hr == S_OK, "RemoveAt returned %lx\n", hr);
        hr = IVector_IJsonValue_RemoveAtEnd(vector);
        ok(hr == S_OK, "RemoveAtEnd returned %lx\n", hr);
        expect_text(as_value, L"[4,3]", __LINE__);

        IJsonValue_Release(one);
        IJsonValue_Release(two);
        IJsonValue_Release(three);
        IJsonValue_Release(four);
    }

    /* an element is kept alive by the array */
    value = make_string(L"kept");
    hr = IVector_IJsonValue_Append(vector, value);
    ok(hr == S_OK, "Append returned %lx\n", hr);
    ok(IJsonValue_Release(value) == 1, "the array does not hold a reference to its element\n");
    got = NULL;
    hr = IVector_IJsonValue_GetAt(vector, 2, &got);
    ok(hr == S_OK && got, "GetAt(2) returned %lx\n", hr);
    if (got)
    {
        HSTRING out = NULL;
        IJsonValue_GetString(got, &out);
        ok(out && !wcscmp(WindowsGetStringRawBuffer(out, NULL), L"kept"), "element 2 is not 'kept'\n");
        WindowsDeleteString(out);
        IJsonValue_Release(got);
    }

    /* GetMany */
    {
        IJsonValue *items[5] = { 0 };
        UINT32 count = 99, k;

        hr = IVector_IJsonValue_GetMany(vector, 0, 5, items, &count);
        ok(hr == S_OK && count == 3, "GetMany(0, 5) %lx %u\n", hr, count);
        for (k = 0; k < count; k++)
            IJsonValue_Release(items[k]);
        hr = IVector_IJsonValue_GetMany(vector, 2, 5, items, &count);
        ok(hr == S_OK && count == 1, "GetMany(2, 5) %lx %u\n", hr, count);
        if (count)
            IJsonValue_Release(items[0]);
        hr = IVector_IJsonValue_GetMany(vector, 3, 5, items, &count);
        ok(hr == S_OK && count == 0, "GetMany(3, 5) %lx %u\n", hr, count);
        hr = IVector_IJsonValue_GetMany(vector, 4, 5, items, &count);
        ok(hr == E_BOUNDS && count == 0, "GetMany(4, 5) %lx %u\n", hr, count);
    }

    /* the view and the iterator follow the array */
    {
        IVectorView_IJsonValue *view = NULL;
        IIterable_IJsonValue *iterable = NULL;
        IIterator_IJsonValue *it = NULL;
        UINT32 seen = 0;
        boolean has = FALSE;

        hr = IVector_IJsonValue_GetView(vector, &view);
        ok(hr == S_OK && view, "GetView returned %lx\n", hr);
        if (view)
        {
            size = 0;
            hr = IVectorView_IJsonValue_get_Size(view, &size);
            ok(hr == S_OK && size == 3, "view Size %lx %u\n", hr, size);
            hr = IVectorView_IJsonValue_GetAt(view, 3, &got);
            ok(hr == E_BOUNDS, "view GetAt(3) returned %lx\n", hr);
            IVectorView_IJsonValue_Release(view);
        }

        hr = IJsonArray_QueryInterface(array, &IID_IIterable_IJsonValue, (void **)&iterable);
        ok(hr == S_OK, "QueryInterface(IIterable) returned %lx\n", hr);
        hr = IIterable_IJsonValue_First(iterable, &it);
        ok(hr == S_OK && it, "First returned %lx\n", hr);
        hr = IIterator_IJsonValue_get_HasCurrent(it, &has);
        while (SUCCEEDED(hr) && has && seen < 10)
        {
            got = NULL;
            hr = IIterator_IJsonValue_get_Current(it, &got);
            ok(hr == S_OK && got, "Current returned %lx\n", hr);
            if (got)
                IJsonValue_Release(got);
            seen++;
            hr = IIterator_IJsonValue_MoveNext(it, &has);
            ok(hr == S_OK, "MoveNext returned %lx\n", hr);
        }
        ok(seen == 3, "iterated %u elements\n", seen);
        hr = IIterator_IJsonValue_get_Current(it, &got);
        ok(hr == E_BOUNDS, "Current past the end returned %lx\n", hr);
        IIterator_IJsonValue_Release(it);

        hr = IIterable_IJsonValue_First(iterable, &it);
        value = make_number(9);
        IVector_IJsonValue_Append(vector, value);
        IJsonValue_Release(value);
        hr = IIterator_IJsonValue_MoveNext(it, &has);
        ok(hr == E_CHANGED_STATE, "MoveNext after a change returned %lx\n", hr);
        IIterator_IJsonValue_Release(it);
        IIterable_IJsonValue_Release(iterable);
    }

    /* ReplaceAll, Clear */
    {
        IJsonValue *items[2];

        items[0] = make_string(L"x");
        items[1] = make_string(L"y");
        hr = IVector_IJsonValue_ReplaceAll(vector, 2, items);
        ok(hr == S_OK, "ReplaceAll returned %lx\n", hr);
        expect_text(as_value, L"[\"x\",\"y\"]", __LINE__);
        items[1] = NULL;
        hr = IVector_IJsonValue_ReplaceAll(vector, 2, items);
        ok(hr == E_POINTER, "ReplaceAll with a NULL element returned %lx\n", hr);
        expect_text(as_value, L"[\"x\",\"y\"]", __LINE__);
        IJsonValue_Release(items[0]);
        hr = IVector_IJsonValue_Clear(vector);
        ok(hr == S_OK, "Clear returned %lx\n", hr);
        expect_text(as_value, L"[]", __LINE__);
        hr = IVector_IJsonValue_ReplaceAll(vector, 0, NULL);
        ok(hr == S_OK, "ReplaceAll(0) returned %lx\n", hr);
    }

    /* a cycle is cut with an error */
    {
        HSTRING text = NULL;

        hr = IVector_IJsonValue_Append(vector, as_value);
        ok(hr == S_OK, "Append(self) returned %lx\n", hr);
        hr = IJsonValue_Stringify(as_value, &text);
        ok(FAILED(hr), "Stringify of a cycle returned %lx\n", hr);
        IVector_IJsonValue_Clear(vector);
    }

    /* typed getters of the array on a parsed document */
    {
        IJsonValue *doc = NULL;

        hr = parse(L"[ {\"a\":1}, [2], \"s\", 4, true ]", &doc);
        ok(hr == S_OK, "Parse returned %lx\n", hr);
        if (doc)
        {
            IJsonArray *top = array_of(doc);
            IJsonObject *o = NULL;
            IJsonArray *a = NULL;
            HSTRING s = NULL;
            double d = 0;
            boolean b = FALSE;

            if (top)
            {
                hr = IJsonArray_GetObjectAt(top, 0, &o);
                ok(hr == S_OK && o, "GetObjectAt(0) %lx\n", hr);
                if (o)
                    IJsonObject_Release(o);
                hr = IJsonArray_GetArrayAt(top, 1, &a);
                ok(hr == S_OK && a, "GetArrayAt(1) %lx\n", hr);
                if (a)
                    IJsonArray_Release(a);
                hr = IJsonArray_GetStringAt(top, 2, &s);
                ok(hr == S_OK && s, "GetStringAt(2) %lx\n", hr);
                WindowsDeleteString(s);
                hr = IJsonArray_GetNumberAt(top, 3, &d);
                ok(hr == S_OK && d == 4.0, "GetNumberAt(3) %lx\n", hr);
                hr = IJsonArray_GetBooleanAt(top, 4, &b);
                ok(hr == S_OK && b, "GetBooleanAt(4) %lx\n", hr);
                hr = IJsonArray_GetObjectAt(top, 1, &o);
                ok(hr == E_ILLEGAL_METHOD_CALL, "GetObjectAt of an array returned %lx\n", hr);
                hr = IJsonArray_GetArrayAt(top, 0, &a);
                ok(hr == E_ILLEGAL_METHOD_CALL, "GetArrayAt of an object returned %lx\n", hr);
                hr = IJsonArray_GetBooleanAt(top, 3, &b);
                ok(hr == E_ILLEGAL_METHOD_CALL, "GetBooleanAt of a number returned %lx\n", hr);
                hr = IJsonArray_GetNumberAt(top, 5, &d);
                ok(hr == E_BOUNDS, "GetNumberAt(5) returned %lx\n", hr);
                hr = IJsonArray_GetNumberAt(top, 3, NULL);
                ok(hr == E_INVALIDARG, "GetNumberAt(NULL) returned %lx\n", hr);
                IJsonArray_Release(top);
            }
            IJsonValue_Release(doc);
        }
    }

    IJsonValue_Release(as_value);
    IVector_IJsonValue_Release(vector);
    ok(IJsonArray_Release(array) == 0, "the array is not freed by its last Release\n");
}

/* a corpus of documents the mutation loop starts from */
static const WCHAR *Corpus[] =
{
    L"null", L"true", L"false", L"0", L"-12.5e-3", L"\"text\"", L"\"\\u00e9\\ud83d\\ude00\\n\\\"\\\\\"", L"[]", L"{}",
    L"[1,2,3,[4,[5,[6]]]]",
    L"{\"a\":1,\"b\":[true,false,null],\"c\":{\"d\":\"e\",\"f\":[{},[]]},\"g\":-0.5e10}",
    L"  [ { \"k\" : \"v\\\"w\" } , 1.0E+2 , \"\\/\\b\\f\\n\\r\\t\" ]  ",
    L"{\"\":\"\",\"x\":{\"x\":{\"x\":{\"x\":[[[[[]]]]]}}}}",
    L"[1e308,1e-308,123456789012345678901234567890,0.000000000000000000001]",
};

static UINT32 Rng = 0x2545f491;

static UINT32 next_random(void)
{
    Rng ^= Rng << 13;
    Rng ^= Rng >> 17;
    Rng ^= Rng << 5;
    return Rng;
}

/* JsonObject.Parse/TryParse and JsonArray.Parse/TryParse agree with JsonValue.Parse: they accept exactly the documents
 * of their own type, and refuse every other one with the same codes */
static void check_typed_parse(HSTRING str, HRESULT value_hr, IJsonValue *value, UINT32 round)
{
    IJsonObjectStatics *ostat = ObjectStatics;
    IJsonArrayStatics *astat = ArrayStatics;
    JsonValueType type = JsonValueType_Null;
    IJsonObject *object = NULL;
    IJsonArray *array = NULL;
    boolean ok_flag = 3;
    HRESULT hr;

    if (SUCCEEDED(value_hr))
        IJsonValue_get_ValueType(value, &type);

    hr = IJsonObjectStatics_Parse(ostat, str, &object);
    if (SUCCEEDED(value_hr) && type == JsonValueType_Object)
        ok(hr == S_OK && object, "round %lu: JsonObject.Parse returned %lx\n", round, hr);
    else
        ok(hr == (SUCCEEDED(value_hr) ? WEB_E_INVALID_JSON_STRING : value_hr) && !object, "round %lu: JsonObject.Parse returned %lx, value parse %lx\n", round, hr, value_hr);
    if (object)
        IJsonObject_Release(object);

    object = NULL;
    hr = IJsonObjectStatics_TryParse(ostat, str, &object, &ok_flag);
    ok(hr == S_OK && (ok_flag == (SUCCEEDED(value_hr) && type == JsonValueType_Object)) && (!!object == !!ok_flag),
       "round %lu: JsonObject.TryParse %lx %d %p\n", round, hr, ok_flag, object);
    if (object)
        IJsonObject_Release(object);

    hr = IJsonArrayStatics_Parse(astat, str, &array);
    if (SUCCEEDED(value_hr) && type == JsonValueType_Array)
        ok(hr == S_OK && array, "round %lu: JsonArray.Parse returned %lx\n", round, hr);
    else
        ok(hr == (SUCCEEDED(value_hr) ? WEB_E_INVALID_JSON_STRING : value_hr) && !array, "round %lu: JsonArray.Parse returned %lx, value parse %lx\n", round, hr, value_hr);
    if (array)
        IJsonArray_Release(array);

    array = NULL;
    ok_flag = 3;
    hr = IJsonArrayStatics_TryParse(astat, str, &array, &ok_flag);
    ok(hr == S_OK && (ok_flag == (SUCCEEDED(value_hr) && type == JsonValueType_Array)) && (!!array == !!ok_flag),
       "round %lu: JsonArray.TryParse %lx %d %p\n", round, hr, ok_flag, array);
    if (array)
        IJsonArray_Release(array);
}

START_TEST(Mutation)
{
    static const WCHAR pieces[] = L"[]{},:\"\\/ \t\r\n-+.eE0123456789abcdefnulltruefalse\u00e9";
    static const UINT32 rounds = 10000;
    UINT32 round, accepted = 0, rejected = 0;
    WCHAR buffer[600];

    REQUIRE_CLASSES();

    for (round = 0; round < rounds; round++)
    {
        const WCHAR *seed = Corpus[next_random() % ARRAYSIZE(Corpus)];
        UINT32 len = (UINT32)wcslen(seed), edits, e;
        IJsonValue *value = NULL, *again = NULL;
        HSTRING str, text, text2;
        HRESULT hr;

        memcpy(buffer, seed, len * sizeof(WCHAR));
        edits = 1 + next_random() % 4;
        for (e = 0; e < edits; e++)
        {
            UINT32 pos = len ? next_random() % len : 0, kind = next_random() % 6;

            switch (kind)
            {
                case 0: /* replace one character */
                    if (len)
                        buffer[pos] = pieces[next_random() % (ARRAYSIZE(pieces) - 1)];
                    break;
                case 1: /* flip a bit */
                    if (len)
                        buffer[pos] ^= (WCHAR)(1u << (next_random() % 16));
                    break;
                case 2: /* delete one character */
                    if (len)
                    {
                        memmove(buffer + pos, buffer + pos + 1, (len - pos - 1) * sizeof(WCHAR));
                        len--;
                    }
                    break;
                case 3: /* insert one character */
                    if (len < ARRAYSIZE(buffer) - 2)
                    {
                        memmove(buffer + pos + 1, buffer + pos, (len - pos) * sizeof(WCHAR));
                        buffer[pos] = pieces[next_random() % (ARRAYSIZE(pieces) - 1)];
                        len++;
                    }
                    break;
                case 4: /* truncate */
                    len = pos;
                    break;
                default: /* duplicate a slice */
                    if (len && len < ARRAYSIZE(buffer) / 2)
                    {
                        UINT32 n = 1 + next_random() % (len - pos);
                        memmove(buffer + pos + n, buffer + pos, (len - pos) * sizeof(WCHAR));
                        len += n;
                    }
                    break;
            }
        }

        str = mkstr(buffer, len);
        hr = IJsonValueStatics_Parse(Statics, str, &value);
        check_typed_parse(str, hr, value, round);
        if (SUCCEEDED(hr))
        {
            accepted++;
            ok(value != NULL, "round %lu: Parse succeeded with no value\n", round);
            if (value)
            {
                /* a document that parses writes a text that parses again and writes the same text */
                hr = IJsonValue_Stringify(value, &text);
                ok(hr == S_OK, "round %lu: Stringify returned %lx\n", round, hr);
                if (hr == S_OK)
                {
                    hr = IJsonValueStatics_Parse(Statics, text, &again);
                    ok(hr == S_OK, "round %lu: the output of Stringify does not parse: %lx\n", round, hr);
                    if (again)
                    {
                        hr = IJsonValue_Stringify(again, &text2);
                        ok(hr == S_OK, "round %lu: second Stringify returned %lx\n", round, hr);
                        if (hr == S_OK)
                        {
                            INT32 order = 1;
                            WindowsCompareStringOrdinal(text, text2, &order);
                            ok(order == 0, "round %lu: Stringify is not stable\n", round);
                            WindowsDeleteString(text2);
                        }
                        IJsonValue_Release(again);
                    }
                    WindowsDeleteString(text);
                }
                IJsonValue_Release(value);
            }
        }
        else
        {
            rejected++;
            ok(hr == WEB_E_INVALID_JSON_STRING || hr == WEB_E_INVALID_JSON_NUMBER, "round %lu: Parse failed with %lx\n", round, hr);
            ok(value == NULL, "round %lu: a failed Parse left a value\n", round);
        }
        WindowsDeleteString(str);
    }

    trace("mutation rounds %u: %u accepted, %u rejected\n", rounds, accepted, rejected);
    ok(accepted > 100 && rejected > 100, "the mutations are not mixed enough: %u accepted, %u rejected\n", accepted, rejected);
}

START_TEST(NewInterfaces)
{
    IJsonObject *object = NULL, *dflt_object = NULL;
    IJsonArray *array = NULL;
    IJsonValue *value = NULL, *null_value = NULL;
    boolean flag;
    HSTRING str, out;
    HRESULT hr;
    UINT32 i;

    REQUIRE_CLASSES();

    /* JsonObject.Parse / TryParse */
    str = mkstrz(L" {\"a\":[1,2],\"b\":{\"c\":true}} ");
    hr = IJsonObjectStatics_Parse(ObjectStatics, str, &object);
    ok(hr == S_OK && object, "JsonObject.Parse returned %lx\n", hr);
    if (object)
    {
        IJsonValue *as_value = NULL;
        IJsonObject_QueryInterface(object, &IID_IJsonValue, (void **)&as_value);
        expect_text(as_value, L"{\"a\":[1,2],\"b\":{\"c\":true}}", __LINE__);
        IJsonValue_Release(as_value);
        IJsonObject_Release(object);
    }
    hr = IJsonObjectStatics_Parse(ObjectStatics, str, NULL);
    ok(hr == E_POINTER, "JsonObject.Parse(NULL result) returned %lx\n", hr);
    hr = IJsonObjectStatics_Parse(ObjectStatics, NULL, &object);
    ok(hr == WEB_E_INVALID_JSON_STRING && !object, "JsonObject.Parse(NULL) returned %lx\n", hr);
    WindowsDeleteString(str);

    /* a document of another type is not a JsonObject, and not a JsonArray */
    str = mkstrz(L"[1]");
    hr = IJsonObjectStatics_Parse(ObjectStatics, str, &object);
    ok(hr == WEB_E_INVALID_JSON_STRING && !object, "JsonObject.Parse of an array returned %lx\n", hr);
    flag = TRUE;
    hr = IJsonObjectStatics_TryParse(ObjectStatics, str, &object, &flag);
    ok(hr == S_OK && !flag && !object, "JsonObject.TryParse of an array returned %lx %d\n", hr, flag);
    hr = IJsonArrayStatics_Parse(ArrayStatics, str, &array);
    ok(hr == S_OK && array, "JsonArray.Parse returned %lx\n", hr);
    if (array)
    {
        double d = 0;
        hr = IJsonArray_GetNumberAt(array, 0, &d);
        ok(hr == S_OK && d == 1.0, "GetNumberAt %lx\n", hr);
        IJsonArray_Release(array);
    }
    WindowsDeleteString(str);
    str = mkstrz(L"{}");
    hr = IJsonArrayStatics_Parse(ArrayStatics, str, &array);
    ok(hr == WEB_E_INVALID_JSON_STRING && !array, "JsonArray.Parse of an object returned %lx\n", hr);
    flag = TRUE;
    hr = IJsonArrayStatics_TryParse(ArrayStatics, str, &array, &flag);
    ok(hr == S_OK && !flag && !array, "JsonArray.TryParse of an object returned %lx %d\n", hr, flag);
    hr = IJsonObjectStatics_TryParse(ObjectStatics, str, &object, &flag);
    ok(hr == S_OK && flag && object, "JsonObject.TryParse of {} returned %lx %d\n", hr, flag);
    if (object)
        IJsonObject_Release(object);
    hr = IJsonObjectStatics_TryParse(ObjectStatics, str, NULL, &flag);
    ok(hr == E_POINTER, "TryParse(NULL result) returned %lx\n", hr);
    hr = IJsonArrayStatics_TryParse(ArrayStatics, str, &array, NULL);
    ok(hr == E_POINTER, "TryParse(NULL succeeded) returned %lx\n", hr);
    hr = IJsonArrayStatics_Parse(ArrayStatics, str, NULL);
    ok(hr == E_POINTER, "JsonArray.Parse(NULL result) returned %lx\n", hr);
    WindowsDeleteString(str);

    /* every malformed document fails through the typed statics with the code of JsonValue.Parse */
    for (i = 0; i < ARRAYSIZE(Malformed); i++)
    {
        IJsonObject *o = (IJsonObject *)(ULONG_PTR)1;
        IJsonArray *a = (IJsonArray *)(ULONG_PTR)1;

        str = mkstrz(Malformed[i].input);
        hr = IJsonObjectStatics_Parse(ObjectStatics, str, &o);
        ok(hr == Malformed[i].hr && !o, "row %lu '%ls': JsonObject.Parse returned %lx\n", i, Malformed[i].input, hr);
        hr = IJsonArrayStatics_Parse(ArrayStatics, str, &a);
        ok(hr == Malformed[i].hr && !a, "row %lu '%ls': JsonArray.Parse returned %lx\n", i, Malformed[i].input, hr);
        flag = TRUE;
        hr = IJsonObjectStatics_TryParse(ObjectStatics, str, &o, &flag);
        ok(hr == S_OK && !flag && !o, "row %lu: JsonObject.TryParse %lx\n", i, hr);
        hr = IJsonArrayStatics_TryParse(ArrayStatics, str, &a, &flag);
        ok(hr == S_OK && !flag && !a, "row %lu: JsonArray.TryParse %lx\n", i, hr);
        WindowsDeleteString(str);
    }

    /* JsonValue.CreateNullValue */
    hr = IJsonValueStatics2_CreateNullValue(Statics2, NULL);
    ok(hr == E_POINTER, "CreateNullValue(NULL) returned %lx\n", hr);
    hr = IJsonValueStatics2_CreateNullValue(Statics2, &null_value);
    ok(hr == S_OK && null_value, "CreateNullValue returned %lx\n", hr);
    if (null_value)
    {
        JsonValueType type = 99;
        hr = IJsonValue_get_ValueType(null_value, &type);
        ok(hr == S_OK && type == JsonValueType_Null, "ValueType %lx %d\n", hr, type);
        expect_text(null_value, L"null", __LINE__);
    }

    /* the default-value getters of JsonObject */
    hr = parse(L"{\"s\":\"text\",\"n\":3.5,\"b\":true,\"o\":{\"x\":1},\"a\":[7],\"z\":null}", &value);
    ok(hr == S_OK, "Parse returned %lx\n", hr);
    if (value)
    {
        IJsonObjectWithDefaultValues *dv = NULL;
        IJsonObject *top = object_of(value);

        hr = IJsonObject_QueryInterface(top, &IID_IJsonObjectWithDefaultValues, (void **)&dv);
        ok(hr == S_OK && dv, "QueryInterface(IJsonObjectWithDefaultValues) returned %lx\n", hr);
        dflt_object = new_object();
        array = new_array();
        if (dv)
        {
            HSTRING name, dstr = mkstrz(L"fallback");
            IJsonValue *got = NULL;
            double d = 0;
            boolean b = 3;
            IJsonObject *go = NULL;
            IJsonArray *ga = NULL;

            /* present: the member, whatever the default */
            name = mkstrz(L"s");
            out = NULL;
            hr = IJsonObjectWithDefaultValues_GetNamedStringOrDefault(dv, name, dstr, &out);
            ok(hr == S_OK && out && !wcscmp(WindowsGetStringRawBuffer(out, NULL), L"text"), "GetNamedStringOrDefault %lx\n", hr);
            WindowsDeleteString(out);
            hr = IJsonObjectWithDefaultValues_GetNamedNumberOrDefault(dv, name, 9.0, &d);
            ok(hr == E_ILLEGAL_METHOD_CALL, "GetNamedNumberOrDefault of a string member returned %lx\n", hr);
            hr = IJsonObjectWithDefaultValues_GetNamedValueOrDefault(dv, name, null_value, &got);
            ok(hr == S_OK && got && got != null_value, "GetNamedValueOrDefault of a member %lx\n", hr);
            if (got)
                IJsonValue_Release(got);
            WindowsDeleteString(name);

            name = mkstrz(L"n");
            hr = IJsonObjectWithDefaultValues_GetNamedNumberOrDefault(dv, name, 9.0, &d);
            ok(hr == S_OK && d == 3.5, "GetNamedNumberOrDefault %lx %f\n", hr, d);
            WindowsDeleteString(name);
            name = mkstrz(L"b");
            hr = IJsonObjectWithDefaultValues_GetNamedBooleanOrDefault(dv, name, FALSE, &b);
            ok(hr == S_OK && b == TRUE, "GetNamedBooleanOrDefault %lx %d\n", hr, b);
            WindowsDeleteString(name);
            name = mkstrz(L"o");
            hr = IJsonObjectWithDefaultValues_GetNamedObjectOrDefault(dv, name, dflt_object, &go);
            ok(hr == S_OK && go && go != dflt_object, "GetNamedObjectOrDefault %lx\n", hr);
            if (go)
                IJsonObject_Release(go);
            WindowsDeleteString(name);
            name = mkstrz(L"a");
            hr = IJsonObjectWithDefaultValues_GetNamedArrayOrDefault(dv, name, array, &ga);
            ok(hr == S_OK && ga && ga != array, "GetNamedArrayOrDefault %lx\n", hr);
            if (ga)
                IJsonArray_Release(ga);
            WindowsDeleteString(name);

            /* missing: the default, a reference to the very same object */
            name = mkstrz(L"missing");
            out = NULL;
            hr = IJsonObjectWithDefaultValues_GetNamedStringOrDefault(dv, name, dstr, &out);
            ok(hr == S_OK && out && !wcscmp(WindowsGetStringRawBuffer(out, NULL), L"fallback"), "default string %lx\n", hr);
            WindowsDeleteString(out);
            out = (HSTRING)(ULONG_PTR)1;
            hr = IJsonObjectWithDefaultValues_GetNamedStringOrDefault(dv, name, NULL, &out);
            ok(hr == S_OK && !out, "NULL default string %lx %p\n", hr, out);
            hr = IJsonObjectWithDefaultValues_GetNamedNumberOrDefault(dv, name, 9.0, &d);
            ok(hr == S_OK && d == 9.0, "default number %lx %f\n", hr, d);
            hr = IJsonObjectWithDefaultValues_GetNamedBooleanOrDefault(dv, name, TRUE, &b);
            ok(hr == S_OK && b == TRUE, "default boolean %lx %d\n", hr, b);
            go = NULL;
            hr = IJsonObjectWithDefaultValues_GetNamedObjectOrDefault(dv, name, dflt_object, &go);
            ok(hr == S_OK && go == dflt_object, "default object %lx %p\n", hr, go);
            if (go)
                IJsonObject_Release(go);
            ga = NULL;
            hr = IJsonObjectWithDefaultValues_GetNamedArrayOrDefault(dv, name, array, &ga);
            ok(hr == S_OK && ga == array, "default array %lx %p\n", hr, ga);
            if (ga)
                IJsonArray_Release(ga);
            got = NULL;
            hr = IJsonObjectWithDefaultValues_GetNamedValueOrDefault(dv, name, null_value, &got);
            ok(hr == S_OK && got == null_value, "default value %lx %p\n", hr, got);
            if (got)
                IJsonValue_Release(got);
            hr = IJsonObjectWithDefaultValues_GetNamedValueOrDefault(dv, name, null_value, NULL);
            ok(hr == E_POINTER, "NULL result returned %lx\n", hr);
            WindowsDeleteString(name);

            /* a member of another type is an error, not the default */
            name = mkstrz(L"a");
            go = NULL;
            hr = IJsonObjectWithDefaultValues_GetNamedObjectOrDefault(dv, name, dflt_object, &go);
            ok(hr == E_ILLEGAL_METHOD_CALL && !go, "array member as object returned %lx\n", hr);
            WindowsDeleteString(name);
            name = mkstrz(L"z");
            hr = IJsonObjectWithDefaultValues_GetNamedBooleanOrDefault(dv, name, TRUE, &b);
            ok(hr == E_ILLEGAL_METHOD_CALL, "null member as boolean returned %lx\n", hr);
            WindowsDeleteString(name);
            WindowsDeleteString(dstr);
            IJsonObjectWithDefaultValues_Release(dv);
        }
        IJsonObject_Release(top);
        IJsonValue_Release(value);
    }
    if (dflt_object)
        IJsonObject_Release(dflt_object);
    if (array)
        IJsonArray_Release(array);
    if (null_value)
        IJsonValue_Release(null_value);

    /* JsonError.GetJsonStatus */
    {
        static const struct { HRESULT hr; JsonErrorStatus status; } rows[] =
        {
            { WEB_E_INVALID_JSON_STRING, JsonErrorStatus_InvalidJsonString },
            { WEB_E_INVALID_JSON_NUMBER, JsonErrorStatus_InvalidJsonNumber },
            { WEB_E_JSON_VALUE_NOT_FOUND, JsonErrorStatus_JsonValueNotFound },
            { S_OK, JsonErrorStatus_Unknown },
            { E_FAIL, JsonErrorStatus_Unknown },
            { E_ILLEGAL_METHOD_CALL, JsonErrorStatus_Unknown },
            { E_BOUNDS, JsonErrorStatus_Unknown },
            { (HRESULT)0x83750006, JsonErrorStatus_Unknown },
            { (HRESULT)0x8375000a, JsonErrorStatus_Unknown },
        };
        JsonErrorStatus status;
        IActivationFactory *factory = NULL;
        IInspectable *inspectable = (IInspectable *)(ULONG_PTR)1;

        for (i = 0; i < ARRAYSIZE(rows); i++)
        {
            status = 99;
            hr = IJsonErrorStatics2_GetJsonStatus(ErrorStatics, rows[i].hr, &status);
            ok(hr == S_OK && status == rows[i].status, "GetJsonStatus(%lx) returned %lx, %d\n", rows[i].hr, hr, status);
        }
        hr = IJsonErrorStatics2_GetJsonStatus(ErrorStatics, WEB_E_INVALID_JSON_STRING, NULL);
        ok(hr == E_POINTER, "GetJsonStatus(NULL) returned %lx\n", hr);
        ok(JsonErrorStatus_Unknown == 0 && JsonErrorStatus_InvalidJsonString == 1 && JsonErrorStatus_InvalidJsonNumber == 2 &&
           JsonErrorStatus_JsonValueNotFound == 3 && JsonErrorStatus_ImplementationLimit == 4, "documented values\n");

        /* the errors this DLL returns map to their members */
        hr = parse(L"[1,", &value);
        status = 99;
        IJsonErrorStatics2_GetJsonStatus(ErrorStatics, hr, &status);
        ok(status == JsonErrorStatus_InvalidJsonString, "status of a bad string %d\n", status);
        hr = parse(L"1e999", &value);
        IJsonErrorStatics2_GetJsonStatus(ErrorStatics, hr, &status);
        ok(status == JsonErrorStatus_InvalidJsonNumber, "status of a bad number %d\n", status);
        object = new_object();
        if (object)
        {
            HSTRING name = mkstrz(L"none");
            double d;
            hr = IJsonObject_GetNamedNumber(object, name, &d);
            IJsonErrorStatics2_GetJsonStatus(ErrorStatics, hr, &status);
            ok(status == JsonErrorStatus_JsonValueNotFound, "status of a missing value %d\n", status);
            WindowsDeleteString(name);
            IJsonObject_Release(object);
        }

        /* a static class has no instance */
        {
            HSTRING cls = mkstrz(CLASS_ERROR);
            hr = RoActivateInstance(cls, &inspectable);
            WindowsDeleteString(cls);
            ok(FAILED(hr), "RoActivateInstance(JsonError) returned %lx\n", hr);
            (void)factory;
        }
    }
}

/*
 * Windows.Web.Http.HttpClient: activation and the object's identity interfaces. The IID of IHttpClient is that of the public
 * Windows SDK metadata. Only what any implementation of the class must do is pinned here (activation succeeds, the object
 * answers IHttpClient, IClosable and IStringable, the runtime class name is the class name, Close can be called twice);
 * the request methods are not tested yet.
 */
DEFINE_GUID(IID_IHttpClient_Test, 0x7fda1151, 0x3574, 0x4880, 0xa8, 0xba, 0xe6, 0xb1, 0xe0, 0x06, 0x1f, 0x3d);
DEFINE_GUID(IID_IHttpClientFactory_Test, 0xc30c4eca, 0xe3fa, 0x4f99, 0xaf, 0xb4, 0x63, 0xcc, 0x65, 0x00, 0x94, 0x62);
DEFINE_GUID(IID_Unlisted_Test, 0x12345678, 0x9abc, 0xdef0, 0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde, 0xf0);

START_TEST(HttpClient)
{
    IActivationFactory *factory = NULL;
    IInspectable *client = NULL, *same = NULL;
    IUnknown *stringable_unk = NULL;
    IClosable *closable = NULL;
    HSTRING cls, name = NULL;
    HRESULT hr;
    void *factory2 = NULL, *none = NULL;
    const WCHAR *raw;
    UINT32 len;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(hr) && hr != S_FALSE)
    {
        skip("RoInitialize returned %lx\n", hr);
        return;
    }

    cls = mkstrz(L"Windows.Web.Http.HttpClient");
    hr = RoGetActivationFactory(cls, &IID_IActivationFactory, (void **)&factory);
    /* Windows 10 and this system register the class: not registered is a failure, not a skip */
    ok(hr == S_OK, "RoGetActivationFactory returned %lx\n", hr);
    if (!factory)
    {
        WindowsDeleteString(cls);
        return;
    }

    hr = IActivationFactory_QueryInterface(factory, &IID_IHttpClientFactory_Test, &factory2);
    ok(hr == S_OK, "QueryInterface(IHttpClientFactory) returned %lx\n", hr);
    if (factory2)
        IUnknown_Release((IUnknown *)factory2);

    hr = IActivationFactory_ActivateInstance(factory, &client);
    ok(hr == S_OK, "ActivateInstance returned %lx\n", hr);
    ok(client != NULL, "no instance\n");
    IActivationFactory_Release(factory);
    if (!client)
    {
        WindowsDeleteString(cls);
        return;
    }

    hr = IInspectable_QueryInterface(client, &IID_IHttpClient_Test, (void **)&same);
    ok(hr == S_OK, "QueryInterface(IHttpClient) returned %lx\n", hr);
    if (same)
        IInspectable_Release(same);

    hr = IInspectable_QueryInterface(client, &IID_IStringable, (void **)&stringable_unk);
    ok(hr == S_OK, "QueryInterface(IStringable) returned %lx\n", hr);
    if (stringable_unk)
        IUnknown_Release(stringable_unk);

    hr = IInspectable_QueryInterface(client, &IID_IClosable, (void **)&closable);
    ok(hr == S_OK, "QueryInterface(IClosable) returned %lx\n", hr);
    if (closable)
    {
        hr = IClosable_Close(closable);
        ok(hr == S_OK, "Close returned %lx\n", hr);
        hr = IClosable_Close(closable);
        ok(hr == S_OK, "second Close returned %lx\n", hr);
        IClosable_Release(closable);
    }

    hr = IInspectable_QueryInterface(client, &IID_Unlisted_Test, &none);
    ok(hr == E_NOINTERFACE, "QueryInterface(unlisted) returned %lx\n", hr);
    ok(none == NULL, "unlisted interface returned %p\n", none);

    hr = IInspectable_GetRuntimeClassName(client, &name);
    ok(hr == S_OK, "GetRuntimeClassName returned %lx\n", hr);
    if (name)
    {
        raw = WindowsGetStringRawBuffer(name, &len);
        ok(len == wcslen(L"Windows.Web.Http.HttpClient") && !wcscmp(raw, L"Windows.Web.Http.HttpClient"),
           "class name %ls\n", raw);
        WindowsDeleteString(name);
    }

    IInspectable_Release(client);
    WindowsDeleteString(cls);
}
