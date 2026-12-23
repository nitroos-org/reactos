/*
 * PROJECT:     ReactOS win32 kernel mode subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Loading of the fonts and the font substitutes listed in the registry
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <win32k.h>
#include FT_GLYPH_H
#include "font.h"

#define NDEBUG
#include <debug.h>

/* The longest name a font substitute can have, with ",charset" and the terminator. A font is asked
 * for by a name of less than LF_FACESIZE characters. */
#define MAX_FONTSUBST_NAME  LF_FULLFACESIZE

/*
 * Reads the font file named by one value of the Fonts key. The data comes from whoever can
 * write the key: nothing about its type, its length or its termination is taken for granted.
 *
 * The title (the name of the value) can be of any length and is not needed, so it is not read.
 * A path has less than MAX_PATH characters, so no more than that of the data is read: a file
 * name that ends within them is good whatever follows it, one that does not is too long.
 */
static NTSTATUS
IntQueryFontFileInRegistry(
    _In_ HANDLE KeyHandle,
    _In_ ULONG Index,
    _Out_writes_bytes_(cbPath) PWSTR pszPath,
    _In_ SIZE_T cbPath,
    _Out_ PDWORD pdwFlags)
{
    NTSTATUS Status;
    ULONG ResultLength, cch, cchMax;
    PWCHAR pchFile;
    union
    {
        KEY_VALUE_PARTIAL_INFORMATION Info;
        UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + MAX_PATH * sizeof(WCHAR)];
    } Value;

    /* STATUS_BUFFER_OVERFLOW: the buffer is filled with the start of the data */
    Status = ZwEnumerateValueKey(KeyHandle, Index, KeyValuePartialInformation,
                                 &Value, sizeof(Value.Buffer), &ResultLength);
    if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_OVERFLOW)
        return Status;

    if (Value.Info.Type != REG_SZ && Value.Info.Type != REG_EXPAND_SZ)
        return STATUS_OBJECT_TYPE_MISMATCH;

    /* The terminator can be missing */
    pchFile = (PWCHAR)Value.Info.Data;
    cchMax = min(Value.Info.DataLength / sizeof(WCHAR), MAX_PATH);
    for (cch = 0; cch < cchMax && pchFile[cch] != UNICODE_NULL; ++cch)
        ;
    if (cch == 0)
        return STATUS_OBJECT_NAME_INVALID;
    if (cch == MAX_PATH)
        return STATUS_NAME_TOO_LONG;
    pchFile[cch] = UNICODE_NULL;

    if (PathIsRelativeW(pchFile))
    {
        *pdwFlags = 0;
        return RtlStringCbPrintfW(pszPath, cbPath, L"\\SystemRoot\\Fonts\\%s", pchFile);
    }

    *pdwFlags = AFRX_ALTERNATIVE_PATH | AFRX_DOS_DEVICE_PATH;
    return RtlStringCbCopyW(pszPath, cbPath, pchFile);
}

/* Loads the fonts listed in the registry. A value that cannot be used is skipped, the others load. */
BOOL FASTCALL
IntLoadFontsInRegistry(VOID)
{
    NTSTATUS Status;
    HANDLE KeyHandle;
    OBJECT_ATTRIBUTES ObjectAttributes;
    KEY_FULL_INFORMATION KeyFullInfo;
    ULONG i, Length;
    UNICODE_STRING FileNameW;
    WCHAR szPath[MAX_PATH];
    INT nFontCount = 0;
    DWORD dwFlags;

    /* open registry key */
    InitializeObjectAttributes(&ObjectAttributes, &g_FontRegPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    Status = ZwOpenKey(&KeyHandle, KEY_READ, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("ZwOpenKey failed: 0x%08X\n", Status);
        return FALSE;   /* failure */
    }

    /* query count of values; the class name of the key does not have to fit */
    Status = ZwQueryKey(KeyHandle, KeyFullInformation,
                        &KeyFullInfo, sizeof(KeyFullInfo), &Length);
    if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_OVERFLOW)
    {
        DPRINT1("ZwQueryKey failed: 0x%08X\n", Status);
        ZwClose(KeyHandle);
        return FALSE;   /* failure */
    }

    /* for each value */
    for (i = 0; i < KeyFullInfo.Values; ++i)
    {
        Status = IntQueryFontFileInRegistry(KeyHandle, i, szPath, sizeof(szPath), &dwFlags);
        if (Status == STATUS_NO_MORE_ENTRIES)
            break;
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Value %lu of the Fonts key is skipped: 0x%08X\n", i, Status);
            continue;
        }

        /* Load font(s) without writing registry */
        RtlInitUnicodeString(&FileNameW, szPath);
        nFontCount += IntGdiAddFontResourceEx(&FileNameW, 1, 0, dwFlags);
    }

    /* close now */
    ZwClose(KeyHandle);

    return (KeyFullInfo.Values != 0 && nFontCount != 0);
}

/*
 * Copies a font name of the registry, terminated or not, without the charset number that can
 * follow a comma. pchName is not trusted: only cch characters of it are looked at.
 */
static NTSTATUS
IntGetFontSubstName(
    _In_reads_(cch) PCWSTR pchName,
    _In_ ULONG cch,
    _Out_writes_(MAX_FONTSUBST_NAME) PWSTR pszName,
    _Out_ PBYTE pCharSet)
{
    ULONG i;
    PWCHAR pchComma;

    for (i = 0; i < cch && pchName[i] != UNICODE_NULL; ++i)
    {
        if (i == MAX_FONTSUBST_NAME - 1)
            return STATUS_NAME_TOO_LONG;
        pszName[i] = pchName[i];
    }
    pszName[i] = UNICODE_NULL;

    *pCharSet = DEFAULT_CHARSET;
    pchComma = wcsrchr(pszName, L',');
    if (pchComma)
    {
        *pchComma = UNICODE_NULL;
        *pCharSet = (BYTE)_wtoi(pchComma + 1);
    }

    return pszName[0] ? STATUS_SUCCESS : STATUS_OBJECT_NAME_INVALID;
}

/* Reads one value of the FontSubstitutes key. Nothing about it is taken for granted. */
static NTSTATUS
IntQueryFontSubst(
    _In_ HANDLE KeyHandle,
    _In_ ULONG Index,
    _Out_writes_(MAX_FONTSUBST_NAME) PWSTR pszFrom,
    _Out_writes_(MAX_FONTSUBST_NAME) PWSTR pszTo,
    _Out_writes_(FONTSUBST_FROM_AND_TO) PBYTE CharSets)
{
    NTSTATUS Status;
    ULONG ResultLength, cchName, cbData, i;
    union
    {
        KEY_VALUE_FULL_INFORMATION Info;
        /* The name and the start of the data, which can be aligned to 8 bytes */
        UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_FULL_INFORMATION, Name) +
                     2 * MAX_FONTSUBST_NAME * sizeof(WCHAR) + sizeof(ULONGLONG)];
    } Value;

    /* STATUS_BUFFER_OVERFLOW: the buffer is filled with the start of what there is */
    Status = ZwEnumerateValueKey(KeyHandle, Index, KeyValueFullInformation,
                                 &Value, sizeof(Value.Buffer), &ResultLength);
    if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_OVERFLOW)
        return Status;

    if (Value.Info.Type != REG_SZ && Value.Info.Type != REG_EXPAND_SZ)
        return STATUS_OBJECT_TYPE_MISMATCH;

    /* Nobody can ask for a name with a NUL character in it */
    cchName = Value.Info.NameLength / sizeof(WCHAR);
    if (cchName >= MAX_FONTSUBST_NAME)
        return STATUS_NAME_TOO_LONG;
    for (i = 0; i < cchName; ++i)
    {
        if (Value.Info.Name[i] == UNICODE_NULL)
            return STATUS_OBJECT_NAME_INVALID;
    }
    Status = IntGetFontSubstName(Value.Info.Name, cchName, pszFrom, &CharSets[FONTSUBST_FROM]);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Without data the offset is not valid */
    if (Value.Info.DataLength < sizeof(WCHAR))
        return STATUS_OBJECT_NAME_INVALID;
    if (Value.Info.DataOffset >= sizeof(Value.Buffer))
        return STATUS_INVALID_PARAMETER;
    cbData = min(Value.Info.DataLength, sizeof(Value.Buffer) - Value.Info.DataOffset);
    return IntGetFontSubstName((PCWSTR)&Value.Buffer[Value.Info.DataOffset], cbData / sizeof(WCHAR),
                               pszTo, &CharSets[FONTSUBST_TO]);
}

/* Adds a font substitute to the list */
static NTSTATUS
IntAddFontSubst(
    _Inout_ PLIST_ENTRY pHead,
    _In_ PCWSTR pszFrom,
    _In_ PCWSTR pszTo,
    _In_reads_(FONTSUBST_FROM_AND_TO) const BYTE *CharSets)
{
    PFONTSUBST_ENTRY pEntry;

    pEntry = ExAllocatePoolWithTag(PagedPool, sizeof(FONTSUBST_ENTRY), TAG_FONT);
    if (!pEntry)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (!RtlCreateUnicodeString(&pEntry->FontNames[FONTSUBST_FROM], pszFrom))
    {
        ExFreePoolWithTag(pEntry, TAG_FONT);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!RtlCreateUnicodeString(&pEntry->FontNames[FONTSUBST_TO], pszTo))
    {
        RtlFreeUnicodeString(&pEntry->FontNames[FONTSUBST_FROM]);
        ExFreePoolWithTag(pEntry, TAG_FONT);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    pEntry->CharSets[FONTSUBST_FROM] = CharSets[FONTSUBST_FROM];
    pEntry->CharSets[FONTSUBST_TO] = CharSets[FONTSUBST_TO];
    InsertTailList(pHead, &pEntry->ListEntry);
    return STATUS_SUCCESS;
}

/* Loads the list of font substitutes. A value that cannot be used is skipped, the others are loaded. */
BOOL FASTCALL
IntLoadFontSubstList(PLIST_ENTRY pHead)
{
    NTSTATUS Status;
    HANDLE KeyHandle;
    OBJECT_ATTRIBUTES ObjectAttributes;
    KEY_FULL_INFORMATION KeyFullInfo;
    ULONG i, Length;
    WCHAR szFrom[MAX_FONTSUBST_NAME], szTo[MAX_FONTSUBST_NAME];
    UNICODE_STRING FromW, ToW;
    BYTE CharSets[FONTSUBST_FROM_AND_TO];

    /* open registry key */
    InitializeObjectAttributes(&ObjectAttributes, &g_FontSubstRegPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    Status = ZwOpenKey(&KeyHandle, KEY_READ, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
    {
        DPRINT("ZwOpenKey failed: 0x%08X\n", Status);
        return FALSE;   /* failure */
    }

    /* query count of values; the class name of the key does not have to fit */
    Status = ZwQueryKey(KeyHandle, KeyFullInformation,
                        &KeyFullInfo, sizeof(KeyFullInfo), &Length);
    if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_OVERFLOW)
    {
        DPRINT1("ZwQueryKey failed: 0x%08X\n", Status);
        ZwClose(KeyHandle);
        return FALSE;   /* failure */
    }

    /* for each value */
    for (i = 0; i < KeyFullInfo.Values; ++i)
    {
        Status = IntQueryFontSubst(KeyHandle, i, szFrom, szTo, CharSets);
        if (Status == STATUS_NO_MORE_ENTRIES)
            break;

        if (NT_SUCCESS(Status))
        {
            /* A font that is its own substitute needs no entry */
            RtlInitUnicodeString(&FromW, szFrom);
            RtlInitUnicodeString(&ToW, szTo);
            if (CharSets[FONTSUBST_FROM] == CharSets[FONTSUBST_TO] &&
                RtlEqualUnicodeString(&FromW, &ToW, TRUE))
            {
                continue;
            }
            Status = IntAddFontSubst(pHead, szFrom, szTo, CharSets);
        }
        if (!NT_SUCCESS(Status))
            DPRINT1("Value %lu of the FontSubstitutes key is skipped: 0x%08X\n", i, Status);
    }

    /* close now */
    ZwClose(KeyHandle);

    return TRUE;
}
