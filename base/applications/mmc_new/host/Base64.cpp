/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Base64 text for the persisted bytes of a snap-in
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "hostpch.h"

static const WCHAR g_Alphabet[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

HRESULT
Base64Encode(const BYTE *pData, SIZE_T Size, CAtlStringW &Text)
{
    SIZE_T Chars;
    PWSTR pBuffer;

    Text.Empty();

    if (Size == 0)
        return S_OK;

    if (pData == NULL)
        return E_POINTER;

    if (Size > MMC_MAX_PERSIST_BYTES)
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);

    Chars = ((Size + 2) / 3) * 4;
    pBuffer = Text.GetBuffer((int)Chars);
    if (pBuffer == NULL)
        return E_OUTOFMEMORY;

    SIZE_T Out = 0;
    SIZE_T i = 0;
    while (i + 3 <= Size)
    {
        ULONG v = ((ULONG)pData[i] << 16) | ((ULONG)pData[i + 1] << 8) | pData[i + 2];
        pBuffer[Out++] = g_Alphabet[(v >> 18) & 63];
        pBuffer[Out++] = g_Alphabet[(v >> 12) & 63];
        pBuffer[Out++] = g_Alphabet[(v >> 6) & 63];
        pBuffer[Out++] = g_Alphabet[v & 63];
        i += 3;
    }

    if (i < Size)
    {
        ULONG v = (ULONG)pData[i] << 16;
        if (i + 1 < Size)
            v |= (ULONG)pData[i + 1] << 8;

        pBuffer[Out++] = g_Alphabet[(v >> 18) & 63];
        pBuffer[Out++] = g_Alphabet[(v >> 12) & 63];
        pBuffer[Out++] = (i + 1 < Size) ? g_Alphabet[(v >> 6) & 63] : L'=';
        pBuffer[Out++] = L'=';
    }

    Text.ReleaseBuffer((int)Out);
    return S_OK;
}

static int
DecodeChar(WCHAR c)
{
    if (c >= L'A' && c <= L'Z')
        return c - L'A';
    if (c >= L'a' && c <= L'z')
        return c - L'a' + 26;
    if (c >= L'0' && c <= L'9')
        return c - L'0' + 52;
    if (c == L'+')
        return 62;
    if (c == L'/')
        return 63;
    return -1;
}

HRESULT
Base64Decode(PCWSTR pszText, SIZE_T MaxBytes, CByteBuf &Data)
{
    ULONG Quad[4];
    ULONG Count = 0;
    ULONG Pads = 0;
    BOOL Done = FALSE;

    Data.Clear();

    if (pszText == NULL)
        return E_POINTER;

    for (PCWSTR p = pszText; *p != 0; p++)
    {
        WCHAR c = *p;

        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n')
            continue;

        /* Nothing may follow the final pad */
        if (Done)
            return E_INVALIDARG;

        if (c == L'=')
        {
            /* A pad is only valid in position 3 or 4 of a group */
            if (Count < 2)
                return E_INVALIDARG;

            Quad[Count++] = 0;
            Pads++;
        }
        else
        {
            int v = DecodeChar(c);
            if (v < 0 || Pads != 0)
                return E_INVALIDARG;

            Quad[Count++] = (ULONG)v;
        }

        if (Count == 4)
        {
            ULONG v = (Quad[0] << 18) | (Quad[1] << 12) | (Quad[2] << 6) | Quad[3];
            ULONG Bytes = 3 - Pads;

            if (Pads > 2)
                return E_INVALIDARG;

            if (Data.Size() + Bytes > MaxBytes)
                return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);

            if (Bytes >= 1 && !Data.Append((BYTE)(v >> 16)))
                return E_OUTOFMEMORY;
            if (Bytes >= 2 && !Data.Append((BYTE)(v >> 8)))
                return E_OUTOFMEMORY;
            if (Bytes >= 3 && !Data.Append((BYTE)v))
                return E_OUTOFMEMORY;

            if (Pads != 0)
                Done = TRUE;

            Count = 0;
        }
    }

    /* An incomplete group is an error */
    if (Count != 0)
    {
        Data.Clear();
        return E_INVALIDARG;
    }

    return S_OK;
}
