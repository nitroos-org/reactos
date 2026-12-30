/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the result handle of a RegOpenKeyEx that fails
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <ndk/cmfuncs.h>
#include <ndk/rtlfuncs.h>

#define OLD_VALUE   ((HKEY)(ULONG_PTR)0x63006c)
#define MISSING     "Software\\ApitestRegOpenKeyFailed"

typedef NTSTATUS (NTAPI *PFN_NTOPENKEY)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
typedef NTSTATUS (NTAPI *PFN_NTOPENKEYEX)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, ULONG);

static PFN_NTOPENKEY RealNtOpenKey;
static PFN_NTOPENKEYEX RealNtOpenKeyEx;
static ULONG LayerCalls;

/* A layer over the system call as application virtualization uses it: the caller's variable is
 * written only when the call succeeds */
static NTSTATUS NTAPI LayerNtOpenKey(PHANDLE KeyHandle, ACCESS_MASK Access, POBJECT_ATTRIBUTES Attributes)
{
    HANDLE Handle = NULL;
    NTSTATUS Status = RealNtOpenKey(&Handle, Access, Attributes);

    LayerCalls++;
    if (NT_SUCCESS(Status))
        *KeyHandle = Handle;
    return Status;
}

static NTSTATUS NTAPI LayerNtOpenKeyEx(PHANDLE KeyHandle, ACCESS_MASK Access, POBJECT_ATTRIBUTES Attributes,
                                       ULONG Options)
{
    HANDLE Handle = NULL;
    NTSTATUS Status = RealNtOpenKeyEx(&Handle, Access, Attributes, Options);

    LayerCalls++;
    if (NT_SUCCESS(Status))
        *KeyHandle = Handle;
    return Status;
}

/* Replaces an import of advapi32 in this process and returns the old target */
static PVOID ReplaceImport(PCSTR Name, PVOID Target)
{
    PUCHAR Base = (PUCHAR)GetModuleHandleW(L"advapi32.dll");
    PIMAGE_IMPORT_DESCRIPTOR Import;
    PIMAGE_THUNK_DATA Names, Thunks;
    PVOID Old = NULL;
    ULONG Size;
    DWORD Protect;

    Import = RtlImageDirectoryEntryToData(Base, TRUE, IMAGE_DIRECTORY_ENTRY_IMPORT, &Size);
    for (; Import && Import->Name; Import++)
    {
        if (_stricmp((PCSTR)Base + Import->Name, "ntdll.dll") || !Import->OriginalFirstThunk)
            continue;
        Names = (PIMAGE_THUNK_DATA)(Base + Import->OriginalFirstThunk);
        Thunks = (PIMAGE_THUNK_DATA)(Base + Import->FirstThunk);
        for (; Names->u1.AddressOfData; Names++, Thunks++)
        {
            if (IMAGE_SNAP_BY_ORDINAL(Names->u1.Ordinal) ||
                strcmp((PCSTR)((PIMAGE_IMPORT_BY_NAME)(Base + Names->u1.AddressOfData))->Name, Name))
            {
                continue;
            }
            if (!VirtualProtect(&Thunks->u1.Function, sizeof(PVOID), PAGE_READWRITE, &Protect))
                continue;
            Old = (PVOID)(ULONG_PTR)Thunks->u1.Function;
            Thunks->u1.Function = (ULONG_PTR)Target;
            VirtualProtect(&Thunks->u1.Function, sizeof(PVOID), Protect, &Protect);
        }
    }
    return Old;
}

static void CheckFailedOpens(PCSTR Kind, BOOL Layer)
{
    static const struct { HKEY Root; PCSTR Name; DWORD Options; } Keys[] =
    {
        { HKEY_CURRENT_USER, MISSING, 0 },
        { HKEY_CURRENT_USER, MISSING "\\Subkey", 0 },
        { HKEY_LOCAL_MACHINE, MISSING, 0 },
        { HKEY_LOCAL_MACHINE, MISSING, REG_OPTION_BACKUP_RESTORE },
        { HKEY_USERS, MISSING, 0 },
        { HKEY_CLASSES_ROOT, "ApitestRegOpenKeyFailed", 0 },
        { HKEY_CLASSES_ROOT, "CLSID\\ApitestRegOpenKeyFailed", 0 },
    };
    WCHAR NameW[100];
    HKEY Key, SubKey;
    LONG Error;
    ULONG i;

    for (i = 0; i < _countof(Keys); i++)
    {
        MultiByteToWideChar(CP_ACP, 0, Keys[i].Name, -1, NameW, _countof(NameW));

        Key = OLD_VALUE;
        Error = RegOpenKeyExW(Keys[i].Root, NameW, Keys[i].Options, KEY_READ, &Key);
        ok(Error == ERROR_FILE_NOT_FOUND, "%s [%lu] W: error %ld\n", Kind, i, Error);
        ok(Key == NULL, "%s [%lu] W: key %p\n", Kind, i, Key);

        Key = OLD_VALUE;
        Error = RegOpenKeyExA(Keys[i].Root, Keys[i].Name, Keys[i].Options, KEY_READ, &Key);
        ok(Error == ERROR_FILE_NOT_FOUND, "%s [%lu] A: error %ld\n", Kind, i, Error);
        ok(Key == NULL, "%s [%lu] A: key %p\n", Kind, i, Key);
    }

    /* Both registry views at once: the variable is left as the system call leaves it (no line from Windows) */
    Key = OLD_VALUE;
    Error = RegOpenKeyExW(HKEY_CURRENT_USER, L"" MISSING, 0, KEY_READ | KEY_WOW64_32KEY | KEY_WOW64_64KEY, &Key);
    ok(Error != ERROR_SUCCESS, "%s: error %ld\n", Kind, Error);
    if (Layer)
        ok(Key == OLD_VALUE, "%s: key %p\n", Kind, Key);

    /* The calls that succeed give a key as before, and a missing subkey of it gives NULL */
    Key = OLD_VALUE;
    Error = RegOpenKeyExW(HKEY_CURRENT_USER, L"Software", 0, KEY_READ, &Key);
    ok(Error == ERROR_SUCCESS, "%s: error %ld\n", Kind, Error);
    ok(Key != NULL && Key != OLD_VALUE, "%s: key %p\n", Kind, Key);
    if (Error == ERROR_SUCCESS)
    {
        SubKey = OLD_VALUE;
        Error = RegOpenKeyExW(Key, L"ApitestRegOpenKeyFailed", 0, KEY_READ, &SubKey);
        ok(Error == ERROR_FILE_NOT_FOUND, "%s: error %ld\n", Kind, Error);
        ok(SubKey == NULL, "%s: key %p\n", Kind, SubKey);
        Error = RegCloseKey(Key);
        ok(Error == ERROR_SUCCESS, "%s: error %ld\n", Kind, Error);
    }
}

START_TEST(RegOpenKeyFailed)
{
    PVOID OldOpenKey, OldOpenKeyEx;

    CheckFailedOpens("plain", FALSE);

    RealNtOpenKey = (PFN_NTOPENKEY)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtOpenKey");
    RealNtOpenKeyEx = (PFN_NTOPENKEYEX)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtOpenKeyEx");
    if (!RealNtOpenKey || !RealNtOpenKeyEx)
    {
        skip("No NtOpenKeyEx\n");
        return;
    }
    OldOpenKey = ReplaceImport("NtOpenKey", LayerNtOpenKey);
    OldOpenKeyEx = ReplaceImport("NtOpenKeyEx", LayerNtOpenKeyEx);

    if (OldOpenKey && OldOpenKeyEx)
        CheckFailedOpens("layer", TRUE);
    else
        skip("advapi32 does not import the system calls\n");

    if (OldOpenKey)
        ReplaceImport("NtOpenKey", OldOpenKey);
    if (OldOpenKeyEx)
        ReplaceImport("NtOpenKeyEx", OldOpenKeyEx);
    trace("%lu calls went through the layer\n", LayerCalls);
}
