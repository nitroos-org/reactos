/* The object type index of a handle in the system handle lists (class 16 SystemHandleInformation and
 * class 64 SystemExtendedHandleInformation) is the index of the object's type, the same number that
 * NtQueryObject reports as TypeIndex for that type (ObjectTypeInformation for the handle, and the entry of
 * the type in ObjectTypesInformation). Windows 10 22H2 measured for File, Process, Thread, Event, Mutant,
 * Semaphore, Section, Key, Token and Timer, 64-bit and 32-bit callers: the four numbers agree for every
 * handle. The numbering itself differs between builds, so the test compares only the four numbers with each
 * other and that different types have different numbers.
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#include "precomp.h"
#include <winreg.h>

#define MAX_HANDLES 4

static PUCHAR QueryTable(ULONG Class)
{
    ULONG Size = 0x10000, Length, Retries;
    PUCHAR Buffer;
    NTSTATUS Status;

    for (Retries = 0; Retries < 16; Retries++)
    {
        Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Buffer) return NULL;
        Status = NtQuerySystemInformation(Class, Buffer, Size, &Length);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
        {
            ok_ntstatus(Status, STATUS_SUCCESS);
            return Buffer;
        }
        HeapFree(GetProcessHeap(), 0, Buffer);
        Size = max(Size * 2, Length + 0x10000);
    }
    return NULL;
}

static LONG IndexInOldList(SYSTEM_HANDLE_INFORMATION *List, ULONG Pid, HANDLE Handle)
{
    ULONG i;

    for (i = 0; i < List->NumberOfHandles; i++)
    {
        if (List->Handles[i].UniqueProcessId == Pid &&
            List->Handles[i].HandleValue == ((ULONG_PTR)Handle & 0xFFFF))
            return List->Handles[i].ObjectTypeIndex;
    }
    return -1;
}

static LONG IndexInExList(SYSTEM_HANDLE_INFORMATION_EX *List, ULONG Pid, HANDLE Handle)
{
    ULONG_PTR i;

    for (i = 0; i < List->NumberOfHandles; i++)
    {
        if (List->Handles[i].UniqueProcessId == Pid &&
            List->Handles[i].HandleValue == (ULONG_PTR)Handle)
            return List->Handles[i].ObjectTypeIndex;
    }
    return -1;
}

/* The TypeIndex of the entry with this name in ObjectTypesInformation, or -1 */
static LONG IndexInTypes(PUCHAR Types, ULONG Length, const UNICODE_STRING *Name)
{
    ULONG Count, i;
    PUCHAR Entry = Types + ALIGN_UP(sizeof(ULONG), ULONG_PTR);

    Count = *(PULONG)Types;
    for (i = 0; i < Count; i++)
    {
        OBJECT_TYPE_INFORMATION *Type = (OBJECT_TYPE_INFORMATION *)Entry;

        if ((ULONG)(Entry - Types) + sizeof(*Type) > Length) return -1;
        if (Type->TypeName.Length == Name->Length &&
            !memcmp(Type->TypeName.Buffer, Name->Buffer, Name->Length))
            return Type->TypeIndex;
        Entry += sizeof(*Type) + ALIGN_UP(Type->TypeName.MaximumLength, ULONG_PTR);
    }
    return -1;
}

START_TEST(NtQuerySystemHandleTypeIndex)
{
    static const WCHAR *Names[MAX_HANDLES] = { L"File", L"Process", L"Event", L"Key" };
    HANDLE Handles[MAX_HANDLES] = { NULL };
    LONG Index[MAX_HANDLES] = { -1, -2, -3, -4 };
    WCHAR Self[MAX_PATH];
    SYSTEM_HANDLE_INFORMATION *Old;
    SYSTEM_HANDLE_INFORMATION_EX *Ex;
    PUCHAR Types;
    ULONG TypesLength = 0x10000, Length, Pid = GetCurrentProcessId(), i, j;
    HKEY Key = NULL;
    NTSTATUS Status;

    GetModuleFileNameW(NULL, Self, RTL_NUMBER_OF(Self));
    Handles[0] = CreateFileW(Self, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    Handles[1] = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Pid);
    Handles[2] = CreateEventW(NULL, TRUE, FALSE, NULL);
    ok_hex(RegOpenKeyExW(HKEY_CURRENT_USER, L"Software", 0, KEY_READ, &Key), ERROR_SUCCESS);
    Handles[3] = (HANDLE)Key;
    for (i = 0; i < MAX_HANDLES; i++)
        ok(Handles[i] != NULL && Handles[i] != INVALID_HANDLE_VALUE, "%ls handle not opened\n", Names[i]);

    Old = (SYSTEM_HANDLE_INFORMATION *)QueryTable(SystemHandleInformation);
    Ex = (SYSTEM_HANDLE_INFORMATION_EX *)QueryTable(SystemExtendedHandleInformation);
    Types = HeapAlloc(GetProcessHeap(), 0, TypesLength);
    for (;;)
    {
        Length = 0;
        Status = NtQueryObject(NULL, ObjectTypesInformation, Types, TypesLength, &Length);
        if (Status != STATUS_INFO_LENGTH_MISMATCH) break;
        HeapFree(GetProcessHeap(), 0, Types);
        TypesLength = max(TypesLength * 2, Length + 0x1000);
        Types = HeapAlloc(GetProcessHeap(), 0, TypesLength);
    }
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!Old || !Ex || !Types || Status != STATUS_SUCCESS)
    {
        skip("handle lists or types not available\n");
        goto Done;
    }

    for (i = 0; i < MAX_HANDLES; i++)
    {
        BYTE Buffer[512];
        OBJECT_TYPE_INFORMATION *Info = (OBJECT_TYPE_INFORMATION *)Buffer;
        LONG InOld, InEx, InTypes;

        if (!Handles[i] || Handles[i] == INVALID_HANDLE_VALUE) continue;
        RtlZeroMemory(Buffer, sizeof(Buffer));
        Status = NtQueryObject(Handles[i], ObjectTypeInformation, Buffer, sizeof(Buffer), &Length);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (Status != STATUS_SUCCESS) continue;
        ok(Info->TypeName.Length == wcslen(Names[i]) * sizeof(WCHAR) &&
           !wcsncmp(Info->TypeName.Buffer, Names[i], Info->TypeName.Length / sizeof(WCHAR)),
           "type name of handle %lu is %wZ, expected %ls\n", i, &Info->TypeName, Names[i]);

        InOld = IndexInOldList(Old, Pid, Handles[i]);
        InEx = IndexInExList(Ex, Pid, Handles[i]);
        InTypes = IndexInTypes(Types, TypesLength, &Info->TypeName);
        Index[i] = Info->TypeIndex;
        trace("%ls: class 16 %ld, class 64 %ld, ObjectTypeInformation %u, ObjectTypesInformation %ld\n",
              Names[i], InOld, InEx, Info->TypeIndex, InTypes);
        ok(Info->TypeIndex != 0, "%ls: TypeIndex is 0\n", Names[i]);
        ok(InOld == (LONG)Info->TypeIndex, "%ls: class 16 reports %ld, ObjectTypeInformation %u\n",
           Names[i], InOld, Info->TypeIndex);
        ok(InEx == (LONG)Info->TypeIndex, "%ls: class 64 reports %ld, ObjectTypeInformation %u\n",
           Names[i], InEx, Info->TypeIndex);
        ok(InTypes == (LONG)Info->TypeIndex, "%ls: ObjectTypesInformation reports %ld, ObjectTypeInformation %u\n",
           Names[i], InTypes, Info->TypeIndex);
    }
    for (i = 0; i < MAX_HANDLES; i++)
        for (j = i + 1; j < MAX_HANDLES; j++)
            ok(Index[i] != Index[j], "%ls and %ls have the same index %ld\n", Names[i], Names[j], Index[i]);

Done:
    if (Old) HeapFree(GetProcessHeap(), 0, Old);
    if (Ex) HeapFree(GetProcessHeap(), 0, Ex);
    if (Types) HeapFree(GetProcessHeap(), 0, Types);
    for (i = 0; i < MAX_HANDLES - 1; i++)
        if (Handles[i] && Handles[i] != INVALID_HANDLE_VALUE) CloseHandle(Handles[i]);
    if (Key) RegCloseKey(Key);
}
