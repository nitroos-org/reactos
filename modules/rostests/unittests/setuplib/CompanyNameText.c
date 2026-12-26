/*
 * PROJECT:     ReactOS Setup Library - Unit-tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NtVerQueryText, which reads the company name of an installation's files: only a value of the text type
 *              is taken, and its length counts characters inside its node
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "precomp.h"

#define BUF_SIZE 0x1000

static BYTE *g_Buf;

/* A 32-bit node at Off (4-aligned): header and key with its terminator. Returns the 4-aligned offset after the key */
static SIZE_T
Node(SIZE_T Off, WORD Len, WORD ValLen, WORD Type, PCWSTR Key)
{
    SIZE_T n = wcslen(Key) + 1;

    *(WORD *)(g_Buf + Off) = Len;
    *(WORD *)(g_Buf + Off + 2) = ValLen;
    *(WORD *)(g_Buf + Off + 4) = Type;
    memcpy(g_Buf + Off + 6, Key, n * sizeof(WCHAR));
    return (Off + 6 + n * sizeof(WCHAR) + 3) & ~3;
}

/* VS_VERSION_INFO { CompanyName (Type, ValLen) = Text }, the node ending right after Bytes bytes of Text, the
   block ending with it; returns the block size and the value's offset */
static SIZE_T
Block(WORD Type, WORD ValLen, PCWSTR Text, SIZE_T Bytes, SIZE_T *pValue)
{
    SIZE_T root, node, off;

    memset(g_Buf, 0x41, BUF_SIZE);  /* the bytes after the block are not zero: a read past it finds no terminator */
    root = 0;
    off = Node(root, 0, 0, 0, L"VS_VERSION_INFO");
    node = off;
    off = Node(node, 0, ValLen, Type, L"CompanyName");
    *pValue = off;
    memcpy(g_Buf + off, Text, Bytes);
    off += Bytes;
    *(WORD *)(g_Buf + node) = (WORD)(off - node);
    *(WORD *)(g_Buf + root) = (WORD)(off - root);
    return off;
}

START_TEST(CompanyNameText)
{
    NTSTATUS Status;
    SIZE_T size, value;
    PCWSTR Text;
    PVOID p;
    UINT len;

    g_Buf = HeapAlloc(GetProcessHeap(), 0, BUF_SIZE);
    if (!g_Buf)
    {
        skip("out of memory\n");
        return;
    }

    /* a text: found, its characters */
    size = Block(1, 6, L"Nitro", 6 * sizeof(WCHAR), &value);
    Text = (PCWSTR)1; len = 0xdead;
    Status = NtVerQueryText(g_Buf, (ULONG)size, L"\\CompanyName", &Text, &len);
    ok(Status == STATUS_SUCCESS && (BYTE *)Text == g_Buf + value && len == 6 && !wcscmp(Text, L"Nitro"),
       "text: status 0x%08lx, value at +%Id, len %u\n", Status, (BYTE *)Text - g_Buf, len);

    /* a text whose length states its 12 bytes: the 6 characters left in the node */
    size = Block(1, 12, L"Nitro", 6 * sizeof(WCHAR), &value);
    Text = (PCWSTR)1; len = 0xdead;
    Status = NtVerQueryText(g_Buf, (ULONG)size, L"\\CompanyName", &Text, &len);
    ok(Status == STATUS_SUCCESS && (BYTE *)Text == g_Buf + value && len == 6,
       "bytes stated: status 0x%08lx, value at +%Id, len %u\n", Status, (BYTE *)Text - g_Buf, len);

    /* the same value of the binary type: its length counts bytes (12), and as characters it would reach 12 bytes past
       the node and the block. NtVerQueryValue returns it with its byte count; NtVerQueryText does not take it */
    size = Block(0, 12, L"Nitro", 6 * sizeof(WCHAR), &value);
    p = NULL; len = 0xdead;
    Status = NtVerQueryValue(g_Buf, (ULONG)size, L"\\CompanyName", &p, &len);
    ok(Status == STATUS_SUCCESS && (BYTE *)p == g_Buf + value && len == 12,
       "binary, any value: status 0x%08lx, value at +%Id, len %u\n", Status, (BYTE *)p - g_Buf, len);
    Text = (PCWSTR)1; len = 0xdead;
    Status = NtVerQueryText(g_Buf, (ULONG)size, L"\\CompanyName", &Text, &len);
    ok(Status == STATUS_RESOURCE_TYPE_NOT_FOUND && !Text && !len, "binary: status 0x%08lx, len %u\n", Status, len);

    /* an empty text: success, NULL and 0 */
    size = Block(1, 0, L"", 0, &value);
    Text = (PCWSTR)1; len = 0xdead;
    Status = NtVerQueryText(g_Buf, (ULONG)size, L"\\CompanyName", &Text, &len);
    ok(Status == STATUS_SUCCESS && !Text && !len, "empty: status 0x%08lx, len %u\n", Status, len);

    /* not there, and a NULL block */
    size = Block(1, 6, L"Nitro", 6 * sizeof(WCHAR), &value);
    Text = (PCWSTR)1; len = 0xdead;
    Status = NtVerQueryText(g_Buf, (ULONG)size, L"\\ProductName", &Text, &len);
    ok(Status == STATUS_RESOURCE_TYPE_NOT_FOUND && !Text && !len, "missing: status 0x%08lx, len %u\n", Status, len);
    Text = (PCWSTR)1; len = 0xdead;
    ok(NtVerQueryText(NULL, 0, L"\\CompanyName", &Text, &len) == STATUS_INVALID_PARAMETER && !Text && !len,
       "NULL block\n");

    HeapFree(GetProcessHeap(), 0, g_Buf);
}
