/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for malformed MIME messages: Load fails or gives a message, and the process stays healthy
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static char Message[400000];
static char Value[400000];

static void Check(const char *Name, ULONG Size, LONG Bodies)
{
    IMimeMessage *Msg;
    HRESULT hr;
    ULONG Count;

    Msg = LoadMemory(Message, Size, &hr);
    trace("%s: Load 0x%08lx\n", Name, hr);
    if (!Msg)
        return;
    Count = CountBodies(Msg);
    ok(Count == Bodies, "%s: %lu bodies, expected %ld\n", Name, Count, Bodies);
    IMimeMessage_Release(Msg);
    ok(HeapValidate(GetProcessHeap(), 0, NULL), "%s: the heap is damaged\n", Name);
}

static void TestBackslash(void)
{
    static const struct { const char *Text; const char *Expected; } Tests[] =
    {
        { "abc\\", "abc" },
        { "\"abc\\", "abc" },
        { "\\", "" },
        { "\"\\", "" },
        { "a\\\\", "a\\" },
        { "a\\\\\\", "a\\" },
        { "\"a\\\"", "a\"" },
        { "\"a\\\\\"", "a\\" },
    };
    IMimeMessage *Msg;
    HRESULT hr;
    ULONG i, Pass;

    for (i = 0; i < _countof(Tests); i++)
    {
        for (Pass = 0; Pass < 2; Pass++)
        {
            sprintf(Message, "Content-Type: text/plain; name=%s%s", Tests[i].Text, Pass ? "\r\n\r\nbody\r\n" : "; x=y\r\n\r\nbody\r\n");
            Msg = LoadMemory(Message, strlen(Message), &hr);
            ok(hr == S_OK, "%lu: Load: 0x%08lx\n", i, hr);
            if (!Msg)
                continue;
            GetParameter(Msg, "name", Value, sizeof(Value));
            /* An open quote takes the next parameter in */
            if (Pass || Tests[i].Text[0] != '"' || i == 7)
                ok(!strcmp(Value, Tests[i].Expected), "%lu: '%s', expected '%s'\n", i, Value, Tests[i].Expected);
            IMimeMessage_Release(Msg);
        }
    }
}

static void TestTruncated(void)
{
    static const char Text[] =
        "Subject: one\r\n two\r\n"
        "Content-Type: multipart/mixed;\r\n boundary=\"b\"\r\n"
        "\r\n"
        "--b\r\n"
        "Content-Type: text/plain;\r\n\tname=\"x\"\r\n"
        "\r\n"
        "text\r\n"
        "--b--\r\n";
    IMimeMessage *Msg;
    HRESULT hr;
    ULONG Size;

    /* Cut at every position */
    for (Size = 0; Size <= strlen(Text); Size++)
    {
        Msg = LoadMemory(Text, Size, &hr);
        if (Msg)
        {
            if (Size == strlen(Text))
                ok_int(CountBodies(Msg), 2);
            else
                CountBodies(Msg);
            IMimeMessage_Release(Msg);
        }
        ok(HeapValidate(GetProcessHeap(), 0, NULL), "%lu: the heap is damaged\n", Size);
    }

    Msg = LoadMemory("Subject: one\r\n two", 18, &hr);
    if (Msg)
    {
        GetString(Msg, HBODY_ROOT, "Subject", Value, sizeof(Value));
        ok_str(Value, "one two");
        IMimeMessage_Release(Msg);
    }

    memcpy(Message, "Subject: a\0b\r\nTo: c\r\n\r\nbody", 28);
    Check("NUL in a header", 28, 1);
}

static ULONG BoundaryMessage(ULONG Length)
{
    ULONG Size;

    memset(Value, 'B', Length);
    Value[Length] = 0;
    Size = sprintf(Message, "Content-Type: multipart/mixed; boundary=%s\r\n\r\n--%s\r\n\r\none\r\n--%s\r\n\r\ntwo\r\n--%s--\r\n",
                   Value, Value, Value, Value);
    return Size;
}

static void TestBoundary(void)
{
    static const ULONG Lengths[] = { 1, 69, 70, 71, 1000, 1017, 1018, 1019, 1020, 1021, 1022, 1024, 1025, 2000, 5000, 60000 };
    char Name[40];
    ULONG i;

    for (i = 0; i < _countof(Lengths); i++)
    {
        sprintf(Name, "boundary of %lu", Lengths[i]);
        Check(Name, BoundaryMessage(Lengths[i]), 3);
    }
}

static ULONG NestedMessage(ULONG Depth)
{
    ULONG i, Size = 0;

    for (i = 0; i < Depth; i++)
    {
        if (i)
            Size += sprintf(Message + Size, "--b%lu\r\n", i - 1);
        Size += sprintf(Message + Size, "Content-Type: multipart/mixed; boundary=b%lu\r\n\r\n", i);
    }
    Size += sprintf(Message + Size, "--b%lu\r\n\r\ntext\r\n", Depth - 1);
    for (i = Depth; i > 0; i--)
        Size += sprintf(Message + Size, "--b%lu--\r\n", i - 1);
    return Size;
}

static void TestNesting(void)
{
    ULONG i, Size, Start;

    Check("20 levels", NestedMessage(20), 21);
    Check("100 levels", NestedMessage(100), 101);
    Check("1000 levels", NestedMessage(1000), 101);

    /* Each part names the boundary that separates it from the next one */
    Size = sprintf(Message, "Content-Type: multipart/mixed; boundary=b\r\n\r\n");
    for (i = 0; i < 40; i++)
        Size += sprintf(Message + Size, "--b\r\nContent-Type: multipart/mixed; boundary=b\r\n\r\ntext\r\n");
    Size += sprintf(Message + Size, "--b--\r\n");
    Start = GetTickCount();
    Check("one boundary for all", Size, 41);
    ok(GetTickCount() - Start < 5000, "It took %lu ms\n", GetTickCount() - Start);

    /* The last inner part is closed by the outer boundary line only */
    Size = sprintf(Message, "Content-Type: multipart/mixed; boundary=out\r\n\r\n--out\r\nContent-Type: multipart/mixed; boundary=in\r\n\r\n"
                            "--in\r\n\r\none\r\n--in\r\n--out\r\n\r\ntwo\r\n--out--\r\n");
    Check("inner multipart without an end", Size, 4);
}

/* A stream that gives a few bytes per call */
typedef struct
{
    IStream IStream_iface;
    IStream *Base;
    ULONG Limit;
} SHORT_STREAM;

static HRESULT STDMETHODCALLTYPE Short_QueryInterface(IStream *Iface, REFIID Iid, void **Out)
{
    if (IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &IID_ISequentialStream) || IsEqualIID(Iid, &IID_IStream))
    {
        *Out = Iface;
        return S_OK;
    }
    *Out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE Short_AddRef(IStream *Iface) { return 2; }
static ULONG STDMETHODCALLTYPE Short_Release(IStream *Iface) { return 1; }
static HRESULT STDMETHODCALLTYPE Short_Read(IStream *Iface, void *Buffer, ULONG Size, ULONG *Read)
{
    SHORT_STREAM *This = CONTAINING_RECORD(Iface, SHORT_STREAM, IStream_iface);
    return IStream_Read(This->Base, Buffer, min(Size, This->Limit), Read);
}
static HRESULT STDMETHODCALLTYPE Short_Seek(IStream *Iface, LARGE_INTEGER Move, DWORD Origin, ULARGE_INTEGER *New)
{
    return IStream_Seek(CONTAINING_RECORD(Iface, SHORT_STREAM, IStream_iface)->Base, Move, Origin, New);
}
static HRESULT STDMETHODCALLTYPE Short_Stat(IStream *Iface, STATSTG *Stat, DWORD Flags)
{
    return IStream_Stat(CONTAINING_RECORD(Iface, SHORT_STREAM, IStream_iface)->Base, Stat, Flags);
}

static void TestShortReads(void)
{
    static IStreamVtbl Vtbl;
    static const ULONG Limits[] = { 100, 1023, 1024 };
    SHORT_STREAM Stream;
    IMimeMessage *Msg;
    HRESULT hr;
    ULONG i, Size;

    Vtbl.QueryInterface = Short_QueryInterface;
    Vtbl.AddRef = Short_AddRef;
    Vtbl.Release = Short_Release;
    Vtbl.Read = Short_Read;
    Vtbl.Seek = Short_Seek;
    Vtbl.Stat = Short_Stat;
    Stream.IStream_iface.lpVtbl = &Vtbl;

    for (i = 0; i < _countof(Limits); i++)
    {
        Stream.Limit = Limits[i];
        Size = BoundaryMessage(300);
        Stream.Base = StreamFromMemory(Message, Size);
        Msg = LoadStream(&Stream.IStream_iface, &hr);
        ok(hr == S_OK, "%lu: Load: 0x%08lx\n", Limits[i], hr);
        if (Msg)
        {
            ok_int(CountBodies(Msg), 3);
            IMimeMessage_Release(Msg);
        }
        IStream_Release(Stream.Base);
    }
}

START_TEST(MimeMalformed)
{
    HRESULT hr = CoInitialize(NULL);

    ok(hr == S_OK, "CoInitialize: 0x%08lx\n", hr);
    TestBackslash();
    TestTruncated();
    TestBoundary();
    TestNesting();
    TestShortReads();
    CoUninitialize();
}
