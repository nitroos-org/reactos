/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Opening the Perflib language keys with NtOpenKey: the open answers STATUS_PREDEFINED_HANDLE, the handle is
 *              refused by the other registry calls, and the keys next to them are not touched
 *
 * Windows Server 2022 answers the open of Perflib\009 and Perflib\CurrentLanguage with STATUS_PREDEFINED_HANDLE and
 * STATUS_INVALID_HANDLE for the calls on the handle (advapi32 winetest test_perflib_key).
 */

#include "precomp.h"

#define PERFLIB L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Perflib"

static NTSTATUS OpenKey(PCWSTR Path, ACCESS_MASK Access, PHANDLE Handle)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    *Handle = NULL;
    return NtOpenKey(Handle, Access, &Attributes);
}

static void TestLanguageKey(PCWSTR Path)
{
    HANDLE Handle;
    NTSTATUS Status;
    UCHAR Buffer[256];
    ULONG Length;

    Status = OpenKey(Path, KEY_READ, &Handle);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        skip("%S is not there\n", Path);
        return;
    }
    ok_ntstatus(Status, STATUS_PREDEFINED_HANDLE);
    if (!Handle)
        return;

    Status = NtQueryKey(Handle, KeyBasicInformation, Buffer, sizeof(Buffer), &Length);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);
    Status = NtEnumerateKey(Handle, 0, KeyBasicInformation, Buffer, sizeof(Buffer), &Length);
    ok_ntstatus(Status, STATUS_INVALID_HANDLE);
    Status = NtClose(Handle);
    ok_ntstatus(Status, STATUS_SUCCESS);
}

START_TEST(PerflibTextKeyOpen)
{
    HANDLE Handle;
    NTSTATUS Status;
    UCHAR Buffer[256];
    ULONG Length;
    UINT i;

    TestLanguageKey(PERFLIB L"\\009");
    TestLanguageKey(PERFLIB L"\\CurrentLanguage");

    /* The key above them and other keys are ordinary, many times (the flag is not left on the wrong key) */
    for (i = 0; i < 20; i++)
    {
        Status = OpenKey(PERFLIB, KEY_READ, &Handle);
        if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
        {
            skip("Perflib is not there\n");
            return;
        }
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (!Handle)
            return;
        Status = NtQueryKey(Handle, KeyBasicInformation, Buffer, sizeof(Buffer), &Length);
        ok_ntstatus(Status, STATUS_SUCCESS);
        NtClose(Handle);

        Status = OpenKey(L"\\Registry\\Machine\\Software\\Microsoft", KEY_READ, &Handle);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (Handle)
        {
            Status = NtQueryKey(Handle, KeyBasicInformation, Buffer, sizeof(Buffer), &Length);
            ok_ntstatus(Status, STATUS_SUCCESS);
            NtClose(Handle);
        }
    }

    /* A bad handle pointer fails as before and leaves no handle */
    {
        UNICODE_STRING Name;
        OBJECT_ATTRIBUTES Attributes;

        RtlInitUnicodeString(&Name, PERFLIB L"\\009");
        InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtOpenKey((PHANDLE)(ULONG_PTR)0x10, KEY_READ, &Attributes);
        ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
    }
}
