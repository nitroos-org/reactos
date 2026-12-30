/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for well-formed MIME messages and the mhtml: protocol
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static char Message[200000];

static const char Head[] =
    "From: =?utf-8?Q?A?= <a@example.test>\r\n"
    "Subject: one\r\n\ttwo\r\n   three\r\n"
    "X-Folded: a\r\n b\r\n c\r\n d\r\n e\r\n f\r\n g\r\n h\r\n"
    "MIME-Version: 1.0\r\n"
    "Content-Type: multipart/related;\r\n\ttype=\"text/html\";\r\n\tnote=\"a \\\"b\\\" c\\\\d\";\r\n\tboundary=\"----=_Outer\"\r\n"
    "\r\n"
    "Text before the first part.\r\n"
    "\r\n"
    "------=_Outer\r\n"
    "Content-Type: multipart/alternative;\r\n\tboundary=\"----=_Inner\"\r\n"
    "\r\n"
    "\r\n"
    "------=_Inner\r\n"
    "Content-Type: text/plain\r\n"
    "\r\n"
    "plain text\r\n"
    "------=_Inner\r\n"
    "Content-Type: text/html; charset=\"us-ascii\"\r\n"
    "Content-Transfer-Encoding: quoted-printable\r\n"
    "Content-Location: http://page.test/start.htm\r\n"
    "\r\n"
    "<html><body>a=3Db</body></html>\r\n"
    "------=_Inner--\r\n"
    "\r\n"
    "------=_Outer\r\n"
    "Content-Type: text/plain\r\n"
    "Content-Location: http://page.test/long.txt\r\n"
    "\r\n";

static const char Tail[] =
    "\r\n------=_Outer\r\n"
    "Content-Type: application/octet-stream\r\n"
    "Content-Transfer-Encoding: base64\r\n"
    "Content-Location: http://page.test/data.bin\r\n"
    "\r\n"
    "VGVzdA==\r\n"
    "------=_Outer--\r\n";

static ULONG BuildMessage(ULONG BodySize)
{
    ULONG i, Length;

    strcpy(Message, Head);
    Length = strlen(Message);
    for (i = 0; i < BodySize; i++)
        Message[Length++] = (i % 72 == 70) ? '\r' : (i % 72 == 71) ? '\n' : 'a' + i % 26;
    /* The body has no line end of its own */
    Message[Length - 1] = 'z';
    Message[Length - 2] = 'z';
    strcpy(Message + Length, Tail);
    return Length + strlen(Tail);
}

static void TestSize(ULONG BodySize)
{
    static char Buffer[200000];
    IMimeMessage *Msg;
    IMimeBody *Body;
    IStream *Data;
    HBODY *List;
    ULONG Count, Size;
    HRESULT hr;

    Size = BuildMessage(BodySize);
    Msg = LoadMemory(Message, Size, &hr);
    ok(hr == S_OK, "%lu: Load: 0x%08lx\n", BodySize, hr);
    if (!Msg)
        return;

    ok_int(CountBodies(Msg), 6);

    GetString(Msg, HBODY_ROOT, "Subject", Buffer, sizeof(Buffer));
    ok_str(Buffer, "one two three");
    GetString(Msg, HBODY_ROOT, "X-Folded", Buffer, sizeof(Buffer));
    ok_str(Buffer, "a b c d e f g h");
    ok_int(GetParameter(Msg, "note", Buffer, sizeof(Buffer)), 9);
    ok_str(Buffer, "a \"b\" c\\d");
    GetParameter(Msg, "boundary", Buffer, sizeof(Buffer));
    ok_str(Buffer, "----=_Outer");

    hr = IMimeMessage_GetAttachments(Msg, &Count, &List);
    ok(hr == S_OK, "GetAttachments: 0x%08lx\n", hr);
    ok_int(Count, 4);
    if (Count == 4)
    {
        GetString(Msg, List[1], "Content-Location", Buffer, sizeof(Buffer));
        ok_str(Buffer, "http://page.test/start.htm");

        hr = IMimeMessage_BindToObject(Msg, List[2], &IID_IMimeBody, (void **)&Body);
        ok(hr == S_OK, "BindToObject: 0x%08lx\n", hr);
        hr = IMimeBody_GetData(Body, IET_BINARY, &Data);
        ok(hr == S_OK, "GetData: 0x%08lx\n", hr);
        Count = ReadAll(Data, Buffer, sizeof(Buffer));
        ok(Count == BodySize, "%lu: the part has %lu bytes\n", BodySize, Count);
        ok(!memcmp(Buffer, Message + strlen(Head), BodySize), "%lu: the part differs\n", BodySize);
        IStream_Release(Data);
        IMimeBody_Release(Body);

        hr = IMimeMessage_BindToObject(Msg, List[3], &IID_IMimeBody, (void **)&Body);
        ok(hr == S_OK, "BindToObject: 0x%08lx\n", hr);
        hr = IMimeBody_GetData(Body, IET_BINARY, &Data);
        ok(hr == S_OK, "GetData: 0x%08lx\n", hr);
        ReadAll(Data, Buffer, sizeof(Buffer));
        ok_str(Buffer, "Test");
        IStream_Release(Data);
        IMimeBody_Release(Body);
    }
    CoTaskMemFree(List);
    IMimeMessage_Release(Msg);
}

START_TEST(MimeWellFormed)
{
    ULONG Size;
    HRESULT hr = CoInitialize(NULL);

    ok(hr == S_OK, "CoInitialize: 0x%08lx\n", hr);
    /* Every position of the boundary lines relative to the parser's 1024 byte reads */
    for (Size = 100; Size < 100 + 1024 + 40; Size++)
        TestSize(Size);
    TestSize(150000);
    CoUninitialize();
}
