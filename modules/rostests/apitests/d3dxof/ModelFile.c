/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IDirectXFile::CreateEnumObject with names, counts and levels of many sizes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define COBJMACROS
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <dxfile.h>
#include <stdarg.h>
#include <stdio.h>

#define ID "<3D82AB43-62DA-11cf-AB39-0020AF71E433>"
#define FILE_SIZE 0x40000

static HRESULT (WINAPI *s_DirectXFileCreate)(LPDIRECTXFILE *);

/* The file is put directly before a page that cannot be read */
static PUCHAR s_Pages;
static CHAR s_Text[FILE_SIZE];
static UINT s_Length;

static IDirectXFile *s_File;
static IDirectXFileEnumObject *s_Enum;
static IDirectXFileData *s_Data;

static void Start(BOOL Binary)
{
    memcpy(s_Text, Binary ? "xof 0302bin 0032" : "xof 0302txt 0032", 16);
    s_Length = 16;
}

static void Add(const char *Format, ...)
{
    va_list Args;

    va_start(Args, Format);
    s_Length += _vsnprintf(s_Text + s_Length, FILE_SIZE - s_Length, Format, Args);
    va_end(Args);
}

static void AddWord(WORD Value)
{
    memcpy(s_Text + s_Length, &Value, sizeof(Value));
    s_Length += sizeof(Value);
}

static void AddDword(DWORD Value)
{
    memcpy(s_Text + s_Length, &Value, sizeof(Value));
    s_Length += sizeof(Value);
}

/* 1: a name, 2: a string */
static void AddToken(WORD Token, const char *String, UINT Length)
{
    AddWord(Token);
    AddDword(Length);
    memcpy(s_Text + s_Length, String, Length);
    s_Length += Length;
}

static const char *Name(char First, UINT Length)
{
    static char Names[4][60001];
    static UINT Next;
    char *Result = Names[Next++ % 4];

    memset(Result, 'n', Length);
    Result[0] = First;
    Result[Length] = 0;
    return Result;
}

static void Close(void)
{
    if (s_Data)
        IDirectXFileData_Release(s_Data);
    if (s_Enum)
        IDirectXFileEnumObject_Release(s_Enum);
    if (s_File)
        IDirectXFile_Release(s_File);
    s_Data = NULL;
    s_Enum = NULL;
    s_File = NULL;
}

/* Opens the file and gets its first object. A file that is wrong fails in one of the two */
static BOOL Open(int Line, HRESULT Expected)
{
    DXFILELOADMEMORY Memory;
    HRESULT hr;

    Memory.lpMemory = s_Pages + FILE_SIZE - s_Length;
    Memory.dSize = s_Length;
    memcpy(Memory.lpMemory, s_Text, s_Length);

    if (!s_File)
    {
        hr = s_DirectXFileCreate(&s_File);
        ok_(__FILE__, Line)(hr == DXFILE_OK, "DirectXFileCreate returned 0x%lx\n", hr);
        if (hr != DXFILE_OK)
            return FALSE;
    }
    hr = IDirectXFile_CreateEnumObject(s_File, &Memory, DXFILELOAD_FROMMEMORY, &s_Enum);
    if (hr == DXFILE_OK)
        hr = IDirectXFileEnumObject_GetNextDataObject(s_Enum, &s_Data);
    ok_(__FILE__, Line)(hr == Expected, "the file gave 0x%lx\n", hr);
    return hr == DXFILE_OK;
}

static void Check(int Line, HRESULT Expected)
{
    Open(Line, Expected);
    Close();
}

static void CheckName(int Line, IDirectXFileObject *Object, const char *Expected)
{
    char Buffer[600] = "";
    DWORD Size = sizeof(Buffer);
    HRESULT hr;

    hr = IDirectXFileObject_GetName(Object, Buffer, &Size);
    ok_(__FILE__, Line)(hr == DXFILE_OK, "GetName returned 0x%lx\n", hr);
    ok_(__FILE__, Line)(!strcmp(Buffer, Expected), "name of %u characters\n", (UINT)strlen(Buffer));
    ok_(__FILE__, Line)(Size == strlen(Expected) + 1, "size %lu\n", Size);
}

static void CheckData(int Line, const char *Member, const DWORD *Expected, DWORD Count)
{
    DWORD Size = 0;
    PVOID Data = NULL;
    HRESULT hr;

    hr = IDirectXFileData_GetData(s_Data, Member, &Size, &Data);
    ok_(__FILE__, Line)(hr == DXFILE_OK, "GetData returned 0x%lx\n", hr);
    ok_(__FILE__, Line)(Size == Count * sizeof(DWORD), "size %lu\n", Size);
    if (hr == DXFILE_OK && Size == Count * sizeof(DWORD))
        ok_(__FILE__, Line)(!memcmp(Data, Expected, Size), "other data\n");
}

/* An object with a name, and one with a reference to it */
static void TestObjectName(UINT Length)
{
    IDirectXFileObject *Child;
    IDirectXFileDataReference *Reference;
    IDirectXFileData *Target;
    const char *Object = Name('o', Length);
    const DWORD Value = 7;
    HRESULT hr;

    winetest_push_context("object name %u", Length);
    Start(FALSE);
    Add("template T { " ID " DWORD a; [...] }\nT %s { 7; }\nT { 8; { %s } }\n", Object, Object);
    if (Open(__LINE__, DXFILE_OK))
    {
        CheckName(__LINE__, (IDirectXFileObject *)s_Data, Object);
        CheckData(__LINE__, "a", &Value, 1);
        IDirectXFileData_Release(s_Data);
        s_Data = NULL;
        hr = IDirectXFileEnumObject_GetNextDataObject(s_Enum, &s_Data);
        ok(hr == DXFILE_OK, "GetNextDataObject returned 0x%lx\n", hr);
        if (hr == DXFILE_OK)
        {
            hr = IDirectXFileData_GetNextObject(s_Data, &Child);
            ok(hr == DXFILE_OK, "GetNextObject returned 0x%lx\n", hr);
        }
        if (hr == DXFILE_OK)
        {
            CheckName(__LINE__, Child, Object);
            hr = IDirectXFileObject_QueryInterface(Child, &IID_IDirectXFileDataReference, (PVOID *)&Reference);
            ok(hr == S_OK, "QueryInterface returned 0x%lx\n", hr);
            if (hr == S_OK)
            {
                hr = IDirectXFileDataReference_Resolve(Reference, &Target);
                ok(hr == DXFILE_OK, "Resolve returned 0x%lx\n", hr);
                if (hr == DXFILE_OK)
                {
                    CheckName(__LINE__, (IDirectXFileObject *)Target, Object);
                    IDirectXFileData_Release(Target);
                }
                IDirectXFileDataReference_Release(Reference);
            }
            IDirectXFileObject_Release(Child);
        }
    }
    Close();
    winetest_pop_context();
}

static void TestTemplateName(UINT Length)
{
    const char *Template = Name('t', Length);
    const DWORD Value = 9;

    winetest_push_context("template name %u", Length);
    Start(FALSE);
    Add("template %s { " ID " DWORD a; }\ntemplate U { " ID " %s b; }\nU { 9;; }\n", Template, Template);
    if (Open(__LINE__, DXFILE_OK))
        CheckData(__LINE__, NULL, &Value, 1);
    Close();
    winetest_pop_context();
}

/* The names are found up to 40 characters; the data is there with longer ones too */
static void TestMemberName(UINT Length)
{
    static const DWORD Values[] = { 5, 6 };
    const char *Member = Name('m', Length);
    DWORD Size;
    PVOID Data;
    HRESULT hr;

    winetest_push_context("member name %u", Length);
    Start(FALSE);
    Add("template T { " ID " DWORD %s; DWORD z; [ %s, %s " ID " ] }\nT { 5; 6; }\n",
        Member, Name('c', Length), Name('d', Length));
    if (Open(__LINE__, DXFILE_OK))
    {
        CheckData(__LINE__, NULL, Values, 2);
        CheckData(__LINE__, "z", Values + 1, 1);
        if (Length <= 40)
            CheckData(__LINE__, Member, Values, 1);
        else
        {
            hr = IDirectXFileData_GetData(s_Data, Member, &Size, &Data);
            ok(hr == DXFILEERR_BADDATAREFERENCE, "GetData returned 0x%lx\n", hr);
        }
    }
    Close();
    winetest_pop_context();
}

/* The name is also a string of the object */
static void TestBinaryName(UINT Length, HRESULT Expected)
{
    static const GUID Guid = { 0x3D82AB43, 0x62DA, 0x11cf, { 0xAB, 0x39, 0, 0x20, 0xAF, 0x71, 0xE4, 0x33 } };
    const char *Object = Name('b', Length);
    LPSTR *Strings;
    DWORD Size;
    HRESULT hr;
    UINT i;

    for (i = 1; i <= 2; i++)
    {
        winetest_push_context("binary %s %u", i == 1 ? "name" : "string", Length);
        Start(TRUE);
        AddWord(31);                    /* template */
        AddToken(1, "T", 1);
        AddWord(10);                    /* { */
        AddWord(5);                     /* GUID */
        memcpy(s_Text + s_Length, &Guid, sizeof(Guid));
        s_Length += sizeof(Guid);
        AddWord(49);                    /* STRING */
        AddToken(1, "s", 1);
        AddWord(20);                    /* ; */
        AddWord(11);                    /* } */
        AddToken(1, "T", 1);
        AddToken(1, i == 1 ? Object : "x", i == 1 ? Length : 1);
        AddWord(10);
        AddToken(2, i == 2 ? Object : "x", i == 2 ? Length : 1);
        AddWord(20);
        AddWord(11);
        if (Open(__LINE__, Expected))
        {
            CheckName(__LINE__, (IDirectXFileObject *)s_Data, i == 1 ? Object : "x");
            Size = 0;
            hr = IDirectXFileData_GetData(s_Data, "s", &Size, (PVOID *)&Strings);
            ok(hr == DXFILE_OK && Size == sizeof(LPSTR), "GetData returned 0x%lx, size %lu\n", hr, Size);
            if (hr == DXFILE_OK && Size == sizeof(LPSTR))
                ok(!strcmp(*Strings, i == 2 ? Object : "x"), "other string\n");
        }
        Close();
        winetest_pop_context();
    }
}

/* Members of a template, its restrictions, other templates before it, and child objects */
static void TestCounts(UINT Members, UINT Restrictions, UINT Templates, UINT Children, HRESULT Expected)
{
    IDirectXFileObject *Child;
    UINT i;

    winetest_push_context("%u members %u restrictions %u templates %u children", Members, Restrictions, Templates, Children);
    Start(FALSE);
    for (i = 1; i < Templates; i++)
        Add("template T%u { " ID " DWORD a; }\n", i);
    Add("template T { " ID "\n");
    for (i = 0; i < Members; i++)
        Add("DWORD m%u;\n", i);
    for (i = 0; i < Restrictions; i++)
        Add("%s T", i ? "," : "[");
    Add("%s }\nT {\n", Restrictions ? "]" : "[...]");
    for (i = 0; i < Members; i++)
        Add("%u;", i);
    for (i = 0; i < Children; i++)
    {
        if (i % 2)
            Add("{ first }\n");
        else
        {
            Add("T %s {", i ? "" : "first");
            Add("1;");
            Add("}\n");
        }
    }
    Add("}\n");
    if (Open(__LINE__, Expected))
    {
        for (i = 0; i <= Children && IDirectXFileData_GetNextObject(s_Data, &Child) == DXFILE_OK; i++)
            IDirectXFileObject_Release(Child);
        ok(i == Children, "%u children\n", i);
    }
    Close();
    winetest_pop_context();
}

/* Objects inside each other; the last one has templates that are members of each other */
static void TestLevels(UINT Objects, UINT Templates, HRESULT Expected)
{
    UINT i;

    winetest_push_context("%u objects %u templates", Objects, Templates);
    Start(FALSE);
    Add("template T { " ID " [...] }\ntemplate T0 { " ID " DWORD a; }\n");
    for (i = 1; i < Templates; i++)
        Add("template T%u { " ID " T%u a; }\n", i, i - 1);
    for (i = 1; i < Objects; i++)
        Add("T {\n");
    Add("T%u { 1;", Templates - 1);
    for (i = 0; i < Objects; i++)
        Add(" }");
    Add("\n");
    Check(__LINE__, Expected);
    winetest_pop_context();
}

/* Members that are templates themselves. The members around them keep their names, places and sizes */
static void TestInnerTemplates(void)
{
    static const DWORD Single[] = { 2, 5, 6, 10, 11, 4 };
    static const DWORD Faces[] = { 2, 1, 7, 2, 8, 9, 3 };
    static const DWORD Levels[] = { 1, 2, 20, 21, 30, 40, 50 };
    static const DWORD Empty[] = { 1, 5 };

    Start(FALSE);
    Add("template V { " ID " DWORD x; DWORD y; }\n"
        "template T { " ID " DWORD n; V v; array DWORD a[n]; DWORD z; }\n"
        "T { 2; 5; 6;; 10, 11; 4; }\n");
    if (Open(__LINE__, DXFILE_OK))
    {
        CheckData(__LINE__, NULL, Single, 6);
        CheckData(__LINE__, "n", Single, 1);
        CheckData(__LINE__, "v", Single + 1, 2);
        CheckData(__LINE__, "a", Single + 3, 2);
        CheckData(__LINE__, "z", Single + 5, 1);
    }
    Close();

    /* As the faces of a mesh: an array of objects, each with a size and an array */
    Start(FALSE);
    Add("template F { " ID " DWORD k; array DWORD i[k]; }\n"
        "template T { " ID " DWORD n; array F f[n]; DWORD z; }\n"
        "T { 2; 1; 7;, 2; 8, 9;; 3; }\n");
    if (Open(__LINE__, DXFILE_OK))
    {
        CheckData(__LINE__, NULL, Faces, 7);
        CheckData(__LINE__, "n", Faces, 1);
        CheckData(__LINE__, "f", Faces + 1, 5);
        CheckData(__LINE__, "z", Faces + 6, 1);
    }
    Close();

    /* Two levels */
    Start(FALSE);
    Add("template F { " ID " DWORD k; array DWORD i[k]; }\n"
        "template G { " ID " F f; DWORD g; }\n"
        "template T { " ID " DWORD n; G g; array DWORD a[n]; DWORD z; }\n"
        "T { 1; 2; 20, 21;; 30;; 40; 50; }\n");
    if (Open(__LINE__, DXFILE_OK))
    {
        CheckData(__LINE__, NULL, Levels, 7);
        CheckData(__LINE__, "n", Levels, 1);
        CheckData(__LINE__, "g", Levels + 1, 4);
        CheckData(__LINE__, "a", Levels + 5, 1);
        CheckData(__LINE__, "z", Levels + 6, 1);
    }
    Close();

    /* An inner object that has nothing in it */
    Start(FALSE);
    Add("template S { " ID " array DWORD q[0]; }\n"
        "template T { " ID " DWORD n; S s; array DWORD a[n]; }\nT { 1; 5; }\n");
    if (Open(__LINE__, DXFILE_OK))
    {
        CheckData(__LINE__, NULL, Empty, 2);
        CheckData(__LINE__, "a", Empty + 1, 1);
    }
    Close();
}

/* Files that fit into all limits */
static void TestSmall(void)
{
    static const UINT Lengths[] = { 1, 2, 38, 39 };
    static const DWORD Array[] = { 3, 10, 11, 12, 4 };
    UINT i;

    for (i = 0; i < _countof(Lengths); i++)
    {
        TestObjectName(Lengths[i]);
        TestTemplateName(Lengths[i]);
        TestMemberName(Lengths[i]);
        TestBinaryName(Lengths[i], DXFILE_OK);
    }
    TestMemberName(40);

    TestCounts(1, 0, 1, 0, DXFILE_OK);
    TestCounts(50, 0, 1, 0, DXFILE_OK);
    TestCounts(50, 1, 1, 0, DXFILE_OK);
    TestCounts(1, 199, 1, 0, DXFILE_OK);
    TestCounts(1, 200, 1, 0, DXFILE_OK);
    TestCounts(1, 0, 198, 0, DXFILE_OK);
    TestCounts(1, 0, 199, 0, DXFILE_OK);
    TestCounts(1, 0, 1, 1, DXFILE_OK);
    TestCounts(1, 0, 1, 2, DXFILE_OK);
    TestCounts(1, 0, 1, 199, DXFILE_OK);
    TestCounts(1, 0, 1, 200, DXFILE_OK);

    TestLevels(1, 1, DXFILE_OK);
    TestLevels(1, 198, DXFILE_OK);
    TestLevels(1000, 1, DXFILE_OK);

    /* The size of an array is in the object */
    Start(FALSE);
    Add("template T { " ID " DWORD n; array DWORD a[n]; DWORD b; }\nT { 3; 10, 11, 12; 4; }\n");
    if (Open(__LINE__, DXFILE_OK))
    {
        CheckData(__LINE__, NULL, Array, 5);
        CheckData(__LINE__, "a", Array + 1, 3);
    }
    Close();
}

/* Files that do not */
static void TestLarge(void)
{
    static const UINT Lengths[] = { 40, 41, 55, 56, 57, 71, 72, 73, 200, 510, 511 };
    const DWORD Value = 6;
    UINT i;

    for (i = 0; i < _countof(Lengths); i++)
    {
        TestObjectName(Lengths[i]);
        TestTemplateName(Lengths[i]);
        TestMemberName(Lengths[i]);
        TestBinaryName(Lengths[i], DXFILE_OK);
    }
    TestBinaryName(512, DXFILEERR_PARSEERROR);
    TestBinaryName(513, DXFILEERR_PARSEERROR);
    TestBinaryName(600, DXFILEERR_PARSEERROR);
    TestBinaryName(60000, DXFILEERR_PARSEERROR);

    TestCounts(51, 0, 1, 0, DXFILEERR_PARSEERROR);
    TestCounts(51, 1, 1, 0, DXFILEERR_PARSEERROR);
    TestCounts(2000, 0, 1, 0, DXFILEERR_PARSEERROR);
    TestCounts(1, 201, 1, 0, DXFILEERR_PARSEERROR);
    TestCounts(1, 5000, 1, 0, DXFILEERR_PARSEERROR);
    TestCounts(1, 0, 200, 0, DXFILEERR_PARSEERROR);
    TestCounts(1, 0, 1000, 0, DXFILEERR_PARSEERROR);
    TestCounts(1, 0, 1, 201, DXFILEERR_PARSEERROR);
    TestCounts(1, 0, 1, 202, DXFILEERR_PARSEERROR);
    TestCounts(1, 0, 1, 1500, DXFILEERR_PARSEERROR);

    TestLevels(1999, 1, DXFILE_OK);
    TestLevels(1999, 2, DXFILE_OK);
    TestLevels(1999, 3, DXFILEERR_PARSEERROR);
    TestLevels(1999, 198, DXFILEERR_PARSEERROR);
    TestLevels(2001, 1, DXFILEERR_PARSEERROR);

    /* References to a name that nothing has, behind other references */
    Start(FALSE);
    Add("template T { " ID " DWORD a; [...] }\nT x { 1; { x } { x } { x } { y } }\n");
    Check(__LINE__, DXFILEERR_PARSEERROR);

    /* The size of an array is in an array */
    Start(FALSE);
    Add("template T { " ID " array DWORD n[0]; array DWORD a[n]; }\nT { 5; }\n");
    Check(__LINE__, DXFILEERR_PARSEERROR);

    /* An identifier without an end, at the end of the file */
    for (i = 37; i < 52; i++)
    {
        Start(FALSE);
        Add("template T { <%s", Name('3', i));
        Check(__LINE__, DXFILEERR_PARSEERROR);
    }

    /* Nothing stays from a template that is wrong */
    Start(FALSE);
    Add("template T { " ID " array DWORD a[2]; DWORD b; [ T, T ] DWORD }\n");
    if (!Open(__LINE__, DXFILEERR_PARSEERROR))
    {
        Start(FALSE);
        Add("template T { " ID " DWORD a; }\nT { 6; }\n");
        if (Open(__LINE__, DXFILE_OK))
            CheckData(__LINE__, NULL, &Value, 1);
    }
    Close();
}

START_TEST(ModelFile)
{
    HMODULE Module;
    DWORD Old;

    Module = LoadLibraryW(L"d3dxof.dll");
    s_DirectXFileCreate = Module ? (PVOID)GetProcAddress(Module, "DirectXFileCreate") : NULL;
    ok(s_DirectXFileCreate != NULL, "no DirectXFileCreate\n");
    s_Pages = VirtualAlloc(NULL, FILE_SIZE + 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(s_Pages != NULL, "no memory\n");
    if (!s_DirectXFileCreate || !s_Pages)
        return;
    VirtualProtect(s_Pages + FILE_SIZE, 0x1000, PAGE_NOACCESS, &Old);

    TestSmall();
    TestInnerTemplates();
    TestLarge();
    VirtualFree(s_Pages, 0, MEM_RELEASE);
}
