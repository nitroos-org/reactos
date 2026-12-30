/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Common helpers of the MIME message tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

#define COBJMACROS
#include <apitest.h>
#include <objbase.h>
#include <ole2.h>
#include <mimeole.h>
#include <stdio.h>

static inline IStream *StreamFromMemory(const char *Data, ULONG Size)
{
    LARGE_INTEGER Zero = { { 0 } };
    IStream *Stream;
    HRESULT hr;

    hr = CreateStreamOnHGlobal(NULL, TRUE, &Stream);
    ok(hr == S_OK, "CreateStreamOnHGlobal: 0x%08lx\n", hr);
    hr = IStream_Write(Stream, Data, Size, NULL);
    ok(hr == S_OK, "Write: 0x%08lx\n", hr);
    IStream_Seek(Stream, Zero, STREAM_SEEK_SET, NULL);
    return Stream;
}

/* Returns the message, or NULL when Load refused it */
static inline IMimeMessage *LoadStream(IStream *Stream, HRESULT *Result)
{
    IMimeMessage *Message;
    HRESULT hr;

    hr = MimeOleCreateMessage(NULL, &Message);
    ok(hr == S_OK, "MimeOleCreateMessage: 0x%08lx\n", hr);
    *Result = IMimeMessage_Load(Message, Stream);
    ok(HeapValidate(GetProcessHeap(), 0, NULL), "The heap is damaged after Load\n");
    if (FAILED(*Result))
    {
        IMimeMessage_Release(Message);
        return NULL;
    }
    return Message;
}

static inline IMimeMessage *LoadMemory(const char *Data, ULONG Size, HRESULT *Result)
{
    IStream *Stream = StreamFromMemory(Data, Size);
    IMimeMessage *Message = LoadStream(Stream, Result);

    IStream_Release(Stream);
    return Message;
}

static inline ULONG CountBodies(IMimeMessage *Message)
{
    ULONG Count = 0;
    HRESULT hr = IMimeMessage_CountBodies(Message, HBODY_ROOT, TRUE, &Count);

    ok(hr == S_OK, "CountBodies: 0x%08lx\n", hr);
    return Count;
}

static inline void GetString(IMimeMessage *Message, HBODY Body, const char *Name, char *Buffer, ULONG Size)
{
    PROPVARIANT Value;
    HRESULT hr;

    Value.vt = VT_LPSTR;
    Value.pszVal = NULL;
    hr = IMimeMessage_GetBodyProp(Message, Body, Name, 0, &Value);
    if (hr != S_OK)
    {
        _snprintf(Buffer, Size, "0x%08lx", hr);
        return;
    }
    lstrcpynA(Buffer, Value.pszVal, Size);
    PropVariantClear(&Value);
}

/* Reads the value of a Content-Type parameter of the root body, returns its length or -1 */
static inline int GetParameter(IMimeMessage *Message, const char *Name, char *Buffer, ULONG Size)
{
    MIMEPARAMINFO *Info;
    IMimeAllocator *Allocator;
    IMimeBody *Body;
    ULONG Count, i;
    HRESULT hr;
    int Length = -1;

    Buffer[0] = 0;
    hr = IMimeMessage_BindToObject(Message, HBODY_ROOT, &IID_IMimeBody, (void **)&Body);
    ok(hr == S_OK, "BindToObject: 0x%08lx\n", hr);
    if (hr != S_OK)
        return -1;
    hr = IMimeBody_GetParameters(Body, "Content-Type", &Count, &Info);
    if (hr == S_OK && Count)
    {
        for (i = 0; i < Count; i++)
        {
            if (lstrcmpiA(Info[i].pszName, Name))
                continue;
            Length = lstrlenA(Info[i].pszData);
            lstrcpynA(Buffer, Info[i].pszData, Size);
        }
        hr = MimeOleGetAllocator(&Allocator);
        ok(hr == S_OK, "MimeOleGetAllocator: 0x%08lx\n", hr);
        IMimeAllocator_FreeParamInfoArray(Allocator, Count, Info, TRUE);
        IMimeAllocator_Release(Allocator);
    }
    IMimeBody_Release(Body);
    return Length;
}

static inline ULONG ReadAll(IStream *Stream, char *Buffer, ULONG Size)
{
    ULONG Total = 0, Read;

    while (Total < Size - 1)
    {
        Read = 0;
        if (FAILED(IStream_Read(Stream, Buffer + Total, Size - 1 - Total, &Read)) || !Read)
            break;
        Total += Read;
    }
    Buffer[Total] = 0;
    return Total;
}
