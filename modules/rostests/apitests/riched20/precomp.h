/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Common helpers of the RTF reader tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

#define COBJMACROS
#include <apitest.h>
#include <objbase.h>
#include <ole2.h>
#include <richedit.h>
#include <richole.h>
#include <stdio.h>
#include <stdlib.h>

/* A growing text buffer */
typedef struct _RTFTEXT
{
    char *Data;
    ULONG Length;
    ULONG Size;
    ULONG Position;
} RTFTEXT;

static inline void Append(RTFTEXT *Text, const char *String)
{
    ULONG Length = (ULONG)strlen(String);

    if (Text->Length + Length + 1 > Text->Size)
    {
        Text->Size = (Text->Length + Length + 1) * 2;
        Text->Data = realloc(Text->Data, Text->Size);
    }
    memcpy(Text->Data + Text->Length, String, Length + 1);
    Text->Length += Length;
}

static inline void AppendRepeated(RTFTEXT *Text, char Character, ULONG Count)
{
    char *String = malloc(Count + 1);

    memset(String, Character, Count);
    String[Count] = 0;
    Append(Text, String);
    free(String);
}

static inline void AppendHex(RTFTEXT *Text, const void *Data, ULONG Size)
{
    const BYTE *Bytes = Data;
    char Hex[3];
    ULONG i;

    for (i = 0; i < Size; i++)
    {
        sprintf(Hex, "%02x", Bytes[i]);
        Append(Text, Hex);
    }
}

static DWORD CALLBACK ReadCallback(DWORD_PTR Cookie, LPBYTE Buffer, LONG Size, LONG *Read)
{
    RTFTEXT *Text = (RTFTEXT *)Cookie;

    *Read = min((ULONG)Size, Text->Length - Text->Position);
    memcpy(Buffer, Text->Data + Text->Position, *Read);
    Text->Position += *Read;
    return 0;
}

static inline HWND CreateControl(void)
{
    static HMODULE Module;
    HWND Window;

    if (!Module)
        Module = LoadLibraryW(L"riched20.dll");
    ok(Module != NULL, "riched20.dll is not there\n");
    Window = CreateWindowW(L"RichEdit20W", NULL, ES_MULTILINE | WS_POPUP, 0, 0, 400, 200,
                           NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(Window != NULL, "CreateWindow: %lu\n", GetLastError());
    return Window;
}

/* Reads the RTF text into the control, frees it and returns the error of the stream */
static inline DWORD StreamIn(HWND Window, RTFTEXT *Text)
{
    EDITSTREAM Stream = { (DWORD_PTR)Text, 0, ReadCallback };

    SendMessageW(Window, EM_STREAMIN, SF_RTF, (LPARAM)&Stream);
    ok(HeapValidate(GetProcessHeap(), 0, NULL), "The heap is damaged after EM_STREAMIN\n");
    free(Text->Data);
    memset(Text, 0, sizeof(*Text));
    return Stream.dwError;
}

#define CheckText(Window, Expected, Name, Count) CheckText_(__LINE__, Window, Expected, Name, Count)
static inline void CheckText_(int Line, HWND Window, const char *Expected, const char *Name, ULONG Count)
{
    char Buffer[256] = "";

    SendMessageA(Window, WM_GETTEXT, sizeof(Buffer), (LPARAM)Buffer);
    ok_(__FILE__, Line)(!strcmp(Buffer, Expected), "%s, %lu: the text is '%s', expected '%s'\n",
                        Name, Count, Buffer, Expected);
}

static inline void GetFormat(HWND Window, LONG Position, CHARFORMAT2W *Format)
{
    CHARRANGE Range = { Position, Position + 1 };

    SendMessageW(Window, EM_EXSETSEL, 0, (LPARAM)&Range);
    memset(Format, 0, sizeof(*Format));
    Format->cbSize = sizeof(*Format);
    SendMessageW(Window, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)Format);
}

static inline LONG CountObjects(HWND Window)
{
    IRichEditOle *Ole = NULL;
    LONG Count;

    SendMessageW(Window, EM_GETOLEINTERFACE, 0, (LPARAM)&Ole);
    ok(Ole != NULL, "No IRichEditOle\n");
    if (!Ole)
        return -1;
    Count = IRichEditOle_GetObjectCount(Ole);
    IRichEditOle_Release(Ole);
    return Count;
}

/* An unknown control word of Count letters */
static inline void TestControlWord(HWND Window, ULONG Count)
{
    RTFTEXT Text = { 0 };

    Append(&Text, "{\\rtf1\\ansi before \\");
    AppendRepeated(&Text, 'q', Count);
    Append(&Text, "5 after}");
    StreamIn(Window, &Text);
    CheckText(Window, "before after", "Control word", Count);
}

/* A control word with a parameter of Count digits */
static inline void TestParameter(HWND Window, ULONG Count, BOOL Negative)
{
    RTFTEXT Text = { 0 };

    Append(&Text, Negative ? "{\\rtf1\\ansi before \\qqq-" : "{\\rtf1\\ansi before \\qqq");
    AppendRepeated(&Text, '9', Count);
    Append(&Text, " after}");
    StreamIn(Window, &Text);
    CheckText(Window, "before after", "Parameter", Count);
}

static inline void TestFontName(HWND Window, ULONG Count)
{
    RTFTEXT Text = { 0 };
    CHARFORMAT2W Format;
    WCHAR Expected[LF_FACESIZE];
    ULONG i;

    Append(&Text, "{\\rtf1\\ansi{\\fonttbl{\\f0\\fnil ");
    AppendRepeated(&Text, 'N', Count);
    Append(&Text, ";}{\\f1\\fnil Arial;}}\\f0 one\\f1 two}");
    StreamIn(Window, &Text);
    CheckText(Window, "onetwo", "Font name", Count);

    for (i = 0; i < min(Count, LF_FACESIZE - 1); i++)
        Expected[i] = 'N';
    Expected[i] = 0;
    GetFormat(Window, 0, &Format);
    ok(!lstrcmpW(Format.szFaceName, Expected), "Font name, %lu: %S\n", Count, Format.szFaceName);
    GetFormat(Window, 3, &Format);
    ok(!lstrcmpW(Format.szFaceName, L"Arial"), "Font after a name of %lu: %S\n", Count, Format.szFaceName);
}

static inline void TestStyleName(HWND Window, ULONG Count)
{
    RTFTEXT Text = { 0 };

    Append(&Text, "{\\rtf1\\ansi{\\stylesheet{\\s0 ");
    AppendRepeated(&Text, 'N', Count);
    Append(&Text, ";}{\\s1\\b Second;}}\\s1 text}");
    StreamIn(Window, &Text);
    CheckText(Window, "text", "Style name", Count);
}

/* Groups inside each other, bold on every second level: each one gets its format back */
static inline void TestGroups(HWND Window, ULONG Count)
{
    RTFTEXT Text = { 0 };
    CHARFORMAT2W Format;
    ULONG i, Wrong = 0;
    LONG Length;

    Append(&Text, "{\\rtf1\\ansi\\b0 ");
    for (i = 1; i <= Count; i++)
        Append(&Text, (i & 1) ? "{\\b x" : "{\\b0 x");
    for (i = 1; i <= Count; i++)
        Append(&Text, "y}");
    Append(&Text, "z}");
    ok(StreamIn(Window, &Text) == 0, "Groups, %lu: the stream has an error\n", Count);

    Length = (LONG)SendMessageW(Window, WM_GETTEXTLENGTH, 0, 0);
    ok(Length == (LONG)(2 * Count + 1), "Groups, %lu: the text has %ld characters\n", Count, Length);
    for (i = 1; i <= Count; i++)
    {
        /* the y of level i */
        GetFormat(Window, 2 * Count - i, &Format);
        if (!(Format.dwEffects & CFE_BOLD) != !(i & 1))
            Wrong++;
    }
    ok(Wrong == 0, "Groups, %lu: %lu levels have the wrong format\n", Count, Wrong);
    GetFormat(Window, 2 * Count, &Format);
    ok(!(Format.dwEffects & CFE_BOLD), "Groups, %lu: the text behind them is bold\n", Count);
}

typedef struct _SMALLDIB
{
    BITMAPINFOHEADER Header;
    DWORD Bits[5]; /* the last one does not belong to the picture */
} SMALLDIB;

static inline void InitDib(SMALLDIB *Dib)
{
    memset(Dib, 0, sizeof(*Dib));
    Dib->Header.biSize = sizeof(Dib->Header);
    Dib->Header.biWidth = 2;
    Dib->Header.biHeight = 2;
    Dib->Header.biPlanes = 1;
    Dib->Header.biBitCount = 32;
    Dib->Bits[0] = 0xff0000;
    Dib->Bits[1] = 0x00ff00;
    Dib->Bits[2] = 0x0000ff;
    Dib->Bits[3] = 0xffffff;
}

static inline void StreamPicture(HWND Window, const SMALLDIB *Dib, ULONG Size)
{
    RTFTEXT Text = { 0 };

    Append(&Text, "{\\rtf1\\ansi {\\pict\\dibitmap0\\picw2\\pich2\\picwgoal300\\pichgoal300 ");
    AppendHex(&Text, Dib, Size);
    Append(&Text, "}after}");
    StreamIn(Window, &Text);
}
