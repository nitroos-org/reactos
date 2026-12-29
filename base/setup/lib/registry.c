/*
 *  ReactOS kernel
 *  Copyright (C) 2003 ReactOS Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Setup Library
 * FILE:            base/setup/lib/registry.c
 * PURPOSE:         Registry creation functions
 * PROGRAMMERS:     ...
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"
#include "filesup.h"
#include "infsupp.h"
#include "regutil.h"

#include "registry.h"
#include <reactos/regacl_sd.h>

#define NDEBUG
#include <debug.h>


// #ifdef __REACTOS__
#if 1 // FIXME: Disable if setupapi.h is included in the code...
#define FLG_ADDREG_BINVALUETYPE           0x00000001
#define FLG_ADDREG_NOCLOBBER              0x00000002
#define FLG_ADDREG_DELVAL                 0x00000004
#define FLG_ADDREG_APPEND                 0x00000008
#define FLG_ADDREG_KEYONLY                0x00000010
#define FLG_ADDREG_OVERWRITEONLY          0x00000020
#define FLG_ADDREG_TYPE_SZ                0x00000000
#define FLG_ADDREG_TYPE_MULTI_SZ          0x00010000
#define FLG_ADDREG_TYPE_EXPAND_SZ         0x00020000
#define FLG_ADDREG_TYPE_BINARY           (0x00000000 | FLG_ADDREG_BINVALUETYPE)
#define FLG_ADDREG_TYPE_DWORD            (0x00010000 | FLG_ADDREG_BINVALUETYPE)
#define FLG_ADDREG_TYPE_NONE             (0x00020000 | FLG_ADDREG_BINVALUETYPE)
#define FLG_ADDREG_TYPE_MASK             (0xFFFF0000 | FLG_ADDREG_BINVALUETYPE)
#endif

/* GLOBALS ******************************************************************/

#define REGISTRY_SETUP_MACHINE  L"\\Registry\\Machine\\SYSTEM\\USetup_Machine\\"
#define REGISTRY_SETUP_USER     L"\\Registry\\Machine\\SYSTEM\\USetup_User\\"

typedef struct _ROOT_KEY
{
    PCWSTR Name;
    PCWSTR MountPoint;
    HANDLE Handle;
} ROOT_KEY, *PROOT_KEY;

ROOT_KEY RootKeys[] =
{
    { L"HKCR", REGISTRY_SETUP_MACHINE L"SOFTWARE\\Classes\\", NULL },   /* "\\Registry\\Machine\\SOFTWARE\\Classes\\" */ // HKEY_CLASSES_ROOT
    { L"HKCU", REGISTRY_SETUP_USER    L".DEFAULT\\"         , NULL },   /* "\\Registry\\User\\.DEFAULT\\" */             // HKEY_CURRENT_USER
    { L"HKLM", REGISTRY_SETUP_MACHINE                       , NULL },   /* "\\Registry\\Machine\\"        */             // HKEY_LOCAL_MACHINE
    { L"HKU" , REGISTRY_SETUP_USER                          , NULL },   /* "\\Registry\\User\\"           */             // HKEY_USERS
#if 0
    { L"HKR", NULL, NULL },
#endif
};

/* FUNCTIONS ****************************************************************/

#define IsPredefKey(HKey)       \
    (((ULONG_PTR)(HKey) & 0xF0000000) == 0x80000000)

#define GetPredefKeyIndex(HKey) \
    ((ULONG_PTR)(HKey) & 0x0FFFFFFF)

HANDLE
GetRootKeyByPredefKey(
    IN HANDLE KeyHandle,
    OUT PCWSTR* RootKeyMountPoint OPTIONAL)
{
    ULONG_PTR Index = GetPredefKeyIndex(KeyHandle);

    if (!IsPredefKey(KeyHandle))
        return NULL;
    if (Index >= ARRAYSIZE(RootKeys))
        return NULL;

    if (RootKeyMountPoint)
        *RootKeyMountPoint = RootKeys[Index].MountPoint;
    return RootKeys[Index].Handle;
}

HANDLE
GetRootKeyByName(
    IN PCWSTR RootKeyName,
    OUT PCWSTR* RootKeyMountPoint OPTIONAL)
{
    UCHAR i;

    for (i = 0; i < ARRAYSIZE(RootKeys); ++i)
    {
        if (!_wcsicmp(RootKeyName, RootKeys[i].Name))
        {
            if (RootKeyMountPoint)
                *RootKeyMountPoint = RootKeys[i].MountPoint;
            return RootKeys[i].Handle;
        }
    }

    return NULL;
}


/***********************************************************************
 *            append_multi_sz_value
 *
 * Append a multisz string to a multisz registry value.
 */
// NOTE: Synced with setupapi/install.c ; see also mkhive/reginf.c
#if 0
static void
append_multi_sz_value (HANDLE hkey,
                       const WCHAR *value,
                       const WCHAR *strings,
                       DWORD str_size )
{
    DWORD size, type, total;
    WCHAR *buffer, *p;

    if (RegQueryValueExW( hkey, value, NULL, &type, NULL, &size )) return;
    if (type != REG_MULTI_SZ) return;

    if (!(buffer = HeapAlloc( GetProcessHeap(), 0, size + str_size * sizeof(WCHAR) ))) return;
    if (RegQueryValueExW( hkey, value, NULL, NULL, (BYTE *)buffer, &size )) goto done;

    /* compare each string against all the existing ones */
    total = size;
    while (*strings)
    {
        int len = strlenW(strings) + 1;

        for (p = buffer; *p; p += strlenW(p) + 1)
            if (!strcmpiW( p, strings )) break;

        if (!*p)  /* not found, need to append it */
        {
            memcpy( p, strings, len * sizeof(WCHAR) );
            p[len] = 0;
            total += len;
        }
        strings += len;
    }
    if (total != size)
    {
        TRACE( "setting value %s to %s\n", debugstr_w(value), debugstr_w(buffer) );
        RegSetValueExW( hkey, value, 0, REG_MULTI_SZ, (BYTE *)buffer, total );
    }
 done:
    HeapFree( GetProcessHeap(), 0, buffer );
}
#endif

/***********************************************************************
 *            delete_multi_sz_value
 *
 * Remove a string from a multisz registry value.
 */
#if 0
static void delete_multi_sz_value( HKEY hkey, const WCHAR *value, const WCHAR *string )
{
    DWORD size, type;
    WCHAR *buffer, *src, *dst;

    if (RegQueryValueExW( hkey, value, NULL, &type, NULL, &size )) return;
    if (type != REG_MULTI_SZ) return;
    /* allocate double the size, one for value before and one for after */
    if (!(buffer = HeapAlloc( GetProcessHeap(), 0, size * 2 * sizeof(WCHAR) ))) return;
    if (RegQueryValueExW( hkey, value, NULL, NULL, (BYTE *)buffer, &size )) goto done;
    src = buffer;
    dst = buffer + size;
    while (*src)
    {
        int len = strlenW(src) + 1;
        if (strcmpiW( src, string ))
        {
            memcpy( dst, src, len * sizeof(WCHAR) );
            dst += len;
        }
        src += len;
    }
    *dst++ = 0;
    if (dst != buffer + 2*size)  /* did we remove something? */
    {
        TRACE( "setting value %s to %s\n", debugstr_w(value), debugstr_w(buffer + size) );
        RegSetValueExW( hkey, value, 0, REG_MULTI_SZ,
                        (BYTE *)(buffer + size), dst - (buffer + size) );
    }
 done:
    HeapFree( GetProcessHeap(), 0, buffer );
}
#endif

/*
 * Set while an update writes into the hives of the installed system: what is there stays. Keys are created when
 * missing, a value is written only when it does not exist, and nothing is deleted.
 */
static BOOLEAN RegistryMissingOnly = FALSE;
static ULONG RegistryValuesAdded = 0;
/* Keys and values an update could not write, and the first of them */
static ULONG RegistryFailures = 0;
static WCHAR RegistryFirstFailure[200];
static WCHAR RegistryCurrentKey[200];

static VOID
RegistryWriteFailed(
    _In_ PCWSTR Key,
    _In_opt_ PCUNICODE_STRING ValueName,
    _In_ NTSTATUS Status)
{
    DPRINT1("Cannot write %S '%wZ' (Status 0x%08lx)\n", Key, ValueName, Status);
    if (!RegistryMissingOnly || RegistryFailures++)
        return;
    /* A name cut short still tells where to look */
    if (ValueName)
    {
        RtlStringCchPrintfW(RegistryFirstFailure, ARRAYSIZE(RegistryFirstFailure), L"%s, %wZ", Key, ValueName);
    }
    else
    {
        RtlStringCchCopyW(RegistryFirstFailure, ARRAYSIZE(RegistryFirstFailure), Key);
    }
}

static VOID
RegistrySetValue(
    _In_ HANDLE KeyHandle,
    _In_opt_ PUNICODE_STRING ValueName,
    _In_ ULONG Type,
    _In_opt_ PVOID Data,
    _In_ ULONG Size)
{
    NTSTATUS Status = NtSetValueKey(KeyHandle, ValueName, 0, Type, Data, Size);

    if (!NT_SUCCESS(Status))
        RegistryWriteFailed(RegistryCurrentKey, ValueName, Status);
}

ULONG
RegQueryUpdateFailures(
    _Out_writes_(Length) PWSTR First,
    _In_ ULONG Length)
{
    RtlStringCchCopyW(First, Length, RegistryFailures ? RegistryFirstFailure : L"");
    return RegistryFailures;
}

/***********************************************************************
 *            do_reg_operation
 *
 * Perform an add/delete registry operation depending on the flags.
 */
static BOOLEAN
do_reg_operation(HANDLE KeyHandle,
                 PUNICODE_STRING ValueName,
                 PINFCONTEXT Context,
                 ULONG Flags)
{
  WCHAR EmptyStr = 0;
  ULONG Type;
  ULONG Size;

  if (Flags & FLG_ADDREG_DELVAL)  /* deletion */
    {
#if 0
      if (ValueName)
        {
          RegDeleteValueW( KeyHandle, ValueName );
        }
      else
        {
          RegDeleteKeyW( KeyHandle, NULL );
        }
#endif
      return TRUE;
    }

  if (Flags & FLG_ADDREG_KEYONLY)
    return TRUE;

#if 0
  if (Flags & (FLG_ADDREG_NOCLOBBER | FLG_ADDREG_OVERWRITEONLY))
    {
      BOOL exists = !RegQueryValueExW( hkey, ValueName, NULL, NULL, NULL, NULL );
      if (exists && (flags & FLG_ADDREG_NOCLOBBER))
        return TRUE;
      if (!exists & (flags & FLG_ADDREG_OVERWRITEONLY))
        return TRUE;
    }
#endif

  switch (Flags & FLG_ADDREG_TYPE_MASK)
    {
      case FLG_ADDREG_TYPE_SZ:
        Type = REG_SZ;
        break;

      case FLG_ADDREG_TYPE_MULTI_SZ:
        Type = REG_MULTI_SZ;
        break;

      case FLG_ADDREG_TYPE_EXPAND_SZ:
        Type = REG_EXPAND_SZ;
        break;

      case FLG_ADDREG_TYPE_BINARY:
        Type = REG_BINARY;
        break;

      case FLG_ADDREG_TYPE_DWORD:
        Type = REG_DWORD;
        break;

      case FLG_ADDREG_TYPE_NONE:
        Type = REG_NONE;
        break;

      default:
        Type = Flags >> 16;
        break;
    }

  if (!(Flags & FLG_ADDREG_BINVALUETYPE) ||
      (Type == REG_DWORD && SpInfGetFieldCount(Context) == 5))
    {
      PWCHAR Str = NULL;

      if (Type == REG_MULTI_SZ)
        {
          if (!SpInfGetMultiSzField(Context, 5, NULL, 0, &Size))
            Size = 0;

          if (Size)
            {
              Str = (WCHAR*) RtlAllocateHeap(ProcessHeap, 0, Size * sizeof(WCHAR));
              if (Str == NULL)
                return FALSE;

              SpInfGetMultiSzField(Context, 5, Str, Size, NULL);
            }

          if (Flags & FLG_ADDREG_APPEND)
            {
              if (Str == NULL)
                return TRUE;

              DPRINT1("append_multi_sz_value '%S' commented out, WHY??\n", ValueName);
//            append_multi_sz_value( hkey, value, str, size );

              RtlFreeHeap (ProcessHeap, 0, Str);
              return TRUE;
            }
          /* else fall through to normal string handling */
        }
      else
        {
          if (!SpInfGetStringField(Context, 5, NULL, 0, &Size))
            Size = 0;

          if (Size)
            {
              Str = (WCHAR*)RtlAllocateHeap(ProcessHeap, 0, Size * sizeof(WCHAR));
              if (Str == NULL)
                return FALSE;

              SpInfGetStringField(Context, 5, Str, Size, NULL);
            }
        }

      if (Type == REG_DWORD)
        {
          ULONG dw = Str ? wcstoul (Str, NULL, 0) : 0;

          DPRINT("setting dword %wZ to %lx\n", ValueName, dw);

          RegistrySetValue(KeyHandle, ValueName, Type, &dw, sizeof(ULONG));
        }
      else
        {
          DPRINT("setting value %wZ to %S\n", ValueName, Str);

          if (Str)
            {
              RegistrySetValue(KeyHandle, ValueName, Type, Str, Size * sizeof(WCHAR));
            }
          else
            {
              RegistrySetValue(KeyHandle, ValueName, Type, &EmptyStr, sizeof(WCHAR));
            }
        }
      RtlFreeHeap (ProcessHeap, 0, Str);
    }
  else  /* get the binary data */
    {
      PUCHAR Data = NULL;

      if (!SpInfGetBinaryField(Context, 5, NULL, 0, &Size))
        Size = 0;

      if (Size)
        {
          Data = (unsigned char*) RtlAllocateHeap(ProcessHeap, 0, Size);
          if (Data == NULL)
            return FALSE;

          DPRINT("setting binary data %wZ len %lu\n", ValueName, Size);
          SpInfGetBinaryField(Context, 5, Data, Size, NULL);
        }

      RegistrySetValue(KeyHandle, ValueName, Type, Data, Size);

      RtlFreeHeap (ProcessHeap, 0, Data);
    }

  return TRUE;
}

static PREGISTRY_LINE_FILTER RegistryLineFilter = NULL;

static BOOLEAN
RegistryValueExists(
    _In_ HANDLE KeyHandle,
    _In_ PUNICODE_STRING ValueName)
{
    KEY_VALUE_BASIC_INFORMATION Info;
    ULONG Length;
    NTSTATUS Status;

    Status = NtQueryValueKey(KeyHandle, ValueName, KeyValueBasicInformation, &Info, sizeof(Info), &Length);
    /* anything but "there is none" (the buffer is too small for the name, an access error) keeps the value */
    return Status != STATUS_OBJECT_NAME_NOT_FOUND;
}

/*
 * At an update: whether a key that refuses to be written already holds what is
 * asked for (ValueName NULL: the key alone). Then nothing is missing.
 */
static BOOLEAN
RegistryIsThere(
    _In_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ PUNICODE_STRING ValueName)
{
    HANDLE KeyHandle;
    BOOLEAN There;
    NTSTATUS Status;

    Status = NtOpenKey(&KeyHandle, KEY_QUERY_VALUE, ObjectAttributes);
    /* the key is looked up before the access is checked: one that cannot even be read is there */
    if (Status == STATUS_ACCESS_DENIED)
        return ValueName == NULL;
    if (!NT_SUCCESS(Status))
        return FALSE;

    There = !ValueName || RegistryValueExists(KeyHandle, ValueName);
    NtClose(KeyHandle);
    return There;
}

/* Add to a list the strings of one line that it does not hold yet; the rest of the list stays as it is */
static BOOLEAN
AppendMultiSz(
    _In_ HANDLE KeyHandle,
    _In_ PUNICODE_STRING ValueName,
    _In_ PINFCONTEXT Context)
{
    PKEY_VALUE_PARTIAL_INFORMATION Info = NULL;
    PWSTR Add = NULL, List = NULL, String, Entry;
    ULONG AddSize = 0, Length = 0, Used, Size;
    BOOLEAN Changed = FALSE, Success = FALSE;
    NTSTATUS Status;

    if (!SpInfGetMultiSzField(Context, 5, NULL, 0, &AddSize) || !AddSize)
        return TRUE;
    Status = NtQueryValueKey(KeyHandle, ValueName, KeyValuePartialInformation, NULL, 0, &Length);
    if (Status != STATUS_BUFFER_TOO_SMALL && Status != STATUS_BUFFER_OVERFLOW)
        return TRUE; /* no list to add to */

    Info = RtlAllocateHeap(ProcessHeap, 0, Length);
    Add = RtlAllocateHeap(ProcessHeap, 0, AddSize * sizeof(WCHAR));
    if (!Info || !Add)
        goto Quit;
    Status = NtQueryValueKey(KeyHandle, ValueName, KeyValuePartialInformation, Info, Length, &Length);
    if (!NT_SUCCESS(Status) || Info->Type != REG_MULTI_SZ)
    {
        Success = TRUE; /* not a list: left alone */
        if (NT_SUCCESS(Status))
            DPRINT1("'%wZ' is not a list (type %lu): nothing is added to it\n", ValueName, Info->Type);
        goto Quit;
    }
    if (!SpInfGetMultiSzField(Context, 5, Add, AddSize, NULL))
        goto Quit;

    List = RtlAllocateHeap(ProcessHeap, HEAP_ZERO_MEMORY, Info->DataLength + (AddSize + 2) * sizeof(WCHAR));
    if (!List)
        goto Quit;
    RtlCopyMemory(List, Info->Data, Info->DataLength);
    Size = Info->DataLength / sizeof(WCHAR);

    /* the end of the list: behind the last string */
    for (Used = 0; Used < Size && List[Used]; Used += wcslen(List + Used) + 1);

    for (String = Add; *String; String += wcslen(String) + 1)
    {
        for (Entry = List; *Entry; Entry += wcslen(Entry) + 1)
        {
            if (!_wcsicmp(Entry, String))
                break;
        }
        if (*Entry)
            continue;
        wcscpy(List + Used, String);
        Used += wcslen(String) + 1;
        List[Used] = UNICODE_NULL;
        Changed = TRUE;
    }

    Success = TRUE;
    if (Changed)
        RegistrySetValue(KeyHandle, ValueName, REG_MULTI_SZ, List, (Used + 1) * sizeof(WCHAR));

Quit:
    if (List) RtlFreeHeap(ProcessHeap, 0, List);
    if (Add) RtlFreeHeap(ProcessHeap, 0, Add);
    if (Info) RtlFreeHeap(ProcessHeap, 0, Info);
    return Success;
}

/* Lines that only make sense when a system is being set up: the state of the second stage, and what runs once */
static BOOLEAN
IsFreshInstallOnlyKey(
    _In_ PCWSTR RootName,
    _In_ PCWSTR Key)
{
    static const WCHAR Setup[] = L"SYSTEM\\Setup";
    static const WCHAR RunOnce[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\RunOnce";
    static const WCHAR RunOnceWow[] = L"SOFTWARE\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\RunOnce";

    if (!_wcsicmp(RootName, L"HKLM") && !_wcsnicmp(Key, Setup, ARRAYSIZE(Setup) - 1) &&
        (Key[ARRAYSIZE(Setup) - 1] == UNICODE_NULL || Key[ARRAYSIZE(Setup) - 1] == L'\\'))
    {
        return TRUE;
    }

    /* RunOnce and RunOnceEx, of the machine and of a user */
    return !_wcsnicmp(Key, RunOnce, ARRAYSIZE(RunOnce) - 1) || !_wcsnicmp(Key, RunOnceWow, ARRAYSIZE(RunOnceWow) - 1);
}

VOID
RegistrySetLineFilter(
    IN PREGISTRY_LINE_FILTER Filter OPTIONAL)
{
    RegistryLineFilter = Filter;
}

/***********************************************************************
 *            registry_callback
 *
 * Called once for each AddReg and DelReg entry in a given section.
 */
static BOOLEAN
registry_callback(HINF hInf, PCWSTR Section, BOOLEAN Delete)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name, Value;
    PUNICODE_STRING ValuePtr;
    UINT Flags;
    WCHAR Buffer[MAX_INF_STRING_LENGTH];

    INFCONTEXT Context;
    PCWSTR RootKeyName;
    HANDLE RootKeyHandle, KeyHandle;
    BOOLEAN Ok;

    Ok = SpInfFindFirstLine(hInf, Section, NULL, &Context);
    if (!Ok)
        return TRUE; /* Don't fail if the section isn't present */

    for (;Ok; Ok = SpInfFindNextLine(&Context, &Context))
    {
        /* get root */
        if (!SpInfGetStringField(&Context, 1, Buffer, sizeof(Buffer)/sizeof(WCHAR), NULL))
            continue;
        RootKeyHandle = GetRootKeyByName(Buffer, &RootKeyName);
        if (!RootKeyHandle)
            continue;

        /* get key */
        if (!SpInfGetStringField(&Context, 2, Buffer, sizeof(Buffer)/sizeof(WCHAR), NULL))
            *Buffer = 0;

        /* a line of a component that is left out: not added (the root name is the INF's own: HKLM, HKCR, ...) */
        if (RegistryLineFilter && !Delete)
        {
            WCHAR RootName[16], ValueName[MAX_PATH];

            if (!SpInfGetStringField(&Context, 1, RootName, ARRAYSIZE(RootName), NULL))
                RootName[0] = UNICODE_NULL;
            if (!SpInfGetStringField(&Context, 3, ValueName, ARRAYSIZE(ValueName), NULL))
                ValueName[0] = UNICODE_NULL;
            if (RegistryLineFilter(RootName, Buffer, ValueName))
                continue;
        }

        if (RegistryMissingOnly)
        {
            WCHAR RootName[16];

            if (!SpInfGetStringField(&Context, 1, RootName, ARRAYSIZE(RootName), NULL))
                RootName[0] = UNICODE_NULL;
            if (Delete || IsFreshInstallOnlyKey(RootName, Buffer))
                continue;
        }

        DPRINT("KeyName: <%S\\%S>\n", RootKeyName, Buffer);

        /* get flags */
        if (!SpInfGetIntField(&Context, 4, (PINT)&Flags))
            Flags = 0;

        DPRINT("Flags: %lx\n", Flags);

        /* for the report of a failure, under the root's name in the INF file; Buffer is used again */
        {
            WCHAR RootName[16];

            if (!SpInfGetStringField(&Context, 1, RootName, ARRAYSIZE(RootName), NULL))
                RootName[0] = UNICODE_NULL;
            RtlStringCchPrintfW(RegistryCurrentKey, ARRAYSIZE(RegistryCurrentKey), L"%s\\%s", RootName, Buffer);
        }

        RtlInitUnicodeString(&Name, Buffer);
        InitializeObjectAttributes(&ObjectAttributes,
                                   &Name,
                                   OBJ_CASE_INSENSITIVE,
                                   RootKeyHandle,
                                   NULL);

        /* a line that only changes a value that is there has nothing to add */
        if (RegistryMissingOnly && (Flags & FLG_ADDREG_OVERWRITEONLY))
            continue;

        if (Delete || (Flags & FLG_ADDREG_OVERWRITEONLY))
        {
            Status = NtOpenKey(&KeyHandle,
                               KEY_ALL_ACCESS,
                               &ObjectAttributes);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("NtOpenKey(%wZ) failed (Status %lx)\n", &Name, Status);
                continue;  /* ignore if it doesn't exist */
            }
        }
        else
        {
            Status = CreateNestedKey(&KeyHandle,
                                     KEY_ALL_ACCESS,
                                     &ObjectAttributes,
                                     REG_OPTION_NON_VOLATILE);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("CreateNestedKey(%wZ) failed (Status %lx)\n", &Name, Status);
                if (RegistryMissingOnly)
                {
                    WCHAR ValueText[100];
                    BOOLEAN KeyOnly = (Flags & FLG_ADDREG_KEYONLY) != 0;

                    if (KeyOnly || !SpInfGetStringField(&Context, 3, ValueText, ARRAYSIZE(ValueText), NULL))
                        *ValueText = UNICODE_NULL;
                    RtlInitUnicodeString(&Value, ValueText);

                    /* a key that only refuses to be written has lost nothing if the line's value is in it */
                    if (!(Flags & FLG_ADDREG_APPEND))
                    {
                        if (RegistryIsThere(&ObjectAttributes, KeyOnly ? NULL : &Value))
                            continue;
                    }
                    else if (NT_SUCCESS(NtOpenKey(&KeyHandle, KEY_QUERY_VALUE, &ObjectAttributes)))
                    {
                        /* a list is written only if it lacks a string: AppendMultiSz counts that failure */
                        if (RegistryValueExists(KeyHandle, &Value))
                        {
                            BOOLEAN Done = AppendMultiSz(KeyHandle, &Value, &Context);

                            NtClose(KeyHandle);
                            if (!Done)
                                return FALSE;
                            continue;
                        }
                        NtClose(KeyHandle);
                    }
                    RegistryWriteFailed(RegistryCurrentKey, KeyOnly ? NULL : &Value, Status);
                }
                continue;
            }
        }

        /* get value name */
        if (SpInfGetStringField(&Context, 3, Buffer, sizeof(Buffer)/sizeof(WCHAR), NULL))
        {
            RtlInitUnicodeString(&Value, Buffer);
            ValuePtr = &Value;
        }
        else
        {
            ValuePtr = NULL;
        }

        if (RegistryMissingOnly && !(Flags & (FLG_ADDREG_KEYONLY | FLG_ADDREG_DELVAL)))
        {
            if (!ValuePtr)
            {
                RtlInitUnicodeString(&Value, L"");
                ValuePtr = &Value;
            }
            if (RegistryValueExists(KeyHandle, ValuePtr))
            {
                if ((Flags & FLG_ADDREG_TYPE_MASK) == FLG_ADDREG_TYPE_MULTI_SZ && (Flags & FLG_ADDREG_APPEND) &&
                    !AppendMultiSz(KeyHandle, ValuePtr, &Context))
                {
                    NtClose(KeyHandle);
                    return FALSE;
                }
                NtClose(KeyHandle);
                continue;
            }
            RegistryValuesAdded++;
        }

        /* and now do it */
        if (!do_reg_operation(KeyHandle, ValuePtr, &Context, Flags))
        {
            NtClose(KeyHandle);
            return FALSE;
        }

        NtClose(KeyHandle);
    }

    return TRUE;
}

BOOLEAN
ImportRegistryFile(
    IN PCWSTR SourcePath,
    IN PCWSTR FileName,
    IN PCWSTR Section,
    IN LCID LocaleId,
    IN BOOLEAN Delete)
{
    HINF hInf;
    UINT ErrorLine;
    WCHAR FileNameBuffer[MAX_PATH];

    /* Load the INF file from the installation media */
    CombinePaths(FileNameBuffer, ARRAYSIZE(FileNameBuffer), 2,
                 SourcePath, FileName);

    hInf = SpInfOpenInfFile(FileNameBuffer,
                            NULL,
                            INF_STYLE_WIN4,
                            LocaleId,
                            &ErrorLine);
    if (hInf == INVALID_HANDLE_VALUE)
    {
        DPRINT1("SpInfOpenInfFile() failed\n");
        return FALSE;
    }

#if 0
    if (!registry_callback(hInf, L"DelReg", FALSE))
    {
        DPRINT1("registry_callback() failed\n");
        SpInfCloseInfFile(hInf);
        return FALSE;
    }
#endif

    if (!registry_callback(hInf, L"AddReg", FALSE))
    {
        DPRINT1("registry_callback() failed\n");
        SpInfCloseInfFile(hInf);
        return FALSE;
    }

    if (!registry_callback(hInf, L"AddReg.NT" INF_ARCH, FALSE))
    {
        DPRINT1("registry_callback() failed\n");
        SpInfCloseInfFile(hInf);
        return FALSE;
    }

    SpInfCloseInfFile(hInf);
    return TRUE;
}


/* The AppendReg section of an INF file of the medium: entries that an update adds to lists of the installed system */
BOOLEAN
AppendRegistryFile(
    IN PCWSTR SourcePath,
    IN PCWSTR FileName,
    IN LCID LocaleId)
{
    HINF hInf;
    UINT ErrorLine;
    WCHAR FileNameBuffer[MAX_PATH];
    BOOLEAN Success;

    CombinePaths(FileNameBuffer, ARRAYSIZE(FileNameBuffer), 2, SourcePath, FileName);
    hInf = SpInfOpenInfFile(FileNameBuffer, NULL, INF_STYLE_WIN4, LocaleId, &ErrorLine);
    if (hInf == INVALID_HANDLE_VALUE)
        return FALSE;
    Success = registry_callback(hInf, L"AppendReg", FALSE);
    SpInfCloseInfFile(hInf);
    return Success;
}

/* Apply the AddReg-style lines of one named section of an open INF (component registry lines) */
BOOLEAN
ImportRegistrySection(
    IN PVOID hInf, // HINF
    IN PCWSTR Section)
{
    return registry_callback(hInf, Section, FALSE);
}

/* Set one value in the setup registry (the mounted hives); creates the key. RootName: "HKLM", ... */
BOOLEAN
SetRegistryValue(
    IN PCWSTR RootName,
    IN PCWSTR KeyName,
    IN PCWSTR ValueName OPTIONAL,
    IN ULONG Type,
    IN PVOID Data,
    IN ULONG Size)
{
    NTSTATUS Status;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name, Value;
    HANDLE RootKeyHandle, KeyHandle;

    RootKeyHandle = GetRootKeyByName(RootName, NULL);
    if (!RootKeyHandle)
        return FALSE;

    RtlInitUnicodeString(&Name, KeyName);
    RtlInitUnicodeString(&Value, ValueName ? ValueName : L"");
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, RootKeyHandle, NULL);
    Status = CreateNestedKey(&KeyHandle, KEY_ALL_ACCESS, &ObjectAttributes, REG_OPTION_NON_VOLATILE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("CreateNestedKey(%wZ) failed (Status %lx)\n", &Name, Status);
        if (RegistryMissingOnly && RegistryIsThere(&ObjectAttributes, &Value))
            return TRUE;
        RegistryWriteFailed(KeyName, &Value, Status);
        return FALSE;
    }

    if (RegistryMissingOnly && RegistryValueExists(KeyHandle, &Value))
        Status = STATUS_SUCCESS;
    else
        Status = NtSetValueKey(KeyHandle, &Value, 0, Type, Data, Size);
    if (!NT_SUCCESS(Status))
        RegistryWriteFailed(KeyName, &Value, Status);
    NtClose(KeyHandle);
    return NT_SUCCESS(Status);
}


typedef enum _HIVE_UPDATE_STATE
{
    Create, // Create a new hive file and save possibly existing old one with a .old extension.
    Repair, // Re-create a new hive file and save possibly existing old one with a .brk extension.
    Update  // Hive update, do not need to be recreated.
} HIVE_UPDATE_STATE;

typedef struct _HIVE_LIST_ENTRY
{
    PCWSTR HiveName;            // HiveFileName;
    PCWSTR HiveRegistryPath;    // HiveRegMountPoint;
    HANDLE PredefKeyHandle;
    PCWSTR RegSymLink;
    HIVE_UPDATE_STATE State;
    ULONG SdTemplate;           // REGSD_T_*: the descriptor of the hive's root key (REGSD_T_COUNT: none)
    BOOLEAN Mounted;            // the hive file is loaded (not a stand-in key)
} HIVE_LIST_ENTRY, *PHIVE_LIST_ENTRY;

#define NUMBER_OF_STANDARD_REGISTRY_HIVES   3

/*
 * The DEFAULT hive gets no root descriptor here: it is saved as the Default User profile hive,
 * so every new profile would start with the root descriptor of HKU\.DEFAULT, which has no
 * entry for the user. The profile code replaces it (userenv, effective once keys can be given
 * a descriptor), until then the root of a profile keeps none and gets the user's by its SID.
 */

HIVE_LIST_ENTRY RegistryHives[/*NUMBER_OF_STANDARD_REGISTRY_HIVES*/] =
{
    { L"SYSTEM"  , L"\\Registry\\Machine\\USetup_SYSTEM"  , HKEY_LOCAL_MACHINE, L"SYSTEM"  , Create, REGSD_T_HIVEROOT },
    { L"SOFTWARE", L"\\Registry\\Machine\\USetup_SOFTWARE", HKEY_LOCAL_MACHINE, L"SOFTWARE", Create, REGSD_T_HIVEROOT },
    { L"DEFAULT" , L"\\Registry\\User\\USetup_DEFAULT"    , HKEY_USERS        , L".DEFAULT", Create, REGSD_T_COUNT /* none, see below */ },

//  { L"BCD"     , L"\\Registry\\Machine\\USetup_BCD", HKEY_LOCAL_MACHINE, L"BCD00000000", Create /* , BcdSecurity     , sizeof(BcdSecurity)      */ },
};
C_ASSERT(_countof(RegistryHives) == NUMBER_OF_STANDARD_REGISTRY_HIVES);

#define NUMBER_OF_SECURITY_REGISTRY_HIVES   2

/** These hives are created by LSASS during 2nd stage setup */
HIVE_LIST_ENTRY SecurityRegistryHives[/*NUMBER_OF_SECURITY_REGISTRY_HIVES*/] =
{
    { L"SAM"     , L"\\Registry\\Machine\\USetup_SAM"     , HKEY_LOCAL_MACHINE, L"SAM"     , Create, REGSD_T_HIVEROOT },
    { L"SECURITY", L"\\Registry\\Machine\\USetup_SECURITY", HKEY_LOCAL_MACHINE, L"SECURITY", Create, REGSD_T_SECURITY },
};
C_ASSERT(_countof(SecurityRegistryHives) == NUMBER_OF_SECURITY_REGISTRY_HIVES);


/*
 * The copies an update keeps of the installed hives are in directories under
 * System32\config, under the names of the files they are copies of. A set is
 * only ever renamed or removed as a whole:
 *
 *   upg.new    being made; not yet complete or not yet checked
 *   upg.ready  complete and checked, not yet in its place
 *   upg        the set that is kept
 *   upg.old    the set before it
 *   upg.del    an older set on its way out
 *   upg.now    while an update is unfinished: the hives as the last run found them
 */
#define HIVE_BACKUP_DIR   L"upg"
#define HIVE_BACKUP_NEW   L"upg.new"
#define HIVE_BACKUP_READY L"upg.ready"
#define HIVE_BACKUP_OLD   L"upg.old"
#define HIVE_BACKUP_DEL   L"upg.del"
#define HIVE_BACKUP_NOW   L"upg.now"
/* A file that is there from before an update writes into a hive until all it wrote is on the disk */
#define HIVE_UPDATE_MARK  L"upg.begun"

#define HIVE_COPY_CHUNK 0x10000

static const PCWSTR HiveExtensions[] = { L"", L".LOG", L".ALT" };

/* The end of the first block of a hive file (HBASE_BLOCK in cmlib/hivedata.h), and its flag of a repair */
typedef struct _HBASE_BLOCK_TAIL
{
    UCHAR Start[4088];
    ULONG BootType;
    ULONG BootRecover;
} HBASE_BLOCK_TAIL;
C_ASSERT(sizeof(HBASE_BLOCK_TAIL) == 4096);
#define HIVE_BOOT_TYPE_SELF_HEAL 4

/* <system root>\System32\config\<Directory>\<Name><Suffix><Extension>; a path that does not fit is an error */
static NTSTATUS
BuildConfigPath(
    _Out_writes_(MAX_PATH) PWSTR Path,
    _In_ PUNICODE_STRING NtSystemRoot,
    _In_ PCWSTR Directory,
    _In_ PCWSTR Name,
    _In_ PCWSTR Suffix,
    _In_ PCWSTR Extension)
{
    HRESULT hr;

    hr = RtlStringCchPrintfW(Path, MAX_PATH, L"%s\\System32\\config%s%s%s%s%s%s",
                             NtSystemRoot->Buffer,
                             *Directory ? L"\\" : L"", Directory,
                             *Name ? L"\\" : L"", Name, Suffix, Extension);
    return SUCCEEDED(hr) ? STATUS_SUCCESS : STATUS_NAME_TOO_LONG;
}

static NTSTATUS
OpenPath(
    _Out_ PHANDLE Handle,
    _In_ PCWSTR Path,
    _In_ ACCESS_MASK Access,
    _In_ ULONG Options)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtOpenFile(Handle,
                      Access | SYNCHRONIZE,
                      &ObjectAttributes,
                      &IoStatusBlock,
                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                      Options | FILE_SYNCHRONOUS_IO_NONALERT);
}

/* The size of a file, 0 if there is none */
static ULONGLONG
GetPathSize(
    _In_ PCWSTR Path)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    FILE_NETWORK_OPEN_INFORMATION Info;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(NtQueryFullAttributesFile(&ObjectAttributes, &Info)))
        return 0;
    return Info.EndOfFile.QuadPart;
}

/*
 * A directory of the copies, opened as itself. STATUS_OBJECT_NAME_NOT_FOUND if
 * there is none; an error if the name is a file or a reparse point, through
 * which a delete would reach files elsewhere, the installed hives at worst.
 */
static NTSTATUS
QueryCopyDirectory(
    _In_ PCWSTR Path)
{
    FILE_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE Handle;
    NTSTATUS Status;

    Status = OpenPath(&Handle, Path, FILE_READ_ATTRIBUTES, FILE_OPEN_REPARSE_POINT);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NtQueryInformationFile(Handle, &IoStatusBlock, &Basic, sizeof(Basic), FileBasicInformation);
    NtClose(Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        return STATUS_REPARSE_POINT_ENCOUNTERED;
    if (!(Basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return STATUS_NOT_A_DIRECTORY;
    return STATUS_SUCCESS;
}

static NTSTATUS
SetNormalAttributes(
    _In_ HANDLE Handle)
{
    FILE_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK IoStatusBlock;

    RtlZeroMemory(&Basic, sizeof(Basic));
    Basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    return NtSetInformationFile(Handle, &IoStatusBlock, &Basic, sizeof(Basic), FileBasicInformation);
}

/* Removes a file, a read-only one too, and a link rather than what it names. No file is not an error */
static NTSTATUS
DeleteCopyFile(
    _In_ PCWSTR Path)
{
    FILE_DISPOSITION_INFORMATION Disposition = { TRUE };
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE Handle;
    NTSTATUS Status;

    Status = OpenPath(&Handle, Path, DELETE | FILE_WRITE_ATTRIBUTES,
                      FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_OPEN_FOR_BACKUP_INTENT);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
        return STATUS_SUCCESS;
    if (NT_SUCCESS(Status))
    {
        Status = NtSetInformationFile(Handle, &IoStatusBlock, &Disposition, sizeof(Disposition),
                                      FileDispositionInformation);
        /* Only then: through a second name the attributes would be those of another file */
        if (Status == STATUS_CANNOT_DELETE)
        {
            SetNormalAttributes(Handle);
            Status = NtSetInformationFile(Handle, &IoStatusBlock, &Disposition, sizeof(Disposition),
                                          FileDispositionInformation);
        }
        NtClose(Handle);
    }
    if (!NT_SUCCESS(Status))
        DPRINT1("Cannot delete '%S' (Status 0x%08lx)\n", Path, Status);
    return Status;
}

static NTSTATUS
RenamePath(
    _In_ PCWSTR From,
    _In_ PCWSTR To)
{
    UCHAR Buffer[FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + MAX_PATH * sizeof(WCHAR)];
    PFILE_RENAME_INFORMATION Info = (PFILE_RENAME_INFORMATION)Buffer;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE Handle;
    NTSTATUS Status;

    Status = OpenPath(&Handle, From, DELETE, FILE_OPEN_REPARSE_POINT);
    if (!NT_SUCCESS(Status))
        return Status;

    Info->ReplaceIfExists = FALSE;
    Info->RootDirectory = NULL;
    Info->FileNameLength = wcslen(To) * sizeof(WCHAR);
    RtlCopyMemory(Info->FileName, To, Info->FileNameLength);
    Status = NtSetInformationFile(Handle, &IoStatusBlock, Info,
                                  FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + Info->FileNameLength,
                                  FileRenameInformation);
    NtClose(Handle);
    if (!NT_SUCCESS(Status))
        DPRINT1("Cannot rename '%S' to '%S' (Status 0x%08lx)\n", From, To, Status);
    return Status;
}

/*
 * Puts on the disk what was changed on the volume of the installation, renames
 * included: flushing a directory does not do that on every file system. The
 * volume is the shortest leading part of the path that opens.
 */
static NTSTATUS
FlushSystemVolume(
    _In_ PUNICODE_STRING NtSystemRoot)
{
    const SIZE_T Device = RTL_NUMBER_OF(L"\\Device\\") - 1;
    const SIZE_T Length = NtSystemRoot->Length / sizeof(WCHAR);
    WCHAR Path[MAX_PATH];
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE Handle;
    NTSTATUS Status = STATUS_OBJECT_PATH_NOT_FOUND;
    SIZE_T i;

    for (i = Device + 1; i <= Length && i < MAX_PATH; ++i)
    {
        if (i < Length && NtSystemRoot->Buffer[i] != OBJ_NAME_PATH_SEPARATOR)
            continue;

        RtlCopyMemory(Path, NtSystemRoot->Buffer, i * sizeof(WCHAR));
        Path[i] = UNICODE_NULL;
        Status = OpenPath(&Handle, Path, FILE_WRITE_DATA, FILE_NON_DIRECTORY_FILE);
        if (NT_SUCCESS(Status))
        {
            Status = NtFlushBuffersFile(Handle, &IoStatusBlock);
            NtClose(Handle);
            break;
        }
    }

    if (!NT_SUCCESS(Status))
        DPRINT1("Cannot flush the volume of '%wZ' (Status 0x%08lx)\n", NtSystemRoot, Status);
    return Status;
}

/* The mark is absent (STATUS_OBJECT_NAME_NOT_FOUND) or a file, and not a link */
static NTSTATUS
QueryUpdateMark(
    _In_ PUNICODE_STRING NtSystemRoot)
{
    FILE_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK IoStatusBlock;
    WCHAR Path[MAX_PATH];
    HANDLE Handle;
    NTSTATUS Status;

    Status = BuildConfigPath(Path, NtSystemRoot, HIVE_UPDATE_MARK, L"", L"", L"");
    if (NT_SUCCESS(Status))
        Status = OpenPath(&Handle, Path, FILE_READ_ATTRIBUTES, FILE_OPEN_REPARSE_POINT);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NtQueryInformationFile(Handle, &IoStatusBlock, &Basic, sizeof(Basic), FileBasicInformation);
    NtClose(Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        return STATUS_REPARSE_POINT_ENCOUNTERED;
    if (Basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        return STATUS_FILE_IS_A_DIRECTORY;
    return STATUS_SUCCESS;
}

/* Puts the empty mark on the disk */
static NTSTATUS
MarkUpdateBegun(
    _In_ PUNICODE_STRING NtSystemRoot)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    UNICODE_STRING Name;
    WCHAR Path[MAX_PATH];
    HANDLE Handle;
    NTSTATUS Status;

    Status = BuildConfigPath(Path, NtSystemRoot, HIVE_UPDATE_MARK, L"", L"", L"");
    if (!NT_SUCCESS(Status))
        return Status;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateFile(&Handle, GENERIC_WRITE | SYNCHRONIZE, &ObjectAttributes, &IoStatusBlock, NULL,
                          FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN_IF,
                          FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT,
                          NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NtFlushBuffersFile(Handle, &IoStatusBlock);
    NtClose(Handle);
    if (NT_SUCCESS(Status))
        Status = FlushSystemVolume(NtSystemRoot);
    return Status;
}

NTSTATUS
RegEndRegistryUpdate(
    IN PUNICODE_STRING NtSystemRoot)
{
    WCHAR Path[MAX_PATH];
    NTSTATUS Status;

    /* What was written into the hives first */
    Status = FlushSystemVolume(NtSystemRoot);
    if (NT_SUCCESS(Status))
        Status = BuildConfigPath(Path, NtSystemRoot, HIVE_UPDATE_MARK, L"", L"", L"");
    if (NT_SUCCESS(Status))
        Status = DeleteCopyFile(Path);
    if (NT_SUCCESS(Status))
        Status = FlushSystemVolume(NtSystemRoot);
    return Status;
}

/*
 * A rename of a set, on the disk when this returns: no later step, and no other
 * rename, may get there first.
 */
static NTSTATUS
RenameCopyDirectory(
    _In_ PUNICODE_STRING NtSystemRoot,
    _In_ PCWSTR From,
    _In_ PCWSTR To)
{
    NTSTATUS Status;

    Status = RenamePath(From, To);
    if (NT_SUCCESS(Status))
        Status = FlushSystemVolume(NtSystemRoot);
    return Status;
}

/* Whether two files hold the same bytes, read from the disk */
static NTSTATUS
CompareCopy(
    _In_ PCWSTR Path,
    _In_ PCWSTR Copy)
{
    const ULONG Options = FILE_NON_DIRECTORY_FILE | FILE_NO_INTERMEDIATE_BUFFERING;
    IO_STATUS_BLOCK IoStatus, IoStatusCopy;
    HANDLE Handle = NULL, CopyHandle = NULL;
    PUCHAR Buffer = NULL;
    SIZE_T Size = 2 * HIVE_COPY_CHUNK;
    NTSTATUS Status, CopyStatus;

    Status = NtAllocateVirtualMemory(NtCurrentProcess(), (PVOID*)&Buffer, 0, &Size,
                                     MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = OpenPath(&Handle, Path, FILE_READ_DATA, Options);
    if (NT_SUCCESS(Status))
        Status = OpenPath(&CopyHandle, Copy, FILE_READ_DATA, Options);

    while (NT_SUCCESS(Status))
    {
        Status = NtReadFile(Handle, NULL, NULL, NULL, &IoStatus, Buffer, HIVE_COPY_CHUNK, NULL, NULL);
        CopyStatus = NtReadFile(CopyHandle, NULL, NULL, NULL, &IoStatusCopy,
                                Buffer + HIVE_COPY_CHUNK, HIVE_COPY_CHUNK, NULL, NULL);
        if (Status == STATUS_END_OF_FILE && CopyStatus == STATUS_END_OF_FILE)
        {
            Status = STATUS_SUCCESS;
            break;
        }
        if (NT_SUCCESS(Status) && NT_SUCCESS(CopyStatus) &&
            IoStatus.Information == IoStatusCopy.Information &&
            RtlCompareMemory(Buffer, Buffer + HIVE_COPY_CHUNK, IoStatus.Information) == IoStatus.Information)
        {
            continue;
        }
        if (NT_SUCCESS(Status) || Status == STATUS_END_OF_FILE)
            Status = NT_SUCCESS(CopyStatus) || CopyStatus == STATUS_END_OF_FILE ? STATUS_DATA_ERROR : CopyStatus;
    }

    if (CopyHandle)
        NtClose(CopyHandle);
    if (Handle)
        NtClose(Handle);
    Size = 0;
    NtFreeVirtualMemory(NtCurrentProcess(), (PVOID*)&Buffer, &Size, MEM_RELEASE);
    return Status;
}

/*
 * Makes DstPath a copy of a file: with no read-only attribute, on the disk and
 * equal to its source. STATUS_OBJECT_NAME_NOT_FOUND if there is no source and
 * STATUS_MAPPED_FILE_SIZE_ZERO if it is empty (an empty file cannot be mapped).
 */
static NTSTATUS
CopyCheckedFile(
    _In_ PCWSTR SrcPath,
    _In_ PCWSTR DstPath)
{
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE Handle;
    NTSTATUS Status;

    /* What an earlier run left here does not belong to this file */
    Status = DeleteCopyFile(DstPath);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = SetupCopyFile(SrcPath, DstPath, TRUE);
    if (NT_SUCCESS(Status))
        Status = OpenPath(&Handle, DstPath, FILE_WRITE_ATTRIBUTES, FILE_NON_DIRECTORY_FILE);
    else
        return Status;
    if (NT_SUCCESS(Status))
    {
        Status = SetNormalAttributes(Handle);
        NtClose(Handle);
    }
    /* The copy has to be on the disk before anything relies on it */
    if (NT_SUCCESS(Status))
        Status = OpenPath(&Handle, DstPath, FILE_WRITE_DATA, FILE_NON_DIRECTORY_FILE);
    if (NT_SUCCESS(Status))
    {
        Status = NtFlushBuffersFile(Handle, &IoStatusBlock);
        NtClose(Handle);
    }
    if (NT_SUCCESS(Status))
        Status = CompareCopy(SrcPath, DstPath);
    if (!NT_SUCCESS(Status))
        DPRINT1("The copy '%S' cannot be relied on (Status 0x%08lx)\n", DstPath, Status);
    return Status;
}

/*
 * A copy of an installed hive, and of the log and alternate copy it has. The
 * hive itself must be there: an empty or absent one fails.
 */
static NTSTATUS
CopyRegistryHive(
    _In_ PUNICODE_STRING NtSystemRoot,
    _In_ PCWSTR SrcDirectory,
    _In_ PCWSTR DstDirectory,
    _In_ PCWSTR HiveName,
    _In_ PCWSTR DstSuffix)
{
    WCHAR SrcPath[MAX_PATH];
    WCHAR DstPath[MAX_PATH];
    NTSTATUS Status;
    UINT i;

    for (i = 0; i < ARRAYSIZE(HiveExtensions); ++i)
    {
        Status = BuildConfigPath(SrcPath, NtSystemRoot, SrcDirectory, HiveName, L"", HiveExtensions[i]);
        if (NT_SUCCESS(Status))
            Status = BuildConfigPath(DstPath, NtSystemRoot, DstDirectory, HiveName, DstSuffix, HiveExtensions[i]);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = CopyCheckedFile(SrcPath, DstPath);
        /* Not every hive has a log or an alternate copy, and an empty one holds nothing */
        if (i != 0 && (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_MAPPED_FILE_SIZE_ZERO))
            continue;
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Cannot copy '%S' to '%S' (Status 0x%08lx)\n", SrcPath, DstPath, Status);
            return Status;
        }
    }

    return STATUS_SUCCESS;
}

/* Removes the files of one hive copy */
static NTSTATUS
DeleteRegistryHiveCopy(
    _In_ PUNICODE_STRING NtSystemRoot,
    _In_ PCWSTR Directory,
    _In_ PCWSTR HiveName,
    _In_ PCWSTR Suffix)
{
    WCHAR Path[MAX_PATH];
    NTSTATUS Status, Result = STATUS_SUCCESS;
    UINT i;

    /* With neither, these names are the installed hive itself */
    if (!*Directory && !*Suffix)
        return STATUS_INVALID_PARAMETER;

    for (i = 0; i < ARRAYSIZE(HiveExtensions); ++i)
    {
        Status = BuildConfigPath(Path, NtSystemRoot, Directory, HiveName, Suffix, HiveExtensions[i]);
        if (NT_SUCCESS(Status))
            Status = DeleteCopyFile(Path);
        if (!NT_SUCCESS(Status))
            Result = Status;
    }
    return Result;
}

/* The hives of an installed system: the ones Setup makes and the ones LSASS makes */
static PHIVE_LIST_ENTRY
GetInstalledHive(
    _In_ UINT Index)
{
    if (Index < ARRAYSIZE(RegistryHives))
        return &RegistryHives[Index];
    return &SecurityRegistryHives[Index - ARRAYSIZE(RegistryHives)];
}

/* Removes a set of copies with its directory; no set is not an error */
static NTSTATUS
DeleteHiveCopies(
    _In_ PUNICODE_STRING NtSystemRoot,
    _In_ PCWSTR Directory)
{
    WCHAR Path[MAX_PATH];
    FILE_DISPOSITION_INFORMATION Disposition = { TRUE };
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE Handle;
    NTSTATUS Status;
    UINT i;

    if (!*Directory)
        return STATUS_INVALID_PARAMETER;

    Status = BuildConfigPath(Path, NtSystemRoot, Directory, L"", L"", L"");
    if (NT_SUCCESS(Status))
        Status = QueryCopyDirectory(Path);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
        return STATUS_SUCCESS;
    if (!NT_SUCCESS(Status))
        return Status;

    for (i = 0; i < ARRAYSIZE(RegistryHives) + ARRAYSIZE(SecurityRegistryHives); ++i)
    {
        Status = DeleteRegistryHiveCopy(NtSystemRoot, Directory, GetInstalledHive(i)->HiveName, L"");
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Status = OpenPath(&Handle, Path, DELETE, FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT);
    if (NT_SUCCESS(Status))
    {
        Status = NtSetInformationFile(Handle, &IoStatusBlock, &Disposition, sizeof(Disposition),
                                      FileDispositionInformation);
        NtClose(Handle);
    }
    if (!NT_SUCCESS(Status))
        DPRINT1("Cannot remove '%S' (Status 0x%08lx)\n", Path, Status);
    return Status;
}

/*
 * Whether the volume has room for a new set of copies, for the trial copy of
 * the largest hive, and some to spare. Nothing is written before this.
 */
static NTSTATUS
CheckHiveCopyRoom(
    _In_ PUNICODE_STRING NtSystemRoot)
{
    const ULONGLONG Spare = 8 * 1024 * 1024;
    WCHAR Path[MAX_PATH];
    FILE_FS_SIZE_INFORMATION Size;
    IO_STATUS_BLOCK IoStatusBlock;
    ULONGLONG Needed = Spare, Largest = 0, OneHive;
    HANDLE Handle;
    NTSTATUS Status;
    UINT i, j;

    for (i = 0; i < ARRAYSIZE(RegistryHives) + ARRAYSIZE(SecurityRegistryHives); ++i)
    {
        OneHive = 0;
        for (j = 0; j < ARRAYSIZE(HiveExtensions); ++j)
        {
            Status = BuildConfigPath(Path, NtSystemRoot, L"", GetInstalledHive(i)->HiveName, L"", HiveExtensions[j]);
            if (!NT_SUCCESS(Status))
                return Status;
            OneHive += (GetPathSize(Path) + 0xFFFF) & ~0xFFFFULL;
        }
        Needed += OneHive;
        Largest = max(Largest, OneHive);
    }
    Needed += Largest;

    Status = BuildConfigPath(Path, NtSystemRoot, L"", L"", L"", L"");
    if (!NT_SUCCESS(Status))
        return Status;
    Status = OpenPath(&Handle, Path, FILE_LIST_DIRECTORY, FILE_DIRECTORY_FILE);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NtQueryVolumeInformationFile(Handle, &IoStatusBlock, &Size, sizeof(Size), FileFsSizeInformation);
    NtClose(Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    if ((ULONGLONG)Size.AvailableAllocationUnits.QuadPart * Size.SectorsPerAllocationUnit * Size.BytesPerSector < Needed)
    {
        DPRINT1("Not enough room for the copies of the hives (%I64u bytes needed)\n", Needed);
        return STATUS_DISK_FULL;
    }
    return STATUS_SUCCESS;
}

/*
 * The installation directory comes from the boot entry of the old system and
 * has no length limit. A name cut to fit would name another file, the hive
 * itself at worst, so every path used here is built once before anything is
 * deleted, renamed or copied.
 */
static NTSTATUS
CheckHivePaths(
    _In_ PUNICODE_STRING NtSystemRoot)
{
    static const PCWSTR Places[][2] =
    {
        { L"", L"" }, { L"", L".chk" }, { HIVE_BACKUP_DIR, L"" }, { HIVE_BACKUP_NEW, L"" },
        { HIVE_BACKUP_READY, L"" }, { HIVE_BACKUP_OLD, L"" }, { HIVE_BACKUP_DEL, L"" },
        { HIVE_BACKUP_NOW, L"" }
    };
    WCHAR Path[MAX_PATH];
    UINT i, j, k;

    for (i = 0; i < ARRAYSIZE(RegistryHives) + ARRAYSIZE(SecurityRegistryHives); ++i)
    {
        for (j = 0; j < ARRAYSIZE(Places); ++j)
        {
            for (k = 0; k < ARRAYSIZE(HiveExtensions); ++k)
            {
                if (!NT_SUCCESS(BuildConfigPath(Path, NtSystemRoot, Places[j][0], GetInstalledHive(i)->HiveName,
                                                Places[j][1], HiveExtensions[k])))
                {
                    DPRINT1("The path of the hive '%S' is too long\n", GetInstalledHive(i)->HiveName);
                    return STATUS_NAME_TOO_LONG;
                }
            }
        }
    }
    return STATUS_SUCCESS;
}

/* Something that Setup did not put there is in the way */
static BOOLEAN
IsForeignEntry(
    _In_ NTSTATUS Status)
{
    return Status == STATUS_REPARSE_POINT_ENCOUNTERED || Status == STATUS_NOT_A_DIRECTORY ||
           Status == STATUS_DIRECTORY_NOT_EMPTY || Status == STATUS_FILE_IS_A_DIRECTORY;
}

/* Every name a set can have is free or an ordinary directory */
static NTSTATUS
CheckHiveCopyDirectories(
    _In_ PUNICODE_STRING NtSystemRoot,
    _Inout_ PLONG ForeignName)
{
    static const PCWSTR Directories[] =
    {
        HIVE_BACKUP_DIR, HIVE_BACKUP_NEW, HIVE_BACKUP_READY, HIVE_BACKUP_OLD, HIVE_BACKUP_DEL,
        HIVE_BACKUP_NOW
    };
    WCHAR Path[MAX_PATH];
    NTSTATUS Status;
    UINT i;

    for (i = 0; i < ARRAYSIZE(Directories); ++i)
    {
        Status = BuildConfigPath(Path, NtSystemRoot, Directories[i], L"", L"", L"");
        if (NT_SUCCESS(Status))
            Status = QueryCopyDirectory(Path);
        if (!NT_SUCCESS(Status) && Status != STATUS_OBJECT_NAME_NOT_FOUND)
        {
            DPRINT1("'%S' is not an ordinary directory (Status 0x%08lx)\n", Path, Status);
            if (IsForeignEntry(Status))
                *ForeignName = i;
            return Status;
        }
    }

    Status = QueryUpdateMark(NtSystemRoot);
    if (!NT_SUCCESS(Status) && Status != STATUS_OBJECT_NAME_NOT_FOUND)
    {
        if (IsForeignEntry(Status))
            *ForeignName = i;
        return Status;
    }
    return STATUS_SUCCESS;
}

/*
 * Gives upg.ready, a complete and checked set, the name of the kept one. That
 * one becomes the previous set, and the previous set goes only after that. The
 * renames are on the disk when this returns success. Whatever step it stops
 * at, the sets it did not remove are whole, and calling it again while
 * upg.ready is there finishes the work. A flush that fails after a rename that
 * worked takes the way back too; the renames back then meet names that are
 * taken and fail, which loses nothing.
 */
static NTSTATUS
PutHiveCopiesInPlace(
    _In_ PUNICODE_STRING NtSystemRoot)
{
    WCHAR Kept[MAX_PATH], Ready[MAX_PATH], Old[MAX_PATH], Del[MAX_PATH];
    BOOLEAN HadKept = FALSE, HadOld = FALSE;
    NTSTATUS Status;

    Status = BuildConfigPath(Kept, NtSystemRoot, HIVE_BACKUP_DIR, L"", L"", L"");
    if (NT_SUCCESS(Status))
        Status = BuildConfigPath(Ready, NtSystemRoot, HIVE_BACKUP_READY, L"", L"", L"");
    if (NT_SUCCESS(Status))
        Status = BuildConfigPath(Old, NtSystemRoot, HIVE_BACKUP_OLD, L"", L"", L"");
    if (NT_SUCCESS(Status))
        Status = BuildConfigPath(Del, NtSystemRoot, HIVE_BACKUP_DEL, L"", L"", L"");
    if (NT_SUCCESS(Status))
        Status = DeleteHiveCopies(NtSystemRoot, HIVE_BACKUP_DEL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (NT_SUCCESS(QueryCopyDirectory(Kept)))
    {
        HadKept = TRUE;
        if (NT_SUCCESS(QueryCopyDirectory(Old)))
        {
            Status = RenameCopyDirectory(NtSystemRoot, Old, Del);
            if (!NT_SUCCESS(Status))
                return Status;
            HadOld = TRUE;
        }
        Status = RenameCopyDirectory(NtSystemRoot, Kept, Old);
        if (!NT_SUCCESS(Status))
            goto Undo;
    }

    Status = RenameCopyDirectory(NtSystemRoot, Ready, Kept);
    if (!NT_SUCCESS(Status))
    {
        if (HadKept)
            RenameCopyDirectory(NtSystemRoot, Old, Kept);
        goto Undo;
    }

    /* What cannot be removed now stops the next update, not this one */
    DeleteHiveCopies(NtSystemRoot, HIVE_BACKUP_DEL);
    return STATUS_SUCCESS;

Undo:
    if (HadOld)
        RenameCopyDirectory(NtSystemRoot, Del, Old);
    return Status;
}

/*
 * Whether one file of an installed hive can be opened for writing. Nothing is
 * written. A read-only attribute, which the update clears, is cleared and put
 * back: one that cannot be cleared is found here.
 */
static NTSTATUS
CheckFileWritable(
    _In_ PCWSTR Path)
{
    FILE_BASIC_INFORMATION Basic, Change;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE Handle, Write;
    BOOLEAN Cleared = FALSE;
    NTSTATUS Status;

    Status = OpenPath(&Handle, Path, FILE_READ_ATTRIBUTES, FILE_OPEN_REPARSE_POINT | FILE_OPEN_FOR_BACKUP_INTENT);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NtQueryInformationFile(Handle, &IoStatusBlock, &Basic, sizeof(Basic), FileBasicInformation);
    NtClose(Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Basic.FileAttributes & FILE_ATTRIBUTE_READONLY)
    {
        Status = OpenPath(&Handle, Path, FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
                          FILE_OPEN_REPARSE_POINT | FILE_OPEN_FOR_BACKUP_INTENT);
        if (!NT_SUCCESS(Status))
            return Status;
        RtlZeroMemory(&Change, sizeof(Change));
        Change.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        Status = NtSetInformationFile(Handle, &IoStatusBlock, &Change, sizeof(Change), FileBasicInformation);
        if (!NT_SUCCESS(Status))
        {
            NtClose(Handle);
            return Status;
        }
        Cleared = TRUE;
    }

    /* As the kernel opens a hive: no access list stops it (restore privilege), another holder does */
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Write, FILE_WRITE_DATA | SYNCHRONIZE, &ObjectAttributes, &IoStatusBlock, 0,
                        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT);
    if (NT_SUCCESS(Status))
        NtClose(Write);

    if (Cleared)
    {
        RtlZeroMemory(&Change, sizeof(Change));
        Change.FileAttributes = Basic.FileAttributes;
        NtSetInformationFile(Handle, &IoStatusBlock, &Change, sizeof(Change), FileBasicInformation);
        NtClose(Handle);
    }
    return Status;
}

/* The files an update writes: the hives it loads, their logs and alternate copies */
static NTSTATUS
CheckHivesWritable(
    _In_ PUNICODE_STRING NtSystemRoot,
    _Out_ PLONG BlockedHive)
{
    WCHAR Path[MAX_PATH];
    NTSTATUS Status;
    UINT i, j;

    for (i = 0; i < ARRAYSIZE(RegistryHives); ++i)
    {
        for (j = 0; j < ARRAYSIZE(HiveExtensions); ++j)
        {
            Status = BuildConfigPath(Path, NtSystemRoot, L"", RegistryHives[i].HiveName, L"", HiveExtensions[j]);
            if (NT_SUCCESS(Status))
                Status = CheckFileWritable(Path);
            if (j != 0 && Status == STATUS_OBJECT_NAME_NOT_FOUND)
                continue;
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("'%S' cannot be opened for writing (Status 0x%08lx)\n", Path, Status);
                *BlockedHive = i;
                return Status;
            }
        }
    }
    return STATUS_SUCCESS;
}

/*
 * While an update is unfinished, the kept set is the one from before it and
 * stays. The new set becomes upg.now, in place of the one of an earlier run.
 * It is the registry as it is now, with whatever that run added already.
 */
static NTSTATUS
PutCurrentCopiesInPlace(
    _In_ PUNICODE_STRING NtSystemRoot)
{
    WCHAR New[MAX_PATH], Now[MAX_PATH], Del[MAX_PATH];
    NTSTATUS Status;

    Status = BuildConfigPath(New, NtSystemRoot, HIVE_BACKUP_NEW, L"", L"", L"");
    if (NT_SUCCESS(Status))
        Status = BuildConfigPath(Now, NtSystemRoot, HIVE_BACKUP_NOW, L"", L"", L"");
    if (NT_SUCCESS(Status))
        Status = BuildConfigPath(Del, NtSystemRoot, HIVE_BACKUP_DEL, L"", L"", L"");
    if (NT_SUCCESS(Status))
        Status = FlushSystemVolume(NtSystemRoot);
    if (!NT_SUCCESS(Status))
        return Status;

    if (NT_SUCCESS(QueryCopyDirectory(Now)))
    {
        Status = RenameCopyDirectory(NtSystemRoot, Now, Del);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    Status = RenameCopyDirectory(NtSystemRoot, New, Now);
    if (NT_SUCCESS(Status))
        DeleteHiveCopies(NtSystemRoot, HIVE_BACKUP_DEL);
    return Status;
}

VOID
RegResetHiveStates(VOID)
{
    UINT i;

    for (i = 0; i < ARRAYSIZE(RegistryHives) + ARRAYSIZE(SecurityRegistryHives); ++i)
        GetInstalledHive(i)->State = Create;
}

/*
 * Whether the base block of a hive says that its last write was completed: the
 * two sequence numbers are equal and the checksum holds.
 */
static BOOLEAN
IsHiveClean(
    _In_ PCWSTR Path)
{
    DECLSPEC_ALIGN(4) UCHAR Block[512];
    PULONG Value = (PULONG)Block;
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER Offset = {{0}};
    HANDLE Handle;
    NTSTATUS Status;
    ULONG Sum = 0;
    UINT i;

    if (!NT_SUCCESS(OpenPath(&Handle, Path, FILE_READ_DATA, FILE_NON_DIRECTORY_FILE)))
        return FALSE;
    Status = NtReadFile(Handle, NULL, NULL, NULL, &IoStatusBlock, Block, sizeof(Block), &Offset, NULL);
    NtClose(Handle);
    if (!NT_SUCCESS(Status) || IoStatusBlock.Information != sizeof(Block))
        return FALSE;

    for (i = 0; i < 127; ++i)
        Sum ^= Value[i];
    if (Sum == MAXULONG)
        --Sum;
    else if (Sum == 0)
        ++Sum;

    /* "regf", Sequence1, Sequence2 ... CheckSum */
    return Value[0] == 0x66676572 && Value[1] == Value[2] && Value[127] == Sum;
}

/* A hive the check could not load, as opposed to a check that could not be made */
static BOOLEAN
IsHiveDamage(
    _In_ NTSTATUS Status)
{
    return !NT_SUCCESS(Status) && Status != STATUS_FILES_OPEN && Status != STATUS_DISK_FULL &&
           Status != STATUS_VOLUME_DIRTY &&
           Status != STATUS_INSUFFICIENT_RESOURCES && Status != STATUS_NO_MEMORY;
}

static NTSTATUS
VerifyTrialHive(
    _In_ PUNICODE_STRING NtSystemRoot,
    _In_ PCWSTR TrialName)
{
    LARGE_INTEGER Offset;
    IO_STATUS_BLOCK IoStatusBlock;
    WCHAR Path[MAX_PATH];
    ULONG BootType = 0;
    HANDLE Handle;
    NTSTATUS Status;

    /* A hive the system healed once keeps the mark of it: only one set by this load counts */
    Status = BuildConfigPath(Path, NtSystemRoot, L"", TrialName, L"", L"");
    if (NT_SUCCESS(Status))
        Status = OpenPath(&Handle, Path, FILE_READ_DATA | FILE_WRITE_DATA, FILE_NON_DIRECTORY_FILE);
    if (!NT_SUCCESS(Status))
        return Status;
    Offset.QuadPart = FIELD_OFFSET(HBASE_BLOCK_TAIL, BootType);
    if (GetPathSize(Path) >= sizeof(HBASE_BLOCK_TAIL))
        Status = NtWriteFile(Handle, NULL, NULL, NULL, &IoStatusBlock, &BootType, sizeof(BootType), &Offset, NULL);
    NtClose(Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = VerifyRegistryHive(NtSystemRoot, TrialName);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The kernel can repair what it loads, by dropping keys or values: that hive is damaged as well */
    Status = OpenPath(&Handle, Path, FILE_READ_DATA, FILE_NON_DIRECTORY_FILE);
    if (NT_SUCCESS(Status))
    {
        Status = NtReadFile(Handle, NULL, NULL, NULL, &IoStatusBlock, &BootType, sizeof(BootType), &Offset, NULL);
        NtClose(Handle);
    }
    /* No answer is not a damaged hive, and not a sound one */
    if (!NT_SUCCESS(Status) || IoStatusBlock.Information != sizeof(BootType))
        return STATUS_FILES_OPEN;
    if (BootType & HIVE_BOOT_TYPE_SELF_HEAL)
    {
        DPRINT1("The hive '%S' was repaired while it was loaded\n", TrialName);
        return STATUS_REGISTRY_CORRUPT;
    }
    return STATUS_SUCCESS;
}

/*
 * The loader starts a system whose SYSTEM hive it cannot use, after a stop in
 * the middle of a write, from the alternate copy: the amd64 loader does not
 * recover that hive from a log. This tries that copy, as config\SYSTEM.chk. FailedStatus is what
 * the hive itself failed with and is returned if there is no alternate copy.
 */
static NTSTATUS
VerifyAlternateHive(
    _In_ PUNICODE_STRING NtSystemRoot,
    _In_ PCWSTR HiveName,
    _In_ PCWSTR TrialName,
    _In_ NTSTATUS FailedStatus)
{
    WCHAR SrcPath[MAX_PATH];
    WCHAR DstPath[MAX_PATH];
    NTSTATUS Status;

    Status = BuildConfigPath(SrcPath, NtSystemRoot, HIVE_BACKUP_NEW, HiveName, L"", L".ALT");
    if (NT_SUCCESS(Status))
        Status = BuildConfigPath(DstPath, NtSystemRoot, L"", HiveName, L".chk", L"");
    if (NT_SUCCESS(Status))
        Status = DeleteRegistryHiveCopy(NtSystemRoot, L"", HiveName, L".chk");
    if (NT_SUCCESS(Status))
        Status = CopyCheckedFile(SrcPath, DstPath);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_MAPPED_FILE_SIZE_ZERO)
        return FailedStatus;
    if (NT_SUCCESS(Status))
        Status = VerifyTrialHive(NtSystemRoot, TrialName);
    return Status;
}

/* Whether there is no file of this name; an empty one is there */
static BOOLEAN
IsHiveAbsent(
    _In_ PUNICODE_STRING NtSystemRoot,
    _In_ PCWSTR HiveName)
{
    WCHAR Path[MAX_PATH];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    FILE_BASIC_INFORMATION Basic;

    if (!NT_SUCCESS(BuildConfigPath(Path, NtSystemRoot, L"", HiveName, L"", L"")))
        return FALSE;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtQueryAttributesFile(&ObjectAttributes, &Basic) == STATUS_OBJECT_NAME_NOT_FOUND;
}

/*
 * Keeps a copy of every hive of an installed system in System32\config\upg and
 * checks that each one loads. A check writes into what it loads, so it loads a
 * further copy: the installed hives are only read.
 *
 * The new set is made in upg.new. Once all five have passed it is put on the
 * disk and renamed upg.ready, and from there into upg (the set upg held becomes
 * upg.old). A run that was stopped on the way is finished by the next one; only
 * a set that never got to upg.ready is thrown away, at a time when nothing has
 * written into the hives it was copied from. While the mark of an update that
 * began to write is there, upg is the set from before it and stays, and the new
 * set becomes upg.now: there is a copy of the hives as they are before any run
 * writes into them.
 *
 * Fails when there is no room for the copies (STATUS_DISK_FULL), when the
 * installation path is too long (STATUS_NAME_TOO_LONG), when SAM and SECURITY
 * are both absent (STATUS_HIVES_NO_SECURITY), when a hive cannot be copied or
 * does not load, or when SYSTEM is not to be written before the installed
 * system was started and shut down (STATUS_VOLUME_DIRTY). DamagedHive is the
 * index (SYSTEM, SOFTWARE, DEFAULT, SAM, SECURITY) of a hive that is missing,
 * empty or does not load, and -1 for any other failure. BlockedHive is the index
 * of a hive that loads but of which a file cannot be opened for writing, and -1
 * for any other failure. ForeignName is the index
 * (upg, upg.new, upg.ready, upg.old, upg.del, upg.now,
 * upg.begun) of a name that holds something
 * Setup did not put there, and -1 for any other failure. The hive states change
 * only when all five passed. Nothing stays loaded, unless unloading a further
 * copy failed.
 */
NTSTATUS
VerifyRegistryHives(
    IN PUNICODE_STRING NtSystemRoot,
    OUT PLONG DamagedHive,
    OUT PLONG ForeignName,
    OUT PLONG BlockedHive)
{
    const UINT Count = ARRAYSIZE(RegistryHives) + ARRAYSIZE(SecurityRegistryHives);
    WCHAR TrialName[MAX_PATH];
    WCHAR Kept[MAX_PATH], New[MAX_PATH], Ready[MAX_PATH];
    NTSTATUS Status, DeleteStatus;
    BOOLEAN PrivilegeSet[2] = {FALSE, FALSE};
    UINT i;

    *DamagedHive = -1;
    *ForeignName = -1;
    *BlockedHive = -1;
    RegResetHiveStates();

    /* Acquire restore privilege */
    Status = RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &PrivilegeSet[0]);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE) failed (Status 0x%08lx)\n", Status);
        /* Exit prematurely here.... */
        return Status;
    }

    /* Acquire backup privilege */
    Status = RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, TRUE, FALSE, &PrivilegeSet[1]);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE) failed (Status 0x%08lx)\n", Status);
        RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, PrivilegeSet[0], FALSE, &PrivilegeSet[0]);
        /* Exit prematurely here.... */
        return Status;
    }

    Status = CheckHivePaths(NtSystemRoot);
    if (NT_SUCCESS(Status))
        Status = CheckHiveCopyDirectories(NtSystemRoot, ForeignName);
    if (NT_SUCCESS(Status))
        Status = BuildConfigPath(New, NtSystemRoot, HIVE_BACKUP_NEW, L"", L"", L"");
    if (NT_SUCCESS(Status))
        Status = BuildConfigPath(Ready, NtSystemRoot, HIVE_BACKUP_READY, L"", L"", L"");
    if (NT_SUCCESS(Status))
        Status = BuildConfigPath(Kept, NtSystemRoot, HIVE_BACKUP_DIR, L"", L"", L"");
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* LSASS makes these two when the installation is finished: if neither is there, it never was */
    if (IsHiveAbsent(NtSystemRoot, SecurityRegistryHives[0].HiveName) &&
        IsHiveAbsent(NtSystemRoot, SecurityRegistryHives[1].HiveName))
    {
        Status = STATUS_HIVES_NO_SECURITY;
        goto Quit;
    }

    /* What earlier runs left behind, before the room is measured */
    Status = DeleteHiveCopies(NtSystemRoot, HIVE_BACKUP_NEW);
    if (IsForeignEntry(Status))
        *ForeignName = 1;
    if (NT_SUCCESS(Status))
    {
        Status = DeleteHiveCopies(NtSystemRoot, HIVE_BACKUP_DEL);
        if (IsForeignEntry(Status))
            *ForeignName = 4;
    }
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* A finished set that an earlier run did not get into its place */
    if (NT_SUCCESS(QueryCopyDirectory(Ready)))
    {
        Status = PutHiveCopiesInPlace(NtSystemRoot);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    for (i = 0; NT_SUCCESS(Status) && i < Count; ++i)
        Status = DeleteRegistryHiveCopy(NtSystemRoot, L"", GetInstalledHive(i)->HiveName, L".chk");
    if (NT_SUCCESS(Status))
        Status = CheckHiveCopyRoom(NtSystemRoot);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = SetupCreateDirectory(New);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* All copies first: nothing is loaded before every one is there */
    for (i = 0; i < Count; ++i)
    {
        PCWSTR HiveName = GetInstalledHive(i)->HiveName;

        Status = CopyRegistryHive(NtSystemRoot, L"", HIVE_BACKUP_NEW, HiveName, L"");
        if (!NT_SUCCESS(Status))
        {
            if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_MAPPED_FILE_SIZE_ZERO)
                *DamagedHive = i;
            goto Cleanup;
        }
    }

    for (i = 0; i < Count; ++i)
    {
        PHIVE_LIST_ENTRY Hive = GetInstalledHive(i);

        if (FAILED(RtlStringCchPrintfW(TrialName, ARRAYSIZE(TrialName), L"%s.chk", Hive->HiveName)))
        {
            Status = STATUS_NAME_TOO_LONG;
            goto Cleanup;
        }

        Status = CopyRegistryHive(NtSystemRoot, HIVE_BACKUP_NEW, L"", Hive->HiveName, L".chk");
        if (NT_SUCCESS(Status))
        {
            Status = VerifyTrialHive(NtSystemRoot, TrialName);
            /*
             * An update writes into the installed hive. A log brings the other
             * hives up to date as at boot; SYSTEM has none that the amd64 loader
             * would use, so it is written only if it is whole by itself.
             */
            if (!_wcsicmp(Hive->HiveName, L"SYSTEM"))
            {
                WCHAR Copy[MAX_PATH];
                BOOLEAN Whole = NT_SUCCESS(Status) &&
                                NT_SUCCESS(BuildConfigPath(Copy, NtSystemRoot, HIVE_BACKUP_NEW,
                                                           Hive->HiveName, L"", L"")) &&
                                IsHiveClean(Copy);

                if (IsHiveDamage(Status))
                    Status = VerifyAlternateHive(NtSystemRoot, Hive->HiveName, TrialName, Status);
                /* The system starts, but has to be started before it is written */
                if (NT_SUCCESS(Status) && !Whole)
                    Status = STATUS_VOLUME_DIRTY;
            }
            /* A hive that stays loaded, or running out of room or memory, says nothing about the hive */
            if (IsHiveDamage(Status))
            {
                DPRINT1("Registry hive '%S' is damaged (Status 0x%08lx)\n", Hive->HiveName, Status);
                *DamagedHive = i;
            }
        }
        DeleteStatus = DeleteRegistryHiveCopy(NtSystemRoot, L"", Hive->HiveName, L".chk");
        if (NT_SUCCESS(Status))
            Status = DeleteStatus;

        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }

    /* The trial loads read copies: whether the installed files can be written shows only here */
    Status = CheckHivesWritable(NtSystemRoot, BlockedHive);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    if (NT_SUCCESS(QueryUpdateMark(NtSystemRoot)) && NT_SUCCESS(QueryCopyDirectory(Kept)))
    {
        DPRINT1("An update began to write the registry and did not finish: the kept set stays\n");
        Status = PutCurrentCopiesInPlace(NtSystemRoot);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }
    else
    {
        /* The set is complete and checked: on the disk first, then the name that says so */
        Status = FlushSystemVolume(NtSystemRoot);
        if (NT_SUCCESS(Status))
            Status = RenameCopyDirectory(NtSystemRoot, New, Ready);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
        Status = PutHiveCopiesInPlace(NtSystemRoot);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    for (i = 0; i < Count; ++i)
        GetInstalledHive(i)->State = Update;
    goto Quit;

Cleanup:
    DeleteHiveCopies(NtSystemRoot, HIVE_BACKUP_NEW);

Quit:
    /* Remove restore and backup privileges */
    RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, PrivilegeSet[1], FALSE, &PrivilegeSet[1]);
    RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, PrivilegeSet[0], FALSE, &PrivilegeSet[0]);

    return Status;
}

/*
 * Keys of the new installation whose descriptor differs from what they inherit on Windows 10.
 * They are created here, empty and with the descriptor, before the INF files fill the hives:
 * AddReg then opens the existing key. Only keys the INF files define, or that the service which
 * fills them later opens as existing, are listed (HKLM relative paths, one component at a time).
 */
typedef struct _SD_OVERRIDE
{
    PCWSTR Path;
    ULONG Template;
} SD_OVERRIDE;

static const SD_OVERRIDE SdOverrides[] =
{
    /*
     * ControlSet001, Services and Hardware Profiles get their descriptors last, set on the keys (SdFinal): the two
     * are created first here, with nothing to name, so that the keys below them exist under them.
     */
    { L"SYSTEM\\ControlSet001\\Services", REGSD_T_COUNT },
    { L"SYSTEM\\ControlSet001\\Hardware Profiles", REGSD_T_COUNT },
    { L"SYSTEM\\ControlSet001\\Services\\EventLog", REGSD_T_EVENTLOG },
    /*
     * Keys Windows 10 does not hold as an auto-inherited copy of their hive root's DACL (parents first,
     * so that a key made on the way is not left without it). Their ACEs are the root's as inherited here.
     */
    { L"SOFTWARE\\Microsoft", REGSD_T_INHPLAIN },
    { L"SOFTWARE\\Microsoft\\Windows", REGSD_T_INHPLAIN },
    { L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion", REGSD_T_INHPAI },
    { L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", REGSD_T_INHPAI },
    { L"SOFTWARE\\Microsoft\\Windows NT", REGSD_T_INHPLAIN },
    { L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", REGSD_T_INHPAI },
    { L"SYSTEM\\Select", REGSD_T_INHPLAIN },
    { L"SYSTEM\\Setup", REGSD_T_INHPLAIN },
    { L"SYSTEM\\ControlSet001\\Control", REGSD_T_INHPLAIN },
    { L"SYSTEM\\ControlSet001\\Control\\Lsa", REGSD_T_INHPAI },
    { L"SYSTEM\\ControlSet001\\Control\\Session Manager", REGSD_T_INHPLAIN },
    { L"SYSTEM\\ControlSet001\\Enum", REGSD_T_INHPLAIN },
    { L"SYSTEM\\ControlSet001\\Services\\Tcpip", REGSD_T_INHPAI },
#ifdef _M_AMD64
    /* The 32-bit view (Wow6432Node): the same keys as in the 64-bit one, with the same flags (Windows 10) */
    { L"SOFTWARE\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion", REGSD_T_INHPAI },
    { L"SOFTWARE\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall", REGSD_T_INHPAI },
    { L"SOFTWARE\\Wow6432Node\\Microsoft\\Windows NT\\CurrentVersion", REGSD_T_INHPAI },
#endif
    /* below the keys above, which it would otherwise create without their descriptor on the way */
    { L"SOFTWARE\\Policies", REGSD_T_POLICIES },
    { L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Schedule\\TaskCache", REGSD_T_TASKCACHE },
};

/* Descriptors set on keys that exist by then (see the end of CreateOverrideKeys) */
static const struct
{
    PCWSTR Path;
    ULONG Template;
    BOOLEAN AutoInherit;
} SdFinal[] =
{
    { L"SYSTEM\\ControlSet001\\Services", REGSD_T_INHAI, TRUE },
    { L"SYSTEM\\ControlSet001\\Hardware Profiles", REGSD_T_INHAI, TRUE },
    { L"SYSTEM\\ControlSet001", REGSD_T_INHPLAIN, FALSE },
};

static VOID
CreateOverrideKeys(
    _In_ BOOLEAN ExistingSystem)
{
    UINT i;
    ULONG Length;
    UCHAR Sd[REGSD_MAX_ACES * 80];
    WCHAR Path[MAX_PATH];
    UNICODE_STRING KeyName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE Parent, Key;
    PWCHAR Component, Next;
    NTSTATUS Status;

    for (i = 0; i < ARRAYSIZE(SdOverrides); ++i)
    {
        /* REGSD_T_COUNT: the key is only created, with what it inherits */
        Length = RegSdBuild(SdOverrides[i].Template, NULL, Sd, sizeof(Sd));
        if ((!Length && SdOverrides[i].Template != REGSD_T_COUNT) || wcslen(SdOverrides[i].Path) >= ARRAYSIZE(Path))
            continue;
        wcscpy(Path, SdOverrides[i].Path);

        /* an installed system's key that is there is left alone, whatever access it grants */
        if (ExistingSystem)
        {
            RtlInitUnicodeString(&KeyName, Path);
            InitializeObjectAttributes(&ObjectAttributes,
                                       &KeyName,
                                       OBJ_CASE_INSENSITIVE,
                                       RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle,
                                       NULL);
            if (RegistryIsThere(&ObjectAttributes, NULL))
                continue;
        }

        Parent = RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle;
        for (Component = Path; Component; Component = Next)
        {
            Next = wcschr(Component, L'\\');
            if (Next)
                *Next++ = UNICODE_NULL;

            RtlInitUnicodeString(&KeyName, Component);
            InitializeObjectAttributes(&ObjectAttributes,
                                       &KeyName,
                                       OBJ_CASE_INSENSITIVE,
                                       Parent,
                                       /* the descriptor goes on the last key only */
                                       (Next || !Length) ? NULL : (PSECURITY_DESCRIPTOR)Sd);
            Key = NULL;
            Status = NtCreateKey(&Key,
                                 KEY_ALL_ACCESS,
                                 &ObjectAttributes,
                                 0,
                                 NULL,
                                 REG_OPTION_NON_VOLATILE,
                                 NULL);
            /* a key on the way that is there only has to be passed */
            if (!NT_SUCCESS(Status) && ExistingSystem)
                Status = NtOpenKey(&Key, MAXIMUM_ALLOWED, &ObjectAttributes);
            if (Parent != RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle)
                NtClose(Parent);
            if (!NT_SUCCESS(Status))
            {
                RegistryWriteFailed(SdOverrides[i].Path, NULL, Status);
                Parent = NULL;
                break;
            }
            Parent = Key;
        }
        if (Parent && Parent != RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle)
            NtClose(Parent);
    }

    /*
     * ControlSet001 (and CurrentControlSet, its link) holds a plain copy of the hive root's DACL on Windows 10
     * (control 0x8004), while Services and Hardware Profiles are auto-inherited and hold their own copy (0x8404).
     * They are stored as a descriptor set on the key (a create does not store what a key inherits): Services and
     * Hardware Profiles first, so that the keys below them never take the plain flags. Only the DACL is written,
     * and its ACEs are those the key had.
     */
    /* the keys of an installed system keep the descriptors they have */
    for (i = 0; !ExistingSystem && i < ARRAYSIZE(SdFinal); ++i)
    {
        Length = RegSdBuild(SdFinal[i].Template, NULL, Sd, sizeof(Sd));
        if (!Length)
            continue;
        if (SdFinal[i].AutoInherit)
            Sd[3] |= 0x01; /* SE_DACL_AUTO_INHERIT_REQ (0x0100): the control word stays auto-inherited */

        RtlInitUnicodeString(&KeyName, SdFinal[i].Path);
        InitializeObjectAttributes(&ObjectAttributes,
                                   &KeyName,
                                   OBJ_CASE_INSENSITIVE,
                                   RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle,
                                   NULL);
        Status = NtOpenKey(&Key, READ_CONTROL | WRITE_DAC, &ObjectAttributes);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("NtOpenKey(%S) failed (Status 0x%08lx)\n", SdFinal[i].Path, Status);
            continue;
        }
        Status = NtSetSecurityObject(Key, DACL_SECURITY_INFORMATION, (PSECURITY_DESCRIPTOR)Sd);
        if (!NT_SUCCESS(Status))
            DPRINT1("NtSetSecurityObject(%S) failed (Status 0x%08lx)\n", SdFinal[i].Path, Status);
        NtClose(Key);
    }
}

/* The control set an installed system boots with (SYSTEM\Select\Default), 1 if that cannot be read */
static ULONG
GetDefaultControlSet(VOID)
{
    UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"SYSTEM\\Select");
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"Default");
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE KeyHandle;
    ULONG Length, Set = 1;

    InitializeObjectAttributes(&ObjectAttributes,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE,
                               RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle,
                               NULL);
    if (!NT_SUCCESS(NtOpenKey(&KeyHandle, KEY_QUERY_VALUE, &ObjectAttributes)))
        return Set;
    if (NT_SUCCESS(NtQueryValueKey(KeyHandle, &ValueName, KeyValuePartialInformation, Info, sizeof(Buffer), &Length)) &&
        Info->Type == REG_DWORD && Info->DataLength == sizeof(ULONG))
    {
        Set = *(PULONG)Info->Data;
        if (Set < 1 || Set > 999)
            Set = 1;
    }
    NtClose(KeyHandle);
    return Set;
}

/*
 * A hive whose file, log or alternate copy is read-only does not load for
 * writing. A failure here shows when the hive is loaded.
 */
static VOID
ClearReadOnlyHives(
    _In_ PUNICODE_STRING NtSystemRoot)
{
    FILE_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK IoStatusBlock;
    WCHAR Path[MAX_PATH];
    HANDLE Handle;
    UINT i, j;

    for (i = 0; i < ARRAYSIZE(RegistryHives); ++i)
    {
        for (j = 0; j < ARRAYSIZE(HiveExtensions); ++j)
        {
            if (!NT_SUCCESS(BuildConfigPath(Path, NtSystemRoot, L"", RegistryHives[i].HiveName,
                                            L"", HiveExtensions[j])) ||
                !NT_SUCCESS(OpenPath(&Handle, Path, FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
                                     FILE_OPEN_REPARSE_POINT | FILE_OPEN_FOR_BACKUP_INTENT)))
            {
                continue;
            }
            if (NT_SUCCESS(NtQueryInformationFile(Handle, &IoStatusBlock, &Basic, sizeof(Basic),
                                                  FileBasicInformation)) &&
                (Basic.FileAttributes & FILE_ATTRIBUTE_READONLY))
            {
                SetNormalAttributes(Handle);
            }
            NtClose(Handle);
        }
    }
}

NTSTATUS
RegInitializeRegistry(
    IN PUNICODE_STRING NtSystemRoot,
    IN BOOLEAN UpdateExisting)
{
    NTSTATUS Status;
    HANDLE KeyHandle;
    UNICODE_STRING KeyName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    BOOLEAN PrivilegeSet[3] = {FALSE, FALSE, FALSE};
    ULONG Disposition;
    UINT i;
    UCHAR ClassesSd[REGSD_MAX_ACES * 80];

    /* Acquire restore privilege */
    Status = RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &PrivilegeSet[0]);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE) failed (Status 0x%08lx)\n", Status);
        /* Exit prematurely here.... */
        return Status;
    }

    /* Acquire backup privilege */
    Status = RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, TRUE, FALSE, &PrivilegeSet[1]);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE) failed (Status 0x%08lx)\n", Status);
        RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, PrivilegeSet[0], FALSE, &PrivilegeSet[0]);
        /* Exit prematurely here.... */
        return Status;
    }

    RegistryMissingOnly = UpdateExisting;
    RegistryValuesAdded = 0;
    RegistryFailures = 0;

    /* Before the first load of an installed hive: a load can already write it */
    if (UpdateExisting)
    {
        Status = MarkUpdateBegun(NtSystemRoot);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Cannot mark the start of the registry update (Status 0x%08lx)\n", Status);
            goto Quit;
        }
        ClearReadOnlyHives(NtSystemRoot);
    }

    /*
     * The root descriptors of the hives carry a (NULL) SACL, as on Windows, and a
     * descriptor with a SACL is only accepted from a caller holding the security privilege.
     */
    Status = RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, TRUE, FALSE, &PrivilegeSet[2]);
    if (!NT_SUCCESS(Status))
        DPRINT1("RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE) failed (Status 0x%08lx)\n", Status);

    /*
     * Create the template proto-hive for each hive: its key is saved as the hive's root, so
     * it is created with the descriptor of that hive's root key (the Windows 10 one).
     *
     * Use a dummy root key name:
     * - On 2k/XP/2k3, this is "$$$PROTO.HIV"
     * - On Vista+, this is "CMI-CreateHive{guid}"
     * See https://github.com/libyal/winreg-kb/blob/main/docs/sources/windows-registry/Files.md
     * for more information.
     */
    for (i = 0; i < ARRAYSIZE(RegistryHives); ++i)
    {
        UCHAR RootSd[512];

        if (RegistryHives[i].State != Create && RegistryHives[i].State != Repair)
            continue;

        RtlInitUnicodeString(&KeyName, L"\\Registry\\Machine\\SYSTEM\\$$$PROTO.HIV");
        InitializeObjectAttributes(&ObjectAttributes,
                                   &KeyName,
                                   OBJ_CASE_INSENSITIVE,
                                   NULL,
                                   RegSdBuild(RegistryHives[i].SdTemplate, NULL, RootSd, sizeof(RootSd)) ?
                                       (PSECURITY_DESCRIPTOR)RootSd : NULL);
        Status = NtCreateKey(&KeyHandle,
                             KEY_ALL_ACCESS,
                             &ObjectAttributes,
                             0,
                             NULL,
                             REG_OPTION_NON_VOLATILE,
                             NULL);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("NtCreateKey() failed to create the proto-hive (Status %lx)\n", Status);
            goto Quit;
        }
        NtFlushKey(KeyHandle);

        Status = CreateRegistryFile(NtSystemRoot,
                                    RegistryHives[i].HiveName,
                                    RegistryHives[i].State != Repair, // RegistryHives[i].State == Create,
                                    KeyHandle);

        /* That is now done, remove the proto-hive */
        NtDeleteKey(KeyHandle);
        NtClose(KeyHandle);

        if (!NT_SUCCESS(Status))
        {
            DPRINT1("CreateRegistryFile(%S) failed, Status 0x%08lx\n", RegistryHives[i].HiveName, Status);
            /* Exit prematurely here.... */
            goto Quit;
        }
    }


    /*
     * Prepare the registry root keys. Since we cannot create real registry keys
     * inside the master keys (\Registry, \Registry\Machine or \Registry\User),
     * we need to perform some SymLink tricks instead.
     */

    /* Our offline HKLM '\Registry\Machine' is inside '\Registry\Machine\SYSTEM\USetup_Machine' */
    RtlInitUnicodeString(&KeyName, RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].MountPoint);
    InitializeObjectAttributes(&ObjectAttributes,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);
    KeyHandle = NULL;
    Status = NtCreateKey(&KeyHandle,
                         KEY_ALL_ACCESS,
                         &ObjectAttributes,
                         0,
                         NULL,
                    // FIXME: Using REG_OPTION_VOLATILE works OK on Windows,
                    // but I need to check whether it works OK on ReactOS too.
                         REG_OPTION_NON_VOLATILE, // REG_OPTION_VOLATILE,
                         &Disposition);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtCreateKey(%wZ) failed (Status 0x%08lx)\n", &KeyName, Status);
        if (UpdateExisting)
            goto Quit;
    }
    RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle = KeyHandle;

    /* Our offline HKU '\Registry\User' is inside '\Registry\Machine\SYSTEM\USetup_User' */
    RtlInitUnicodeString(&KeyName, RootKeys[GetPredefKeyIndex(HKEY_USERS)].MountPoint);
    InitializeObjectAttributes(&ObjectAttributes,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);
    KeyHandle = NULL;
    Status = NtCreateKey(&KeyHandle,
                         KEY_ALL_ACCESS,
                         &ObjectAttributes,
                         0,
                         NULL,
                    // FIXME: Using REG_OPTION_VOLATILE works OK on Windows,
                    // but I need to check whether it works OK on ReactOS too.
                         REG_OPTION_NON_VOLATILE, // REG_OPTION_VOLATILE,
                         &Disposition);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtCreateKey(%wZ) failed (Status 0x%08lx)\n", &KeyName, Status);
        if (UpdateExisting)
            goto Quit;
    }
    RootKeys[GetPredefKeyIndex(HKEY_USERS)].Handle = KeyHandle;


    /*
     * Now properly mount the offline hive files
     */
    for (i = 0; i < ARRAYSIZE(RegistryHives); ++i)
    {
        // if (RegistryHives[i].State != Create && RegistryHives[i].State != Repair)
            // continue;

        RegistryHives[i].Mounted = FALSE;
        if (RegistryHives[i].State == Create || RegistryHives[i].State == Repair || UpdateExisting)
        {
            Status = ConnectRegistry(NULL,
                                     RegistryHives[i].HiveRegistryPath,
                                     NtSystemRoot,
                                     RegistryHives[i].HiveName
                                     /* SystemSecurity, sizeof(SystemSecurity) */);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("ConnectRegistry(%S) failed, Status 0x%08lx\n",
                        RegistryHives[i].HiveName, Status);
                if (UpdateExisting)
                    goto Quit;
            }
            RegistryHives[i].Mounted = TRUE;

            /* Create the registry symlink to this key */
            Status = CreateSymLinkKey(RootKeys[GetPredefKeyIndex(RegistryHives[i].PredefKeyHandle)].Handle,
                                      RegistryHives[i].RegSymLink,
                                      RegistryHives[i].HiveRegistryPath);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("CreateSymLinkKey(%S) failed, Status 0x%08lx\n",
                        RegistryHives[i].RegSymLink, Status);
            }
            /* At an update the lines of this hive would go nowhere. "Name exists" is no link either */
            if (UpdateExisting && Status != STATUS_SUCCESS)
            {
                if (NT_SUCCESS(Status))
                    Status = STATUS_OBJECT_NAME_COLLISION;
                goto Quit;
            }
        }
        else
        {
            /* Create *DUMMY* volatile hives just to make the update procedure working */

            RtlInitUnicodeString(&KeyName, RegistryHives[i].RegSymLink);
            InitializeObjectAttributes(&ObjectAttributes,
                                       &KeyName,
                                       OBJ_CASE_INSENSITIVE,
                                       RootKeys[GetPredefKeyIndex(RegistryHives[i].PredefKeyHandle)].Handle,
                                       NULL);
            KeyHandle = NULL;
            Status = NtCreateKey(&KeyHandle,
                                 KEY_ALL_ACCESS,
                                 &ObjectAttributes,
                                 0,
                                 NULL,
                            // FIXME: Using REG_OPTION_VOLATILE works OK on Windows,
                            // but I need to check whether it works OK on ReactOS too.
                                 REG_OPTION_NON_VOLATILE, // REG_OPTION_VOLATILE,
                                 &Disposition);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("NtCreateKey(%wZ) failed (Status 0x%08lx)\n", &KeyName, Status);
                // return Status;
            }
            NtClose(KeyHandle);
        }
    }


    /* HKCU is a handle to 'HKU\.DEFAULT' */
#if 0
    RtlInitUnicodeString(&KeyName, L".DEFAULT");
    InitializeObjectAttributes(&ObjectAttributes,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE,
                               RootKeys[GetPredefKeyIndex(HKEY_USERS)].Handle,
                               NULL);
#else
    RtlInitUnicodeString(&KeyName, RootKeys[GetPredefKeyIndex(HKEY_CURRENT_USER)].MountPoint);
    InitializeObjectAttributes(&ObjectAttributes,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);
#endif
    KeyHandle = NULL;
    Status = NtOpenKey(&KeyHandle,
                       KEY_ALL_ACCESS,
                       &ObjectAttributes);
    /* an installed key may grant less: what is missing below it is then counted line by line */
    if (!NT_SUCCESS(Status) && UpdateExisting)
        Status = NtOpenKey(&KeyHandle, MAXIMUM_ALLOWED, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtOpenKey(%wZ) failed (Status %lx)\n", &KeyName, Status);
        if (UpdateExisting)
            goto Quit;
    }
    RootKeys[GetPredefKeyIndex(HKEY_CURRENT_USER)].Handle = KeyHandle;


    /* HKCR is a handle to 'HKLM\Software\Classes' */
#if 0
    RtlInitUnicodeString(&KeyName, L"Software\\Classes");
    InitializeObjectAttributes(&ObjectAttributes,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE,
                               RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle,
                               NULL);
#else
    RtlInitUnicodeString(&KeyName, RootKeys[GetPredefKeyIndex(HKEY_CLASSES_ROOT)].MountPoint);
    /* Windows 10: HKLM\SOFTWARE\Classes is protected and auto-inherited (created here, so it gets it here) */
    InitializeObjectAttributes(&ObjectAttributes,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               RegSdBuild(REGSD_T_INHPAI, NULL, ClassesSd, sizeof(ClassesSd)) ?
                                   (PSECURITY_DESCRIPTOR)ClassesSd : NULL);
#endif
    KeyHandle = NULL;
    /* We use NtCreateKey instead of NtOpenKey because Software\Classes doesn't exist originally */
    Status = NtCreateKey(&KeyHandle,
                         KEY_ALL_ACCESS,
                         &ObjectAttributes,
                         0,
                         NULL,
                         REG_OPTION_NON_VOLATILE,
                         &Disposition);
    if (!NT_SUCCESS(Status) && UpdateExisting)
    {
        Disposition = REG_OPENED_EXISTING_KEY;
        Status = NtOpenKey(&KeyHandle, MAXIMUM_ALLOWED, &ObjectAttributes);
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtCreateKey(%wZ) failed (Status %lx)\n", &KeyName, Status);
        if (UpdateExisting)
            goto Quit;
    }
    else
    {
        DPRINT("NtCreateKey() succeeded to %s the %wZ key (Status %lx)\n",
               Disposition == REG_CREATED_NEW_KEY ? "create" : /* REG_OPENED_EXISTING_KEY */ "open",
               &KeyName, Status);
    }
    RootKeys[GetPredefKeyIndex(HKEY_CLASSES_ROOT)].Handle = KeyHandle;


    Status = STATUS_SUCCESS;


    /* Create the 'HKLM\SYSTEM\ControlSet001' key */
    // REGISTRY_SETUP_MACHINE L"SYSTEM\\ControlSet001"
    RtlInitUnicodeString(&KeyName, L"SYSTEM\\ControlSet001");
    InitializeObjectAttributes(&ObjectAttributes,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE,
                               RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle,
                               NULL);
    KeyHandle = NULL; /* the handle of HKCR is still in it */
    Status = NtCreateKey(&KeyHandle,
                         KEY_ALL_ACCESS,
                         &ObjectAttributes,
                         0,
                         NULL,
                         REG_OPTION_NON_VOLATILE,
                         &Disposition);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtCreateKey() failed to create the ControlSet001 key (Status %lx)\n", Status);
        if (UpdateExisting && !RegistryIsThere(&ObjectAttributes, NULL))
            goto Quit;
    }
    else
    {
        DPRINT("NtCreateKey() succeeded to %s the ControlSet001 key (Status %lx)\n",
               Disposition == REG_CREATED_NEW_KEY ? "create" : /* REG_OPENED_EXISTING_KEY */ "open",
               Status);
    }
    NtClose(KeyHandle);

    /* Create the 'HKLM\SYSTEM\CurrentControlSet' symlink */
    {
        WCHAR Target[ARRAYSIZE(REGISTRY_SETUP_MACHINE) + 32];

        RtlStringCchPrintfW(Target, ARRAYSIZE(Target), REGISTRY_SETUP_MACHINE L"SYSTEM\\ControlSet%03lu",
                            UpdateExisting ? GetDefaultControlSet() : 1UL);
        Status = CreateSymLinkKey(RootKeys[GetPredefKeyIndex(HKEY_LOCAL_MACHINE)].Handle,
                                  L"SYSTEM\\CurrentControlSet",
                                  Target);
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("CreateSymLinkKey(CurrentControlSet) failed, Status 0x%08lx\n", Status);
    }
    /* an ordinary key of that name would take every line of the control set */
    if (UpdateExisting && Status != STATUS_SUCCESS)
    {
        if (NT_SUCCESS(Status))
            Status = STATUS_OBJECT_NAME_COLLISION;
        goto Quit;
    }


    /* The keys whose descriptor is not the inherited one */
    CreateOverrideKeys(UpdateExisting);

    Status = STATUS_SUCCESS;


Quit:
    /* Remove the security, restore and backup privileges */
    RtlAdjustPrivilege(SE_SECURITY_PRIVILEGE, PrivilegeSet[2], FALSE, &PrivilegeSet[2]);
    RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, PrivilegeSet[1], FALSE, &PrivilegeSet[1]);
    RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, PrivilegeSet[0], FALSE, &PrivilegeSet[0]);

    return Status;
}

/* Writes a loaded hive of the installed system to its file */
static NTSTATUS
FlushHive(
    _In_ PCWSTR MountPoint)
{
    UNICODE_STRING KeyName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE KeyHandle;
    NTSTATUS Status;

    RtlInitUnicodeString(&KeyName, MountPoint);
    InitializeObjectAttributes(&ObjectAttributes, &KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    /* a flush asks for no right: whatever the root of the installed hive grants will do */
    Status = NtOpenKey(&KeyHandle, MAXIMUM_ALLOWED, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NtFlushKey(KeyHandle);
    NtClose(KeyHandle);
    return Status;
}

NTSTATUS
RegCleanupRegistry(
    IN PUNICODE_STRING NtSystemRoot)
{
    NTSTATUS Status;
    HANDLE KeyHandle;
    UNICODE_STRING KeyName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    BOOLEAN PrivilegeSet[2] = {FALSE, FALSE};
    UINT i;
    WCHAR SrcPath[MAX_PATH];
    WCHAR DstPath[MAX_PATH];
    NTSTATUS Result = STATUS_SUCCESS;
    BOOLEAN Updating = RegistryMissingOnly;

    /* Acquire restore privilege */
    Status = RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &PrivilegeSet[0]);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE) failed (Status 0x%08lx)\n", Status);
        /* Exit prematurely here.... */
        return Status;
    }

    /* Acquire backup privilege */
    Status = RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, TRUE, FALSE, &PrivilegeSet[1]);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE) failed (Status 0x%08lx)\n", Status);
        RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, PrivilegeSet[0], FALSE, &PrivilegeSet[0]);
        /* Exit prematurely here.... */
        return Status;
    }

    /* What the update added has to reach the files */
    for (i = 0; Updating && i < ARRAYSIZE(RegistryHives); ++i)
    {
        if (!RegistryHives[i].Mounted)
            continue;
        Status = FlushHive(RegistryHives[i].HiveRegistryPath);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Cannot write the hive '%S' (Status 0x%08lx)\n", RegistryHives[i].HiveName, Status);
            Result = Status;
        }
    }

    if (Updating)
        DPRINT1("Update of the registry: %lu values added\n", RegistryValuesAdded);
    RegistryMissingOnly = FALSE;

    /*
     * To keep the running system clean we need first to remove the symlinks
     * we have created and then unmounting the hives. Finally we delete the
     * master registry keys.
     */

    for (i = 0; i < ARRAYSIZE(RegistryHives); ++i)
    {
        if (RegistryHives[i].Mounted)
        {
            RegistryHives[i].Mounted = FALSE;

            /* Delete the registry symlink to this key */
            Status = DeleteSymLinkKey(RootKeys[GetPredefKeyIndex(RegistryHives[i].PredefKeyHandle)].Handle,
                                      RegistryHives[i].RegSymLink);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("DeleteSymLinkKey(%S) failed, Status 0x%08lx\n",
                        RegistryHives[i].RegSymLink, Status);
            }

            /* Unmount the hive */
            Status = DisconnectRegistry(NULL,
                                        RegistryHives[i].HiveRegistryPath,
                                        1 /* REG_FORCE_UNLOAD */);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("Unmounting '%S' failed\n", RegistryHives[i].HiveRegistryPath);
                if (Updating)
                    Result = Status;
            }

            /* Switch the hive state to 'Update' */
            RegistryHives[i].State = Update;
        }
        else
        {
            /* Delete the *DUMMY* volatile hives created for the update procedure */

            RtlInitUnicodeString(&KeyName, RegistryHives[i].RegSymLink);
            InitializeObjectAttributes(&ObjectAttributes,
                                       &KeyName,
                                       OBJ_CASE_INSENSITIVE,
                                       RootKeys[GetPredefKeyIndex(RegistryHives[i].PredefKeyHandle)].Handle,
                                       NULL);
            KeyHandle = NULL;
            Status = NtOpenKey(&KeyHandle,
                               DELETE,
                               &ObjectAttributes);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("NtOpenKey(%wZ) failed, Status 0x%08lx\n", &KeyName, Status);
                // return;
            }

            NtDeleteKey(KeyHandle);
            NtClose(KeyHandle);
        }
    }

    /*
     * FIXME: Once force-unloading keys is correctly fixed, I'll fix
     * this code that closes some of the registry keys that were opened
     * inside the hives we've just unmounted above...
     */

    /* Remove the registry root keys */
    for (i = 0; i < ARRAYSIZE(RootKeys); ++i)
    {
        if (RootKeys[i].Handle)
        {
            /**/NtFlushKey(RootKeys[i].Handle);/**/ // FIXME: Why does it hang? Answer: because we have some problems in CMAPI!
            NtDeleteKey(RootKeys[i].Handle);
            NtClose(RootKeys[i].Handle);
            RootKeys[i].Handle = NULL;
        }
    }

    //
    // RegBackupRegistry()
    //
    /* Now backup the hives into .sav files */
    for (i = 0; i < ARRAYSIZE(RegistryHives); ++i)
    {
        if (RegistryHives[i].State != Create && RegistryHives[i].State != Repair)
            continue;

        CombinePaths(SrcPath, ARRAYSIZE(SrcPath), 3,
                     NtSystemRoot->Buffer, L"System32\\config", RegistryHives[i].HiveName);
        RtlStringCchCopyW(DstPath, ARRAYSIZE(DstPath), SrcPath);
        RtlStringCchCatW(DstPath, ARRAYSIZE(DstPath), L".sav");

        DPRINT1("Copy hive: %S ==> %S\n", SrcPath, DstPath);
        Status = SetupCopyFile(SrcPath, DstPath, FALSE);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("SetupCopyFile() failed (Status %lx)\n", Status);
            // return Status;
        }
    }

    /* Remove restore and backup privileges */
    RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, PrivilegeSet[1], FALSE, &PrivilegeSet[1]);
    RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, PrivilegeSet[0], FALSE, &PrivilegeSet[0]);

    return Result;
}

/* EOF */
