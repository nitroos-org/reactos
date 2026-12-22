/*
 * PROJECT:     ReactOS win32 kernel mode subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Loading of the fonts listed in the registry
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <win32k.h>

#define NDEBUG
#include <debug.h>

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
