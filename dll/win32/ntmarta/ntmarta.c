/*
 * ReactOS MARTA provider
 * Copyright (C) 2005 - 2006 ReactOS Team
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */
/*
 * PROJECT:         ReactOS MARTA provider
 * FILE:            lib/ntmarta/ntmarta.c
 * PURPOSE:         ReactOS MARTA provider
 * PROGRAMMER:      Thomas Weidenmueller <w3seek@reactos.com>
 *
 * UPDATE HISTORY:
 *      07/26/2005  Created
 */

#include "ntmarta.h"

#define NDEBUG
#include <debug.h>

HINSTANCE hDllInstance;

/* FIXME: Vista+ API */
VOID
WINAPI
SetSecurityAccessMask(IN SECURITY_INFORMATION SecurityInformation,
                      OUT LPDWORD DesiredAccess)
{
    *DesiredAccess = 0;

    if (SecurityInformation & (OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                               LABEL_SECURITY_INFORMATION))
        *DesiredAccess |= WRITE_OWNER;

    if (SecurityInformation & DACL_SECURITY_INFORMATION)
        *DesiredAccess |= WRITE_DAC;

    if (SecurityInformation & SACL_SECURITY_INFORMATION)
        *DesiredAccess |= ACCESS_SYSTEM_SECURITY;
}

/* FIXME: Vista+ API */
VOID
WINAPI
QuerySecurityAccessMask(IN SECURITY_INFORMATION SecurityInformation,
                        OUT LPDWORD DesiredAccess)
{
    *DesiredAccess = 0;

    if (SecurityInformation & (OWNER_SECURITY_INFORMATION |
                               GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
                               LABEL_SECURITY_INFORMATION))
    {
        *DesiredAccess |= READ_CONTROL;
    }

    if (SecurityInformation & SACL_SECURITY_INFORMATION)
        *DesiredAccess |= ACCESS_SYSTEM_SECURITY;
}

static ACCESS_MODE
AccpGetAceAccessMode(IN PACE_HEADER AceHeader)
{
    ACCESS_MODE Mode = NOT_USED_ACCESS;

    switch (AceHeader->AceType)
    {
        case ACCESS_ALLOWED_ACE_TYPE:
        case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
        case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE:
        case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
            Mode = GRANT_ACCESS;
            break;

        case ACCESS_DENIED_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_OBJECT_ACE_TYPE:
            Mode = DENY_ACCESS;
            break;

        case SYSTEM_AUDIT_ACE_TYPE:
        case SYSTEM_AUDIT_CALLBACK_ACE_TYPE:
        case SYSTEM_AUDIT_CALLBACK_OBJECT_ACE_TYPE:
        case SYSTEM_AUDIT_OBJECT_ACE_TYPE:
            if (AceHeader->AceFlags & FAILED_ACCESS_ACE_FLAG)
                Mode = SET_AUDIT_FAILURE;
            else if (AceHeader->AceFlags & SUCCESSFUL_ACCESS_ACE_FLAG)
                Mode = SET_AUDIT_SUCCESS;
            break;
    }

    return Mode;
}

static UINT
AccpGetAceStructureSize(IN PACE_HEADER AceHeader)
{
    UINT Size = 0;

    switch (AceHeader->AceType)
    {
        case ACCESS_ALLOWED_ACE_TYPE:
        case ACCESS_DENIED_ACE_TYPE:
            Size = FIELD_OFFSET(ACCESS_ALLOWED_ACE,
                                SidStart);
            break;
        case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_ACE_TYPE:
            Size = FIELD_OFFSET(ACCESS_ALLOWED_CALLBACK_ACE,
                                SidStart);
            break;
        case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
        {
            PACCESS_ALLOWED_CALLBACK_OBJECT_ACE Ace = (PACCESS_ALLOWED_CALLBACK_OBJECT_ACE)AceHeader;
            Size = FIELD_OFFSET(ACCESS_ALLOWED_CALLBACK_OBJECT_ACE,
                                ObjectType);
            if (Ace->Flags & ACE_OBJECT_TYPE_PRESENT)
                Size += sizeof(Ace->ObjectType);
            if (Ace->Flags & ACE_INHERITED_OBJECT_TYPE_PRESENT)
                Size += sizeof(Ace->InheritedObjectType);
            break;
        }
        case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_OBJECT_ACE_TYPE:
        {
            PACCESS_ALLOWED_OBJECT_ACE Ace = (PACCESS_ALLOWED_OBJECT_ACE)AceHeader;
            Size = FIELD_OFFSET(ACCESS_ALLOWED_OBJECT_ACE,
                                ObjectType);
            if (Ace->Flags & ACE_OBJECT_TYPE_PRESENT)
                Size += sizeof(Ace->ObjectType);
            if (Ace->Flags & ACE_INHERITED_OBJECT_TYPE_PRESENT)
                Size += sizeof(Ace->InheritedObjectType);
            break;
        }

        case SYSTEM_AUDIT_ACE_TYPE:
            Size = FIELD_OFFSET(SYSTEM_AUDIT_ACE,
                                SidStart);
            break;
        case SYSTEM_AUDIT_CALLBACK_ACE_TYPE:
            Size = FIELD_OFFSET(SYSTEM_AUDIT_CALLBACK_ACE,
                                SidStart);
            break;
        case SYSTEM_AUDIT_CALLBACK_OBJECT_ACE_TYPE:
        {
            PSYSTEM_AUDIT_CALLBACK_OBJECT_ACE Ace = (PSYSTEM_AUDIT_CALLBACK_OBJECT_ACE)AceHeader;
            Size = FIELD_OFFSET(SYSTEM_AUDIT_CALLBACK_OBJECT_ACE,
                                ObjectType);
            if (Ace->Flags & ACE_OBJECT_TYPE_PRESENT)
                Size += sizeof(Ace->ObjectType);
            if (Ace->Flags & ACE_INHERITED_OBJECT_TYPE_PRESENT)
                Size += sizeof(Ace->InheritedObjectType);
            break;
        }
        case SYSTEM_AUDIT_OBJECT_ACE_TYPE:
        {
            PSYSTEM_AUDIT_OBJECT_ACE Ace = (PSYSTEM_AUDIT_OBJECT_ACE)AceHeader;
            Size = FIELD_OFFSET(SYSTEM_AUDIT_OBJECT_ACE,
                                ObjectType);
            if (Ace->Flags & ACE_OBJECT_TYPE_PRESENT)
                Size += sizeof(Ace->ObjectType);
            if (Ace->Flags & ACE_INHERITED_OBJECT_TYPE_PRESENT)
                Size += sizeof(Ace->InheritedObjectType);
            break;
        }

        case SYSTEM_MANDATORY_LABEL_ACE_TYPE:
            Size = FIELD_OFFSET(SYSTEM_MANDATORY_LABEL_ACE,
                                SidStart);
            break;
    }

    return Size;
}

static PSID
AccpGetAceSid(IN PACE_HEADER AceHeader)
{
    return (PSID)((ULONG_PTR)AceHeader + AccpGetAceStructureSize(AceHeader));
}

static ACCESS_MASK
AccpGetAceAccessMask(IN PACE_HEADER AceHeader)
{
    return *((PACCESS_MASK)(AceHeader + 1));
}

static BOOL
AccpIsObjectAce(IN PACE_HEADER AceHeader)
{
    BOOL Ret;

    switch (AceHeader->AceType)
    {
        case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
        case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_OBJECT_ACE_TYPE:
        case SYSTEM_AUDIT_CALLBACK_OBJECT_ACE_TYPE:
        case SYSTEM_AUDIT_OBJECT_ACE_TYPE:
            Ret = TRUE;
            break;

        default:
            Ret = FALSE;
            break;
    }

    return Ret;
}

static DWORD
AccpGetTrusteeObjects(IN PTRUSTEE_W Trustee,
                      OUT GUID *pObjectTypeGuid  OPTIONAL,
                      OUT GUID *pInheritedObjectTypeGuid  OPTIONAL)
{
    DWORD Ret;

    switch (Trustee->TrusteeForm)
    {
        case TRUSTEE_IS_OBJECTS_AND_NAME:
        {
            POBJECTS_AND_NAME_W pOan = (POBJECTS_AND_NAME_W)Trustee->ptstrName;

            /* pOan->ObjectsPresent should always be 0 here because a previous
               call to AccpGetTrusteeSid should have rejected these trustees
               already. */
            ASSERT(pOan->ObjectsPresent == 0);

            Ret = pOan->ObjectsPresent;
            break;
        }

        case TRUSTEE_IS_OBJECTS_AND_SID:
        {
            POBJECTS_AND_SID pOas = (POBJECTS_AND_SID)Trustee->ptstrName;

            if (pObjectTypeGuid != NULL && pOas->ObjectsPresent & ACE_OBJECT_TYPE_PRESENT)
                *pObjectTypeGuid = pOas->ObjectTypeGuid;

            if (pInheritedObjectTypeGuid != NULL && pOas->ObjectsPresent & ACE_INHERITED_OBJECT_TYPE_PRESENT)
                *pInheritedObjectTypeGuid = pOas->InheritedObjectTypeGuid;

            Ret = pOas->ObjectsPresent;
            break;
        }

        default:
            /* Any other trustee forms have no objects attached... */
            Ret = 0;
            break;
    }

    return Ret;
}

static DWORD
AccpCalcNeededAceSize(IN PSID Sid,
                      IN DWORD ObjectsPresent)
{
    DWORD Ret;

    Ret = sizeof(ACE) + GetLengthSid(Sid);

    /* This routine calculates the generic size of the ACE needed.
       If no objects are present it is assumed that only a standard
       ACE is to be created. */

    if (ObjectsPresent & ACE_OBJECT_TYPE_PRESENT)
        Ret += sizeof(GUID);
    if (ObjectsPresent & ACE_INHERITED_OBJECT_TYPE_PRESENT)
        Ret += sizeof(GUID);

    if (ObjectsPresent != 0)
        Ret += sizeof(DWORD); /* Include the Flags member to make it an object ACE */

    return Ret;
}

static GUID*
AccpGetObjectAceObjectType(IN PACE_HEADER AceHeader)
{
    GUID *ObjectType = NULL;

    switch (AceHeader->AceType)
    {
        case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
        {
            PACCESS_ALLOWED_CALLBACK_OBJECT_ACE Ace = (PACCESS_ALLOWED_CALLBACK_OBJECT_ACE)AceHeader;
            if (Ace->Flags & ACE_OBJECT_TYPE_PRESENT)
                ObjectType = &Ace->ObjectType;
            break;
        }
        case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_OBJECT_ACE_TYPE:
        {
            PACCESS_ALLOWED_OBJECT_ACE Ace = (PACCESS_ALLOWED_OBJECT_ACE)AceHeader;
            if (Ace->Flags & ACE_OBJECT_TYPE_PRESENT)
                ObjectType = &Ace->ObjectType;
            break;
        }

        case SYSTEM_AUDIT_CALLBACK_OBJECT_ACE_TYPE:
        {
            PSYSTEM_AUDIT_CALLBACK_OBJECT_ACE Ace = (PSYSTEM_AUDIT_CALLBACK_OBJECT_ACE)AceHeader;
            if (Ace->Flags & ACE_OBJECT_TYPE_PRESENT)
                ObjectType = &Ace->ObjectType;
            break;
        }
        case SYSTEM_AUDIT_OBJECT_ACE_TYPE:
        {
            PSYSTEM_AUDIT_OBJECT_ACE Ace = (PSYSTEM_AUDIT_OBJECT_ACE)AceHeader;
            if (Ace->Flags & ACE_OBJECT_TYPE_PRESENT)
                ObjectType = &Ace->ObjectType;
            break;
        }
    }

    return ObjectType;
}

static GUID*
AccpGetObjectAceInheritedObjectType(IN PACE_HEADER AceHeader)
{
    GUID *ObjectType = NULL;

    switch (AceHeader->AceType)
    {
        case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
        {
            PACCESS_ALLOWED_CALLBACK_OBJECT_ACE Ace = (PACCESS_ALLOWED_CALLBACK_OBJECT_ACE)AceHeader;
            if (Ace->Flags & ACE_INHERITED_OBJECT_TYPE_PRESENT)
            {
                if (Ace->Flags & ACE_OBJECT_TYPE_PRESENT)
                    ObjectType = &Ace->InheritedObjectType;
                else
                    ObjectType = &Ace->ObjectType;
            }
            break;
        }
        case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_OBJECT_ACE_TYPE:
        {
            PACCESS_ALLOWED_OBJECT_ACE Ace = (PACCESS_ALLOWED_OBJECT_ACE)AceHeader;
            if (Ace->Flags & ACE_INHERITED_OBJECT_TYPE_PRESENT)
            {
                if (Ace->Flags & ACE_OBJECT_TYPE_PRESENT)
                    ObjectType = &Ace->InheritedObjectType;
                else
                    ObjectType = &Ace->ObjectType;
            }
            break;
        }

        case SYSTEM_AUDIT_CALLBACK_OBJECT_ACE_TYPE:
        {
            PSYSTEM_AUDIT_CALLBACK_OBJECT_ACE Ace = (PSYSTEM_AUDIT_CALLBACK_OBJECT_ACE)AceHeader;
            if (Ace->Flags & ACE_INHERITED_OBJECT_TYPE_PRESENT)
            {
                if (Ace->Flags & ACE_OBJECT_TYPE_PRESENT)
                    ObjectType = &Ace->InheritedObjectType;
                else
                    ObjectType = &Ace->ObjectType;
            }
            break;
        }
        case SYSTEM_AUDIT_OBJECT_ACE_TYPE:
        {
            PSYSTEM_AUDIT_OBJECT_ACE Ace = (PSYSTEM_AUDIT_OBJECT_ACE)AceHeader;
            if (Ace->Flags & ACE_INHERITED_OBJECT_TYPE_PRESENT)
            {
                if (Ace->Flags & ACE_OBJECT_TYPE_PRESENT)
                    ObjectType = &Ace->InheritedObjectType;
                else
                    ObjectType = &Ace->ObjectType;
            }
            break;
        }
    }

    return ObjectType;
}

static DWORD
AccpOpenLSAPolicyHandle(IN LPWSTR SystemName,
                        IN ACCESS_MASK DesiredAccess,
                        OUT PLSA_HANDLE pPolicyHandle)
{
    LSA_OBJECT_ATTRIBUTES LsaObjectAttributes = {0};
    LSA_UNICODE_STRING LsaSystemName, *psn;
    SIZE_T SystemNameLength;
    NTSTATUS Status;

    if (SystemName != NULL && SystemName[0] != L'\0')
    {
        SystemNameLength = wcslen(SystemName);
        if (SystemNameLength > UNICODE_STRING_MAX_CHARS)
        {
            return ERROR_INVALID_PARAMETER;
        }

        LsaSystemName.Buffer = SystemName;
        LsaSystemName.Length = (USHORT)SystemNameLength * sizeof(WCHAR);
        LsaSystemName.MaximumLength = LsaSystemName.Length + sizeof(WCHAR);
        psn = &LsaSystemName;
    }
    else
    {
        psn = NULL;
    }

    Status = LsaOpenPolicy(psn,
                           &LsaObjectAttributes,
                           DesiredAccess,
                           pPolicyHandle);
    if (!NT_SUCCESS(Status))
        return LsaNtStatusToWinError(Status);

    return ERROR_SUCCESS;
}

static LPWSTR
AccpGetTrusteeName(IN PTRUSTEE_W Trustee)
{
    switch (Trustee->TrusteeForm)
    {
        case TRUSTEE_IS_NAME:
            return Trustee->ptstrName;

        case TRUSTEE_IS_OBJECTS_AND_NAME:
            return ((POBJECTS_AND_NAME_W)Trustee->ptstrName)->ptstrName;

        default:
            return NULL;
    }
}

static DWORD
AccpLookupCurrentUser(OUT PSID *ppSid)
{
    DWORD Ret;
    CHAR Buffer[sizeof(TOKEN_USER) + sizeof(SID) + sizeof(DWORD)*SID_MAX_SUB_AUTHORITIES];
    DWORD Length;
    HANDLE Token;
    PSID pSid;

    *ppSid = NULL;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_READ, TRUE, &Token))
    {
        Ret = GetLastError();
        if (Ret != ERROR_NO_TOKEN)
        {
            return Ret;
        }

        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_READ, &Token))
        {
            return GetLastError();
        }
    }

    Length = sizeof(Buffer);
    if (!GetTokenInformation(Token, TokenUser, Buffer, Length, &Length))
    {
        Ret = GetLastError();
        CloseHandle(Token);
        return Ret;
    }
    CloseHandle(Token);

    pSid = ((PTOKEN_USER)Buffer)->User.Sid;
    Length = GetLengthSid(pSid);
    *ppSid = LocalAlloc(LMEM_FIXED, Length);
    if (!*ppSid)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    CopyMemory(*ppSid, pSid, Length);

    return ERROR_SUCCESS;
}

static DWORD
AccpLookupSidByName(IN LSA_HANDLE PolicyHandle,
                    IN LPWSTR Name,
                    OUT PSID *pSid)
{
    NTSTATUS Status;
    LSA_UNICODE_STRING LsaNames[1];
    PLSA_REFERENCED_DOMAIN_LIST ReferencedDomains = NULL;
    PLSA_TRANSLATED_SID2 TranslatedSid = NULL;
    DWORD SidLen;
    SIZE_T NameLength;
    DWORD Ret = ERROR_SUCCESS;

    NameLength = wcslen(Name);
    if (NameLength > UNICODE_STRING_MAX_CHARS)
    {
        return ERROR_INVALID_PARAMETER;
    }

    LsaNames[0].Buffer = Name;
    LsaNames[0].Length = (USHORT)NameLength * sizeof(WCHAR);
    LsaNames[0].MaximumLength = LsaNames[0].Length + sizeof(WCHAR);

    Status = LsaLookupNames2(PolicyHandle,
                             0,
                             sizeof(LsaNames) / sizeof(LsaNames[0]),
                             LsaNames,
                             &ReferencedDomains,
                             &TranslatedSid);

    if (!NT_SUCCESS(Status))
        return LsaNtStatusToWinError(Status);

    if (TranslatedSid->Use == SidTypeUnknown || TranslatedSid->Use == SidTypeInvalid)
    {
        Ret = LsaNtStatusToWinError(STATUS_NONE_MAPPED); /* FIXME- what error code? */
        goto Cleanup;
    }

    SidLen = GetLengthSid(TranslatedSid->Sid);
    ASSERT(SidLen != 0);

    *pSid = LocalAlloc(LMEM_FIXED, (SIZE_T)SidLen);
    if (*pSid != NULL)
    {
        if (!CopySid(SidLen,
                     *pSid,
                     TranslatedSid->Sid))
        {
            Ret = GetLastError();

            LocalFree((HLOCAL)*pSid);
            *pSid = NULL;
        }
    }
    else
        Ret = ERROR_NOT_ENOUGH_MEMORY;

Cleanup:
    LsaFreeMemory(ReferencedDomains);
    LsaFreeMemory(TranslatedSid);

    return Ret;
}


static DWORD
AccpGetTrusteeSid(IN PTRUSTEE_W Trustee,
                  IN OUT PLSA_HANDLE pPolicyHandle,
                  OUT PSID *ppSid,
                  OUT BOOL *Allocated)
{
    DWORD Ret = ERROR_SUCCESS;
    LPWSTR TrusteeName;

    *ppSid = NULL;
    *Allocated = FALSE;

    /* Windows ignores this */
#if 0
    if (Trustee->pMultipleTrustee || Trustee->MultipleTrusteeOperation != NO_MULTIPLE_TRUSTEE)
    {
        /* This is currently not supported */
        return ERROR_INVALID_PARAMETER;
    }
#endif

    switch (Trustee->TrusteeForm)
    {
        case TRUSTEE_IS_OBJECTS_AND_NAME:
            if (((POBJECTS_AND_NAME_W)Trustee->ptstrName)->ObjectsPresent != 0)
            {
                /* This is not supported as there is no way to interpret the
                   strings provided, and we need GUIDs for the ACEs... */
                Ret = ERROR_INVALID_PARAMETER;
                break;
            }
            /* fall through */

        case TRUSTEE_IS_NAME:
            /* The operation is ignored for a SID trustee, but a name trustee that asks to impersonate is
             * refused (measured on Windows Server 2022: advapi32_winetest security test_SetEntriesInAclW) */
            if (Trustee->TrusteeForm == TRUSTEE_IS_NAME &&
                Trustee->MultipleTrusteeOperation == TRUSTEE_IS_IMPERSONATE)
            {
                Ret = ERROR_INVALID_PARAMETER;
                break;
            }

            TrusteeName = AccpGetTrusteeName(Trustee);
            if (!wcscmp(TrusteeName, L"CURRENT_USER"))
            {
                Ret = AccpLookupCurrentUser(ppSid);
                if (Ret == ERROR_SUCCESS)
                {
                    ASSERT(*ppSid != NULL);
                    *Allocated = TRUE;
                }
                break;
            }

            if (*pPolicyHandle == NULL)
            {
                Ret = AccpOpenLSAPolicyHandle(NULL, /* FIXME - always local? */
                                              POLICY_LOOKUP_NAMES,
                                              pPolicyHandle);
                if (Ret != ERROR_SUCCESS)
                    return Ret;

                ASSERT(*pPolicyHandle != NULL);
            }

            Ret = AccpLookupSidByName(*pPolicyHandle,
                                      TrusteeName,
                                      ppSid);
            if (Ret == ERROR_SUCCESS)
            {
                ASSERT(*ppSid != NULL);
                *Allocated = TRUE;
            }
            break;

        case TRUSTEE_IS_OBJECTS_AND_SID:
            *ppSid = ((POBJECTS_AND_SID)Trustee->ptstrName)->pSid;
            break;

        case TRUSTEE_IS_SID:
            *ppSid = (PSID)Trustee->ptstrName;
            break;

        default:
            Ret = ERROR_INVALID_PARAMETER;
            break;
    }

    return Ret;
}


/*
 * Registry keys: DACL auto-inheritance.
 *
 * A key's stored descriptor knows nothing of what its parent passes on. Like Windows, a DACL set
 * through here is merged with the inheritable ACEs of the parent (they carry INHERITED_ACE and the
 * descriptor SE_DACL_AUTO_INHERITED, unless the caller protects the DACL), and the change goes down
 * to the existing subkeys. A query marks the ACEs that are the parent's inheritable ones.
 * RegSetKeySecurity itself stays a plain set.
 */

#ifndef SEF_DACL_AUTO_INHERIT
#define SEF_DACL_AUTO_INHERIT 0x01
#endif

#define ACCP_MAX_KEY_DEPTH 520

NTSYSAPI
NTSTATUS
NTAPI
RtlNewSecurityObjectEx(IN PSECURITY_DESCRIPTOR ParentDescriptor,
                       IN PSECURITY_DESCRIPTOR CreatorDescriptor,
                       OUT PSECURITY_DESCRIPTOR *NewDescriptor,
                       IN LPGUID ObjectType,
                       IN BOOLEAN IsDirectoryObject,
                       IN ULONG AutoInheritFlags,
                       IN HANDLE Token,
                       IN PGENERIC_MAPPING GenericMapping);

/* GENERIC_EXECUTE on a key is 0x20039 (KEY_EXECUTE | KEY_CREATE_LINK) as in the kernel's key mapping and on Windows */
static GENERIC_MAPPING AccpKeyMapping = { KEY_READ, KEY_WRITE, KEY_EXECUTE | KEY_CREATE_LINK, KEY_ALL_ACCESS };

/* The descriptor of a key (LocalAlloc, self-relative), or NULL. The key is reopened for READ_CONTROL if it lacks it. */
static PSECURITY_DESCRIPTOR
AccpQueryKeySd(IN HKEY Key,
               IN SECURITY_INFORMATION Info)
{
    PSECURITY_DESCRIPTOR Sd;
    HKEY Reopened = NULL;
    DWORD Size = 0x200, Needed, Ret;
    BOOL Retried = FALSE;

    for (;;)
    {
        Sd = LocalAlloc(LMEM_FIXED, Size);
        if (Sd == NULL)
            break;
        Needed = Size;
        Ret = RegGetKeySecurity(Reopened ? Reopened : Key, Info, Sd, &Needed);
        if (Ret == ERROR_SUCCESS)
            goto Done;
        LocalFree(Sd);
        Sd = NULL;
        if (Ret == ERROR_INSUFFICIENT_BUFFER && Needed > Size)
        {
            Size = Needed;
            continue;
        }
        if (Ret == ERROR_ACCESS_DENIED && !Retried &&
            RegOpenKeyExW(Key, L"", REG_OPTION_OPEN_LINK, READ_CONTROL, &Reopened) == ERROR_SUCCESS)
        {
            Retried = TRUE;
            continue;
        }
        break;
    }
Done:
    if (Reopened != NULL)
        RegCloseKey(Reopened);
    return Sd;
}

/*
 * The descriptor of the parent of a key, found through the key's NT name. NULL when there is none to
 * inherit from or it cannot be read.
 *
 * ForSet: the parent of a hive root (\REGISTRY\MACHINE\<hive>, \REGISTRY\USER\<sid>) is the root of its
 * class, which passes on its ACEs to the hive root as it does on Windows (measured on Windows Server 2022: a
 * loaded hive's root gets the inheritable ACEs of HKLM, and its subkeys follow). Without ForSet (the reporting
 * of inherited ACEs of a Get) only keys below a hive root have a parent.
 * Unreadable: set to TRUE when a parent exists by name but the access to its descriptor is denied (the key is
 * below a key whose owner or DACL shuts the caller out): the caller then inherits nothing from it, as on Windows.
 */
static PSECURITY_DESCRIPTOR
AccpQueryParentKeySd(IN HKEY Key,
                     IN BOOLEAN ForSet,
                     OUT PBOOLEAN Unreadable OPTIONAL)
{
    HKEY Reopened = NULL;
    PKEY_NAME_INFORMATION Name = NULL;
    PSECURITY_DESCRIPTOR Sd = NULL;
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING ParentName;
    HANDLE Parent = NULL;
    ULONG Size = 0x200, Length, Components = 0, i;
    NTSTATUS Status;
    PWCHAR Last;

    if (Unreadable != NULL)
        *Unreadable = FALSE;
    if (RegOpenKeyExW(Key, L"", REG_OPTION_OPEN_LINK, READ_CONTROL, &Reopened) != ERROR_SUCCESS)
        return NULL;

    for (;;)
    {
        Name = (PKEY_NAME_INFORMATION)LocalAlloc(LMEM_FIXED, Size);
        if (Name == NULL)
            goto Cleanup;
        Status = NtQueryKey(Reopened, KeyNameInformation, Name, Size, &Length);
        if (NT_SUCCESS(Status))
            break;
        LocalFree(Name);
        Name = NULL;
        if ((Status != STATUS_BUFFER_OVERFLOW && Status != STATUS_BUFFER_TOO_SMALL) || Length <= Size)
            goto Cleanup;
        Size = Length;
    }

    /* the parent is three components deep at least (\REGISTRY\MACHINE\SOFTWARE is the first), two for a hive root of a Set */
    Length = Name->NameLength / sizeof(WCHAR);
    Last = NULL;
    for (i = 0; i < Length; i++)
    {
        if (Name->Name[i] == L'\\')
        {
            Last = &Name->Name[i];
            if (i != 0)
                Components++;
        }
    }
    if (Last == NULL || Last == Name->Name || Components < (ForSet ? 2 : 3))
        goto Cleanup;

    ParentName.Buffer = Name->Name;
    ParentName.Length = ParentName.MaximumLength = (USHORT)((Last - Name->Name) * sizeof(WCHAR));
    InitializeObjectAttributes(&Attributes, &ParentName, OBJ_CASE_INSENSITIVE | OBJ_OPENLINK, NULL, NULL);
    Status = NtOpenKey(&Parent, READ_CONTROL, &Attributes);
    if (!NT_SUCCESS(Status))
    {
        /* only a refusal counts: any other failure (no memory, a vanished parent) says nothing about the parent */
        if (Unreadable != NULL && Status == STATUS_ACCESS_DENIED)
            *Unreadable = TRUE;
        goto Cleanup;
    }

    Size = 0x200;
    for (;;)
    {
        Sd = LocalAlloc(LMEM_FIXED, Size);
        if (Sd == NULL)
            break;
        Status = NtQuerySecurityObject(Parent,
                                       OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                       Sd,
                                       Size,
                                       &Length);
        if (NT_SUCCESS(Status))
            break;
        LocalFree(Sd);
        Sd = NULL;
        if (Status != STATUS_BUFFER_TOO_SMALL || Length <= Size)
        {
            if (Unreadable != NULL && Status == STATUS_ACCESS_DENIED)
                *Unreadable = TRUE;
            break;
        }
        Size = Length;
    }

Cleanup:
    if (Parent != NULL)
        NtClose(Parent);
    if (Name != NULL)
        LocalFree(Name);
    RegCloseKey(Reopened);
    return Sd;
}

/*
 * A descriptor with an empty DACL (LocalAlloc, self-relative): what a key inherits from a parent the caller
 * cannot read. NULL on a failure.
 */
static PSECURITY_DESCRIPTOR
AccpCreateEmptyParentSd(VOID)
{
    SECURITY_DESCRIPTOR Absolute;
    ACL Empty;
    PSECURITY_DESCRIPTOR Relative = NULL;
    DWORD Size = 0;

    if (!InitializeAcl(&Empty, sizeof(Empty), ACL_REVISION) ||
        !InitializeSecurityDescriptor(&Absolute, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&Absolute, TRUE, &Empty, FALSE))
        return NULL;
    MakeSelfRelativeSD(&Absolute, NULL, &Size);
    if (Size == 0)
        return NULL;
    Relative = LocalAlloc(LMEM_FIXED, Size);
    if (Relative != NULL && !MakeSelfRelativeSD(&Absolute, Relative, &Size))
    {
        LocalFree(Relative);
        Relative = NULL;
    }
    return Relative;
}

/*
 * What Windows leaves out of the DACL of a key it merges the parent's ACEs into, and so out of what the key passes on
 * (measured on Windows 10 22H2 and Windows Server 2022, identical): the ACEs flagged inherited are taken in order, and
 * an ACE X is judged against the inherited ACEs before it that have the same type and SID (explicit ACEs of the key
 * never count: the key keeps an explicit ACE and the equal inherited one):
 *  - X is covered for the key if it is inherit-only itself, or the earlier ACEs that are effective for the key
 *    (not inherit-only) have together every access bit of its mask;
 *  - X is covered for the subkeys if, for each way it passes on, the earlier ACEs that pass on that way have
 *    together every bit of its mask: CONTAINER_INHERIT_ACE against the earlier CONTAINER_INHERIT_ACE ones,
 *    OBJECT_INHERIT_ACE against the earlier OBJECT_INHERIT_ACE ones (an inherit-only ACE passes on too);
 *  - covered both ways: X is dropped (a repeat, a smaller mask, a copy that only stood for the key, such as the
 *    CREATOR OWNER / CREATOR GROUP copy made with the owner or group of the key);
 *  - covered for the key only: X is kept as an inherit-only ACE, with the flags it has, for what it passes on;
 *  - otherwise X is kept as it is.
 * Never grants or denies anything the DACL did not.
 */
static VOID
AccpDedupInheritedAces(IN OUT PSECURITY_DESCRIPTOR Sd)
{
    PACL Dacl = NULL;
    PACE_HEADER Ace, Earlier;
    BOOL Present, Defaulted;
    DWORD i, j;

    if (!GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) || !Present || Dacl == NULL)
        return;

    for (i = 0; i < Dacl->AceCount; i++)
    {
        PACCESS_ALLOWED_ACE Plain;
        ACCESS_MASK KeyMask = 0, ContainerMask = 0, ObjectMask = 0;
        BOOLEAN KeyCovered, PassCovered;

        if (!GetAce(Dacl, i, (PVOID *)&Ace))
            return;
        if ((Ace->AceType != ACCESS_ALLOWED_ACE_TYPE && Ace->AceType != ACCESS_DENIED_ACE_TYPE) ||
            !(Ace->AceFlags & INHERITED_ACE))
            continue;
        if ((Ace->AceFlags & INHERIT_ONLY_ACE) && !(Ace->AceFlags & (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE)))
            continue;
        Plain = (PACCESS_ALLOWED_ACE)Ace;

        for (j = 0; j < i; j++)
        {
            PACCESS_ALLOWED_ACE PlainEarlier;

            if (!GetAce(Dacl, j, (PVOID *)&Earlier))
                return;
            PlainEarlier = (PACCESS_ALLOWED_ACE)Earlier;
            if (Earlier->AceType != Ace->AceType || !(Earlier->AceFlags & INHERITED_ACE) ||
                !EqualSid((PSID)&PlainEarlier->SidStart, (PSID)&Plain->SidStart))
                continue;
            if (!(Earlier->AceFlags & INHERIT_ONLY_ACE))
                KeyMask |= PlainEarlier->Mask;
            if (Earlier->AceFlags & CONTAINER_INHERIT_ACE)
                ContainerMask |= PlainEarlier->Mask;
            if (Earlier->AceFlags & OBJECT_INHERIT_ACE)
                ObjectMask |= PlainEarlier->Mask;
        }

        KeyCovered = (Ace->AceFlags & INHERIT_ONLY_ACE) || (Plain->Mask & ~KeyMask) == 0;
        PassCovered = (!(Ace->AceFlags & CONTAINER_INHERIT_ACE) || (Plain->Mask & ~ContainerMask) == 0) &&
                      (!(Ace->AceFlags & OBJECT_INHERIT_ACE) || (Plain->Mask & ~ObjectMask) == 0);
        if (!KeyCovered)
            continue;

        if (PassCovered)
        {
            if (!DeleteAce(Dacl, i))
                return;
            i--;
        }
        else
        {
            Ace->AceFlags |= INHERIT_ONLY_ACE;
        }
    }

    /* the ACL ends where its last ACE does */
    {
        PUCHAR End = (PUCHAR)(Dacl + 1);

        for (i = 0; i < Dacl->AceCount; i++)
        {
            if (!GetAce(Dacl, i, (PVOID *)&Ace))
                return;
            End = (PUCHAR)Ace + Ace->AceSize;
        }
        Dacl->AclSize = (WORD)(End - (PUCHAR)Dacl);
    }
}

/*
 * The descriptor Key would get from its parent if the ACEs it has of its own were Explicit and everything
 * else were inherited: its explicit ACEs, then the parent's inheritable ones flagged INHERITED_ACE (ACEs of
 * Explicit that are flagged already are replaced). Without Protected, SE_DACL_AUTO_INHERITED is set.
 */
static NTSTATUS
AccpMergeInheritedDaclEx(IN PSECURITY_DESCRIPTOR ParentSd,
                         IN PSID Owner OPTIONAL,
                         IN PSID Group OPTIONAL,
                         IN PACL Explicit OPTIONAL,
                         IN BOOLEAN Protected,
                         IN BOOLEAN Dedup,
                         IN PGENERIC_MAPPING Mapping,
                         IN BOOLEAN IsDirectory,
                         OUT PSECURITY_DESCRIPTOR *NewSd)
{
    SECURITY_DESCRIPTOR Creator;
    NTSTATUS Status;

    if (!InitializeSecurityDescriptor(&Creator, SECURITY_DESCRIPTOR_REVISION))
        return STATUS_UNSUCCESSFUL;
    if (Owner != NULL && !SetSecurityDescriptorOwner(&Creator, Owner, FALSE))
        return STATUS_UNSUCCESSFUL;
    if (Group != NULL && !SetSecurityDescriptorGroup(&Creator, Group, FALSE))
        return STATUS_UNSUCCESSFUL;
    if (Explicit != NULL && !SetSecurityDescriptorDacl(&Creator, TRUE, Explicit, FALSE))
        return STATUS_UNSUCCESSFUL;
    if (Protected && !SetSecurityDescriptorControl(&Creator, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
        return STATUS_UNSUCCESSFUL;

    Status = RtlNewSecurityObjectEx(ParentSd, &Creator, NewSd, NULL, IsDirectory, SEF_DACL_AUTO_INHERIT, NULL, Mapping);
    if (NT_SUCCESS(Status) && Dedup)
        AccpDedupInheritedAces(*NewSd);
    return Status;
}

/* AccpMergeInheritedDaclEx for a key */
static NTSTATUS
AccpMergeInheritedDacl(IN PSECURITY_DESCRIPTOR ParentSd,
                       IN PSID Owner OPTIONAL,
                       IN PSID Group OPTIONAL,
                       IN PACL Explicit OPTIONAL,
                       IN BOOLEAN Protected,
                       IN BOOLEAN Dedup,
                       OUT PSECURITY_DESCRIPTOR *NewSd)
{
    return AccpMergeInheritedDaclEx(ParentSd, Owner, Group, Explicit, Protected, Dedup, &AccpKeyMapping, TRUE, NewSd);
}

/* TRUE if the ACEs of Dacl flagged INHERITED_ACE form its tail: no explicit ACE follows an inherited one. */
static BOOLEAN
AccpInheritedAcesAreTail(IN PACL Dacl)
{
    PACE_HEADER Ace;
    BOOLEAN Seen = FALSE;
    DWORD i;

    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (!GetAce(Dacl, i, (PVOID *)&Ace))
            return FALSE;
        if (Ace->AceFlags & INHERITED_ACE)
            Seen = TRUE;
        else if (Seen)
            return FALSE;
    }
    return TRUE;
}

/* TRUE if an ACE of Dacl is flagged INHERITED_ACE */
static BOOLEAN
AccpHasInheritedAce(IN PACL Dacl)
{
    PACE_HEADER Ace;
    DWORD i;

    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (!GetAce(Dacl, i, (PVOID *)&Ace))
            return FALSE;
        if (Ace->AceFlags & INHERITED_ACE)
            return TRUE;
    }
    return FALSE;
}

/* TRUE if an ACE that allows access stands ahead of one that denies it */
static BOOLEAN
AccpAllowBeforeDeny(IN PACL Dacl)
{
    PACE_HEADER Ace;
    BOOLEAN SeenAllow = FALSE;
    DWORD i;

    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (!GetAce(Dacl, i, (PVOID *)&Ace))
            return TRUE;
        switch (Ace->AceType)
        {
            case ACCESS_ALLOWED_ACE_TYPE:
            case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
            case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
            case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE:
                SeenAllow = TRUE;
                break;
            case ACCESS_DENIED_ACE_TYPE:
            case ACCESS_DENIED_OBJECT_ACE_TYPE:
            case ACCESS_DENIED_CALLBACK_ACE_TYPE:
            case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
                if (SeenAllow)
                    return TRUE;
                break;
            default:
                break;
        }
    }
    return FALSE;
}

/*
 * A subkey that is not auto-inherited and has no ACE flagged INHERITED_ACE is converted, as on Windows (measured on
 * Windows Server 2022), if its DACL holds every ACE the OLD descriptor of its parent (OldParentSd) passed on to it:
 * those ACEs, compared as explicit ones (INHERITED_ACE ignored), in any order and anywhere in the DACL, are the
 * inherited set. What the parent passed on is what AccpDedupInheritedAces leaves of its ACEs (a repeat is not
 * there, so the key need not hold it; an inherit-only copy that is there must be held, as measured on Windows
 * 10 and Windows Server 2022). Each ACE the parent passed on accounts for one ACE of the DACL (a duplicate stays explicit);
 * the ACEs left over are the explicit ones, and the key gets them plus what the new descriptor of the parent
 * (ParentSd) passes on, exactly as an auto-inherited key does. A parent that passed nothing on is matched by
 * every DACL.
 * It is not converted (the caller flags it protected and auto-inherited, keeping the ACEs) if the DACL has an
 * allow ACE ahead of a deny ACE, or if the DACL it would get has: the merge moves the explicit ACEs to the front
 * and would reorder them against the ACEs taken out. (Neither is checked when the parent passed nothing on.)
 * Returns the explicit ACEs as a LocalAlloc'd ACL (free with LocalFree), or NULL if the key is not converted.
 */
static PACL
AccpMatchOldInheritedSetEx(IN PSECURITY_DESCRIPTOR OldParentSd OPTIONAL,
                           IN PSECURITY_DESCRIPTOR ParentSd,
                           IN PSID Owner OPTIONAL,
                           IN PSID Group OPTIONAL,
                           IN PACL Dacl,
                           IN BOOLEAN Dedup,
                           IN PGENERIC_MAPPING Mapping,
                           IN BOOLEAN IsDirectory)
{
    PSECURITY_DESCRIPTOR Expected = NULL, Merged = NULL;
    PACL ExpectedDacl = NULL, MergedDacl = NULL, Explicit = NULL, Result = NULL;
    PACE_HEADER Ace, Other;
    PBOOLEAN Used = NULL;
    BOOL Present, Defaulted;
    BOOLEAN Passes = FALSE;
    DWORD i, j, ExpectedCount;

    if (OldParentSd == NULL)
        return NULL;

    /* does the old parent pass anything on? (a descriptor that passes nothing on gets the default DACL of the token) */
    if (GetSecurityDescriptorDacl(OldParentSd, &Present, &ExpectedDacl, &Defaulted) && Present && ExpectedDacl != NULL)
    {
        for (i = 0; i < ExpectedDacl->AceCount; i++)
        {
            if (!GetAce(ExpectedDacl, i, (PVOID *)&Other))
                goto Cleanup;
            if (Other->AceFlags & (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE))
                Passes = TRUE;
        }
    }
    ExpectedDacl = NULL;
    if (Passes)
    {
        if (!NT_SUCCESS(AccpMergeInheritedDaclEx(OldParentSd, Owner, Group, NULL, FALSE, Dedup, Mapping, IsDirectory,
                                                 &Expected)) ||
            !GetSecurityDescriptorDacl(Expected, &Present, &ExpectedDacl, &Defaulted))
            goto Cleanup;
    }
    ExpectedCount = (Passes && Present && ExpectedDacl != NULL) ? ExpectedDacl->AceCount : 0;
    /* (measured) nothing to account for: no order is checked, whatever the DACL looks like */
    if (ExpectedCount != 0 && AccpAllowBeforeDeny(Dacl))
        goto Cleanup;

    Used = (PBOOLEAN)LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, Dacl->AceCount + 1);
    Explicit = (PACL)LocalAlloc(LMEM_FIXED, Dacl->AclSize);
    if (Used == NULL || Explicit == NULL)
        goto Cleanup;

    for (i = 0; i < ExpectedCount; i++)
    {
        if (!GetAce(ExpectedDacl, i, (PVOID *)&Other))
            goto Cleanup;
        for (j = 0; j < Dacl->AceCount; j++)
        {
            if (Used[j])
                continue;
            if (!GetAce(Dacl, j, (PVOID *)&Ace))
                goto Cleanup;
            if (Other->AceType == Ace->AceType && Other->AceSize == Ace->AceSize &&
                (Other->AceFlags & ~INHERITED_ACE) == (Ace->AceFlags & ~INHERITED_ACE) &&
                RtlEqualMemory((PUCHAR)Other + sizeof(ACE_HEADER), (PUCHAR)Ace + sizeof(ACE_HEADER),
                               Ace->AceSize - sizeof(ACE_HEADER)))
            {
                Used[j] = TRUE;
                break;
            }
        }
        if (j == Dacl->AceCount)
            goto Cleanup;   /* part of what the parent passed on is not there */
    }

    if (!InitializeAcl(Explicit, Dacl->AclSize, Dacl->AclRevision))
        goto Cleanup;
    for (j = 0; j < Dacl->AceCount; j++)
    {
        if (!Used[j] &&
            (!GetAce(Dacl, j, (PVOID *)&Ace) || !AddAce(Explicit, Dacl->AclRevision, MAXDWORD, Ace, Ace->AceSize)))
            goto Cleanup;
    }

    if (!NT_SUCCESS(AccpMergeInheritedDaclEx(ParentSd, Owner, Group, Explicit, FALSE, Dedup, Mapping, IsDirectory, &Merged)) ||
        !GetSecurityDescriptorDacl(Merged, &Present, &MergedDacl, &Defaulted) || !Present || MergedDacl == NULL ||
        (ExpectedCount != 0 && AccpAllowBeforeDeny(MergedDacl)))
        goto Cleanup;

    Result = Explicit;
    Explicit = NULL;

Cleanup:
    if (Explicit != NULL)
        LocalFree(Explicit);
    if (Used != NULL)
        LocalFree(Used);
    if (Merged != NULL)
        RtlDeleteSecurityObject(&Merged);
    if (Expected != NULL)
        RtlDeleteSecurityObject(&Expected);
    return Result;
}

/* AccpMatchOldInheritedSetEx for a subkey */
static PACL
AccpMatchOldInheritedSet(IN PSECURITY_DESCRIPTOR OldParentSd OPTIONAL,
                         IN PSECURITY_DESCRIPTOR ParentSd,
                         IN PSID Owner OPTIONAL,
                         IN PSID Group OPTIONAL,
                         IN PACL Dacl)
{
    return AccpMatchOldInheritedSetEx(OldParentSd, ParentSd, Owner, Group, Dacl, TRUE, &AccpKeyMapping, TRUE);
}

/*
 * Flags the ACEs of the DACL of Sd (in place) that the parent's inheritable ACEs account for. A DACL that is
 * auto-inherited already, or protected, says what it inherits itself and is left alone (FALSE).
 *
 * The ACEs count as inherited only if they are the whole set the parent passes on, in the order it passes
 * them, and they form the TAIL of the DACL, after every explicit ACE (none of which is flagged). Flagging
 * ACEs anywhere else would let the merge (explicit ACEs first, inherited ones after) move an allow ACE
 * ahead of a deny ACE. For anything else, and for a DACL with no such ACE, nothing is flagged and FALSE is
 * returned: the caller treats the key as protected.
 *
 * CREATOR OWNER / CREATOR GROUP in the parent's set stand for the owner and group of the key. When Sd has
 * none (a query for the DACL only), KeyOwner and KeyGroup, if given, are used instead.
 */
static BOOLEAN
AccpMarkInheritedAces(IN OUT PSECURITY_DESCRIPTOR Sd,
                      IN PSECURITY_DESCRIPTOR ParentSd,
                      IN PSID KeyOwner OPTIONAL,
                      IN PSID KeyGroup OPTIONAL)
{
    SECURITY_DESCRIPTOR_CONTROL Control;
    PSECURITY_DESCRIPTOR Expected = NULL;
    PACL Dacl = NULL, ExpectedDacl = NULL;
    PSID Owner = NULL, Group = NULL;
    PACE_HEADER Ace, Other;
    BOOL Present, Defaulted;
    DWORD Revision, i, First;
    BOOLEAN Marked = FALSE;

    if (!GetSecurityDescriptorControl(Sd, &Control, &Revision) ||
        (Control & (SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED)))
        return FALSE;
    if (!GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) || !Present || Dacl == NULL || Dacl->AceCount == 0)
        return FALSE;
    GetSecurityDescriptorOwner(Sd, &Owner, &Defaulted);
    GetSecurityDescriptorGroup(Sd, &Group, &Defaulted);
    if (Owner == NULL)
        Owner = KeyOwner;
    if (Group == NULL)
        Group = KeyGroup;

    if (!NT_SUCCESS(AccpMergeInheritedDacl(ParentSd, Owner, Group, NULL, FALSE, FALSE, &Expected)))
        return FALSE;
    if (!GetSecurityDescriptorDacl(Expected, &Present, &ExpectedDacl, &Defaulted) || !Present ||
        ExpectedDacl == NULL || ExpectedDacl->AceCount == 0 || ExpectedDacl->AceCount > Dacl->AceCount)
        goto Cleanup;

    /* the explicit ACEs first, none of them flagged; the tail is the parent's set, ACE for ACE */
    First = Dacl->AceCount - ExpectedDacl->AceCount;
    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (!GetAce(Dacl, i, (PVOID *)&Ace))
            goto Cleanup;
        if (i < First)
        {
            if (Ace->AceFlags & INHERITED_ACE)
                goto Cleanup;
            continue;
        }
        if (!GetAce(ExpectedDacl, i - First, (PVOID *)&Other) ||
            Other->AceType != Ace->AceType || Other->AceSize != Ace->AceSize ||
            (Other->AceFlags & ~INHERITED_ACE) != (Ace->AceFlags & ~INHERITED_ACE) ||
            !RtlEqualMemory((PUCHAR)Other + sizeof(ACE_HEADER), (PUCHAR)Ace + sizeof(ACE_HEADER),
                            Ace->AceSize - sizeof(ACE_HEADER)))
            goto Cleanup;
    }

    for (i = First; i < Dacl->AceCount; i++)
    {
        if (GetAce(Dacl, i, (PVOID *)&Ace))
            Ace->AceFlags |= INHERITED_ACE;
    }
    Marked = TRUE;

Cleanup:
    RtlDeleteSecurityObject(&Expected);
    return Marked;
}

/*
 * Whether the descriptor of a key reads as protected from inheritance for a caller of GetSecurityInfo: measured on
 * Windows 10 for a registry key, DACL queried, the stored control word never has SE_DACL_PROTECTED unless the
 * creator passed it (the kernel readers say so), but GetSecurityInfo and GetNamedSecurityInfo add it when the DACL
 * holds no inherited ACE (after the marking above) while the parent has entries that it would pass on to the key.
 * A parent that passes nothing on, a descriptor flagged SE_DACL_DEFAULTED and a missing or NULL DACL are left alone.
 */
static VOID
AccpReportProtectedDacl(IN OUT PSECURITY_DESCRIPTOR Sd,
                        IN PSECURITY_DESCRIPTOR ParentSd,
                        IN PSID KeyOwner OPTIONAL,
                        IN PSID KeyGroup OPTIONAL)
{
    SECURITY_DESCRIPTOR_CONTROL Control;
    PSECURITY_DESCRIPTOR Expected = NULL;
    PACL Dacl = NULL, ExpectedDacl = NULL;
    PSID Owner = NULL, Group = NULL;
    PACE_HEADER Ace;
    BOOL Present, Defaulted;
    DWORD Revision, i;
    ACL Empty;

    if (!GetSecurityDescriptorControl(Sd, &Control, &Revision) ||
        (Control & (SE_DACL_PROTECTED | SE_DACL_DEFAULTED)))
        return;
    if (!GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) || !Present || Dacl == NULL || Defaulted)
        return;
    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (!GetAce(Dacl, i, (PVOID *)&Ace) || (Ace->AceFlags & INHERITED_ACE))
            return;
    }

    GetSecurityDescriptorOwner(Sd, &Owner, &Defaulted);
    GetSecurityDescriptorGroup(Sd, &Group, &Defaulted);
    if (Owner == NULL)
        Owner = KeyOwner;
    if (Group == NULL)
        Group = KeyGroup;
    /* an empty explicit DACL: without one the new descriptor gets a default DACL, which is no sign of inheritance */
    if (!InitializeAcl(&Empty, sizeof(Empty), ACL_REVISION) ||
        !NT_SUCCESS(AccpMergeInheritedDacl(ParentSd, Owner, Group, &Empty, FALSE, FALSE, &Expected)))
        return;
    if (GetSecurityDescriptorDacl(Expected, &Present, &ExpectedDacl, &Defaulted) && Present &&
        ExpectedDacl != NULL && ExpectedDacl->AceCount != 0)
    {
        SetSecurityDescriptorControl(Sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED);
    }
    RtlDeleteSecurityObject(&Expected);
}

/*
 * The subkeys of Key, as on Windows (measured on Windows Server 2022, x64 and x86 callers):
 *  - an auto-inherited, unprotected subkey gets its explicit ACEs plus what the new descriptor of Key (ParentSd)
 *    passes on, and its own subkeys follow if it changed;
 *  - a subkey that is not auto-inherited but carries an ACE flagged INHERITED_ACE (a legacy writer copied the
 *    flag) is treated the same way: every ACE flagged inherited is dropped, wherever it stands and whatever it
 *    grants or denies, the explicit ACEs are kept, the parent's set follows, it becomes auto-inherited and its
 *    subkeys follow;
 *  - a subkey that is not auto-inherited, has no ACE flagged inherited, and whose DACL holds every ACE the OLD
 *    descriptor of its parent passed on (see AccpMatchOldInheritedSet) is converted too: those ACEs are the
 *    inherited set, the rest stays explicit, the key becomes auto-inherited and its subkeys follow;
 *  - any other unprotected subkey with a DACL keeps its ACEs and is only flagged protected and auto-inherited
 *    (control 0x9404), and its subtree is then rebuilt from that DACL: the subkeys below it lose what they had
 *    inherited from above it (a stale inherited ACE would grant more than the key passes on);
 *  - a protected subkey and one without a DACL are left alone with their subtree.
 * A subkey that cannot be opened for READ_CONTROL | WRITE_DAC (or set) is skipped with its subtree; the
 * walk goes on with its siblings and the call still succeeds. Measured (caller Administrator, with and without
 * SeBackup/SeRestore/SeTakeOwnership enabled): a subkey owned by someone else and closed to the caller is
 * skipped with its subtree and the call returns 0, the siblings after it are updated; a subkey that does not
 * grant the caller both KEY_QUERY_VALUE and KEY_ENUMERATE_SUB_KEYS is updated itself, its subkeys are not.
 * A handle opened with MAXIMUM_ALLOWED, which Windows documents as not propagating, is not detected (the
 * access a handle was requested with is not recorded in it).
 *
 * The walk keeps its state in a heap array of frames (one per depth level), not on the stack: a service
 * thread with a small stack can walk a deep tree.
 */
#define ACCP_WALK_ACCESS (KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE)

typedef struct _ACCP_WALK_FRAME
{
    HKEY Enumerate;                         /* the key whose subkeys this level lists */
    PSECURITY_DESCRIPTOR ParentSd;          /* what it passes on (owned by every level but the first) */
    PSECURITY_DESCRIPTOR OldParentSd;       /* what it passed on before (the same; LocalAlloc) */
    BOOLEAN ParentSdLocal;                  /* ParentSd is LocalAlloc'd (else RtlNewSecurityObjectEx's) */
    DWORD Index;                            /* the next subkey to list */
} ACCP_WALK_FRAME, *PACCP_WALK_FRAME;

static VOID
AccpPropagateToSubkeys(IN HKEY Key,
                       IN PSECURITY_DESCRIPTOR RootSd,
                       IN PSECURITY_DESCRIPTOR RootOldSd OPTIONAL)
{
    PACCP_WALK_FRAME Stack;
    LONG Top;
    HKEY Child;
    WCHAR Name[256];
    DWORD Length, Revision, EnumRet;

    Stack = (PACCP_WALK_FRAME)LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, ACCP_MAX_KEY_DEPTH * sizeof(*Stack));
    if (Stack == NULL)
        return;
    if (RegOpenKeyExW(Key, L"", REG_OPTION_OPEN_LINK, KEY_ENUMERATE_SUB_KEYS, &Stack[0].Enumerate) != ERROR_SUCCESS)
    {
        LocalFree(Stack);
        return;
    }
    Stack[0].ParentSd = RootSd;
    Stack[0].OldParentSd = RootOldSd;
    Top = 0;

    while (Top >= 0)
    {
        PACCP_WALK_FRAME Frame = &Stack[Top];
        PSECURITY_DESCRIPTOR ParentSd = Frame->ParentSd;
        PSECURITY_DESCRIPTOR OldSd = NULL, NewSd = NULL;
        SECURITY_DESCRIPTOR_CONTROL Control;
        SECURITY_DESCRIPTOR Absolute;
        PSID Owner = NULL, Group = NULL;
        PACL OldDacl = NULL, NewDacl = NULL;
        PACL Matched = NULL;
        BOOL Present, Defaulted, Same, Inherits, Rebuild = FALSE;

        Length = RTL_NUMBER_OF(Name);
        EnumRet = RegEnumKeyExW(Frame->Enumerate, Frame->Index++, Name, &Length, NULL, NULL, NULL, NULL);
        if (EnumRet == ERROR_MORE_DATA)
            continue;   /* a name that does not fit: the siblings after it are still listed */
        if (EnumRet != ERROR_SUCCESS)
        {
            /* the level is done (ERROR_NO_MORE_ITEMS, or the key cannot be listed): back to its parent */
            RegCloseKey(Frame->Enumerate);
            if (Top > 0)
            {
                if (Frame->ParentSdLocal)
                    LocalFree(Frame->ParentSd);
                else
                    RtlDeleteSecurityObject(&Frame->ParentSd);
                LocalFree(Frame->OldParentSd);
            }
            RtlZeroMemory(Frame, sizeof(*Frame));
            Top--;
            continue;
        }
        if (RegOpenKeyExW(Frame->Enumerate, Name, REG_OPTION_OPEN_LINK, READ_CONTROL | WRITE_DAC, &Child) != ERROR_SUCCESS)
            continue;

        OldSd = AccpQueryKeySd(Child, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION);
        if (OldSd != NULL &&
            GetSecurityDescriptorControl(OldSd, &Control, &Revision) &&
            !(Control & SE_DACL_PROTECTED) &&
            GetSecurityDescriptorDacl(OldSd, &Present, &OldDacl, &Defaulted) && Present && OldDacl != NULL)
        {
            /*
             * An auto-inherited key whose inherited ACEs are the tail of its DACL is updated; one whose are not
             * (non-canonical) is left alone with its subtree.
             */
            GetSecurityDescriptorControl(OldSd, &Control, &Revision);
            GetSecurityDescriptorOwner(OldSd, &Owner, &Defaulted);
            GetSecurityDescriptorGroup(OldSd, &Group, &Defaulted);
            if (Control & SE_DACL_AUTO_INHERITED)
            {
                Inherits = AccpInheritedAcesAreTail(OldDacl);
            }
            else if (AccpHasInheritedAce(OldDacl))
            {
                /*
                 * Not auto-inherited, but an ACE is flagged inherited: as on Windows (measured) the key is
                 * updated like an auto-inherited one. The merge drops every ACE flagged inherited, wherever it
                 * stands, keeps the explicit ones and appends what the parent passes on.
                 */
                Inherits = TRUE;
            }
            else if ((Matched = AccpMatchOldInheritedSet(Frame->OldParentSd, ParentSd, Owner, Group, OldDacl)) != NULL)
            {
                /*
                 * Not auto-inherited and nothing flagged inherited, but its DACL holds everything the old
                 * descriptor of the parent passed on (and the result stays in canonical order): as on Windows
                 * (measured) those ACEs are the inherited ones, the others stay explicit, and the key is updated
                 * like an auto-inherited one.
                 */
                Inherits = TRUE;
            }
            else
            {
                /*
                 * Not auto-inherited and nothing flagged inherited (created below a parent that was not, set by
                 * a legacy writer, empty): as on Windows (measured) the ACEs stay exactly as they are, the key
                 * is only flagged protected and auto-inherited (control 0x9404), and its subtree is rebuilt
                 * from that DACL below.
                 */
                Rebuild = InitializeSecurityDescriptor(&Absolute, SECURITY_DESCRIPTOR_REVISION) &&
                          SetSecurityDescriptorDacl(&Absolute, TRUE, OldDacl, FALSE) &&
                          SetSecurityDescriptorControl(&Absolute,
                                                       SE_DACL_PROTECTED | SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED,
                                                       SE_DACL_PROTECTED | SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED) &&
                          RegSetKeySecurity(Child, DACL_SECURITY_INFORMATION, &Absolute) == ERROR_SUCCESS;
                Inherits = FALSE;
            }

            if (Inherits &&
                NT_SUCCESS(AccpMergeInheritedDacl(ParentSd, Owner, Group, Matched != NULL ? Matched : OldDacl, FALSE, TRUE, &NewSd)) &&
                GetSecurityDescriptorDacl(NewSd, &Present, &NewDacl, &Defaulted) && Present && NewDacl != NULL)
            {
                /* nothing to do, here or below, if the key has what it would get */
                Same = (Control & SE_DACL_AUTO_INHERITED) && OldDacl->AclSize == NewDacl->AclSize &&
                       RtlEqualMemory(OldDacl, NewDacl, NewDacl->AclSize);
                if (!Same &&
                    InitializeSecurityDescriptor(&Absolute, SECURITY_DESCRIPTOR_REVISION) &&
                    SetSecurityDescriptorDacl(&Absolute, TRUE, NewDacl, FALSE) &&
                    SetSecurityDescriptorControl(&Absolute,
                                                 SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED,
                                                 SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED) &&
                    RegSetKeySecurity(Child, DACL_SECURITY_INFORMATION, &Absolute) == ERROR_SUCCESS)
                {
                    /* descend: the new level takes over NewSd and OldSd; the depth is capped */
                    if (Top + 1 < ACCP_MAX_KEY_DEPTH &&
                        RegOpenKeyExW(Child, L"", REG_OPTION_OPEN_LINK, ACCP_WALK_ACCESS,
                                      &Stack[Top + 1].Enumerate) == ERROR_SUCCESS)
                    {
                        Stack[Top + 1].ParentSd = NewSd;
                        Stack[Top + 1].ParentSdLocal = FALSE;
                        Stack[Top + 1].OldParentSd = OldSd;
                        Stack[Top + 1].Index = 0;
                        NewSd = NULL;
                        OldSd = NULL;
                        Top++;
                    }
                }
            }
            else if (Rebuild && Top + 1 < ACCP_MAX_KEY_DEPTH)
            {
                /*
                 * The subkeys below a key that was just flagged protected inherit from its own DACL now, not
                 * from above it: descend with the descriptor the key has (read back as stored).
                 */
                PSECURITY_DESCRIPTOR KeySd = AccpQueryKeySd(Child, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                                                   DACL_SECURITY_INFORMATION);

                if (KeySd != NULL &&
                    RegOpenKeyExW(Child, L"", REG_OPTION_OPEN_LINK, ACCP_WALK_ACCESS,
                                  &Stack[Top + 1].Enumerate) == ERROR_SUCCESS)
                {
                    Stack[Top + 1].ParentSd = KeySd;
                    Stack[Top + 1].ParentSdLocal = TRUE;
                    Stack[Top + 1].OldParentSd = OldSd;
                    Stack[Top + 1].Index = 0;
                    KeySd = NULL;
                    OldSd = NULL;
                    Top++;
                }
                if (KeySd != NULL)
                    LocalFree(KeySd);
            }
        }

        if (Matched != NULL)
            LocalFree(Matched);
        if (NewSd != NULL)
            RtlDeleteSecurityObject(&NewSd);
        if (OldSd != NULL)
            LocalFree(OldSd);
        RegCloseKey(Child);
    }

    LocalFree(Stack);
}

/* A plain RegSetKeySecurity; an access denied is retried on a key reopened for what the change needs */
static DWORD
AccpSetKeySecurityPlain(IN HKEY Key,
                        IN SECURITY_INFORMATION SecurityInfo,
                        IN PSECURITY_DESCRIPTOR pSecurityDescriptor)
{
    DWORD Ret;

    Ret = (DWORD)RegSetKeySecurity(Key,
                                   SecurityInfo,
                                   pSecurityDescriptor);
    if (Ret == ERROR_ACCESS_DENIED)
    {
        /* Like Windows, reopen the key with the rights the change needs
         * instead of requiring them on the caller's handle: Google Updater
         * sets the DACL through a KEY_WRITE handle (READ_CONTROL only).
         * The reopen is access checked against the key's own security. */
        HKEY hReopened;
        REGSAM Access = 0;

        if (SecurityInfo & DACL_SECURITY_INFORMATION)
            Access |= WRITE_DAC;
        if (SecurityInfo & (OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION))
            Access |= WRITE_OWNER;
        if (SecurityInfo & SACL_SECURITY_INFORMATION)
            Access |= ACCESS_SYSTEM_SECURITY;

        if (Access != 0 &&
            RegOpenKeyExW(Key, L"", 0, Access, &hReopened) == ERROR_SUCCESS)
        {
            Ret = (DWORD)RegSetKeySecurity(hReopened,
                                           SecurityInfo,
                                           pSecurityDescriptor);
            RegCloseKey(hReopened);
        }
    }
    return Ret;
}

/*
 * SetSecurityInfo on a key: a DACL is an auto-inherit request. The explicit ACEs of the caller's DACL are
 * kept, the parent's inheritable ACEs are added (not for a protected DACL), the descriptor is marked
 * SE_DACL_AUTO_INHERITED, and the existing subkeys are brought up to date. Anything that does not fit
 * (no DACL, no parent to inherit from) is a plain set.
 */
static DWORD
AccpSetKeySecurity(IN HKEY Key,
                   IN SECURITY_INFORMATION SecurityInfo,
                   IN PSECURITY_DESCRIPTOR pSecurityDescriptor)
{
    PSECURITY_DESCRIPTOR ParentSd = NULL, OldSd = NULL, MergedSd = NULL, NewSd = NULL;
    SECURITY_DESCRIPTOR_CONTROL Control, MergedControl, OldControl;
    SECURITY_DESCRIPTOR Final;
    BOOLEAN Protected;
    PSID Owner = NULL, Group = NULL, OldOwner = NULL, OldGroup = NULL;
    PACL Dacl = NULL, MergedDacl = NULL, ProtectedDacl = NULL, Sacl = NULL;
    BOOL Present, Defaulted, SaclPresent = FALSE;
    BOOLEAN ParentUnreadable = FALSE;
    DWORD Revision, Ret;

    if (!(SecurityInfo & DACL_SECURITY_INFORMATION) ||
        !GetSecurityDescriptorDacl(pSecurityDescriptor, &Present, &Dacl, &Defaulted) || !Present || Dacl == NULL ||
        !IsValidAcl(Dacl))  /* a malformed ACL is the kernel's to reject, as on a plain set */
        return AccpSetKeySecurityPlain(Key, SecurityInfo, pSecurityDescriptor);

    ParentSd = AccpQueryParentKeySd(Key, TRUE, &ParentUnreadable);
    if (ParentSd == NULL && ParentUnreadable)
    {
        /*
         * The parent exists but the caller cannot read it. As on Windows (measured) the key is still made
         * auto-inherited and its subtree follows, but it takes nothing from the parent: every ACE flagged
         * inherited that the caller's DACL carries is dropped, and a key that was inheriting from the parent
         * keeps only its explicit ACEs.
         */
        ParentSd = AccpCreateEmptyParentSd();
    }
    if (ParentSd == NULL)
        return AccpSetKeySecurityPlain(Key, SecurityInfo, pSecurityDescriptor);

    OldSd = AccpQueryKeySd(Key, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION);
    if (OldSd != NULL)
    {
        GetSecurityDescriptorOwner(OldSd, &OldOwner, &Defaulted);
        GetSecurityDescriptorGroup(OldSd, &OldGroup, &Defaulted);
    }
    /* CREATOR OWNER and CREATOR GROUP ACEs become the key's owner and group, the new ones if they are set too */
    Owner = OldOwner;
    Group = OldGroup;
    if (SecurityInfo & OWNER_SECURITY_INFORMATION)
        GetSecurityDescriptorOwner(pSecurityDescriptor, &Owner, &Defaulted);
    if (SecurityInfo & GROUP_SECURITY_INFORMATION)
        GetSecurityDescriptorGroup(pSecurityDescriptor, &Group, &Defaulted);

    if (!GetSecurityDescriptorControl(pSecurityDescriptor, &Control, &Revision))
    {
        Ret = AccpSetKeySecurityPlain(Key, SecurityInfo, pSecurityDescriptor);
        goto Cleanup;
    }

    /*
     * Protected: asked for (flag or descriptor control), or - when the caller says neither protected nor
     * unprotected - the key is protected already. A restrictive DACL set on a protected key stays
     * restrictive: the parent's ACEs are not merged in behind the caller's back.
     * VERIFY ON ORACLE: what Windows does for a DACL set with neither flag on a protected key (the
     * documentation does not say); this keeps the protected bit and widens nothing.
     */
    Protected = (Control & SE_DACL_PROTECTED) != 0 || (SecurityInfo & PROTECTED_DACL_SECURITY_INFORMATION) != 0;
    if (!Protected && !(SecurityInfo & UNPROTECTED_DACL_SECURITY_INFORMATION) && OldSd != NULL &&
        GetSecurityDescriptorControl(OldSd, &OldControl, &Revision) && (OldControl & SE_DACL_PROTECTED))
        Protected = TRUE;

    if (Protected)
    {
        /*
         * A protected DACL is the caller's, as given: nothing is merged in and nothing is dropped. ACEs the
         * caller sends flagged INHERITED_ACE (a Get, then "disable inheritance, keep the inherited ACEs")
         * become explicit ones.
         */
        PACE_HEADER Ace;
        DWORD i;
        BOOL Valid = TRUE;

        ProtectedDacl = (PACL)LocalAlloc(LMEM_FIXED, Dacl->AclSize);
        if (ProtectedDacl != NULL)
        {
            RtlCopyMemory(ProtectedDacl, Dacl, Dacl->AclSize);
            for (i = 0; Valid && i < ProtectedDacl->AceCount; i++)
            {
                if (GetAce(ProtectedDacl, i, (PVOID *)&Ace))
                    Ace->AceFlags &= ~INHERITED_ACE;
                else
                    Valid = FALSE;
            }
        }
        if (ProtectedDacl == NULL || !Valid ||
            !InitializeSecurityDescriptor(&Final, SECURITY_DESCRIPTOR_REVISION) ||
            !SetSecurityDescriptorDacl(&Final, TRUE, ProtectedDacl, FALSE) ||
            !SetSecurityDescriptorControl(&Final,
                                          SE_DACL_PROTECTED | SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED,
                                          SE_DACL_PROTECTED | SE_DACL_AUTO_INHERIT_REQ))
        {
            Ret = AccpSetKeySecurityPlain(Key, SecurityInfo, pSecurityDescriptor);
            goto Cleanup;
        }
    }
    else if (!NT_SUCCESS(AccpMergeInheritedDacl(ParentSd, Owner, Group, Dacl, FALSE, TRUE, &MergedSd)) ||
             !GetSecurityDescriptorControl(MergedSd, &MergedControl, &Revision) ||
             !GetSecurityDescriptorDacl(MergedSd, &Present, &MergedDacl, &Defaulted) || !Present ||
             MergedDacl == NULL ||
             !InitializeSecurityDescriptor(&Final, SECURITY_DESCRIPTOR_REVISION) ||
             !SetSecurityDescriptorDacl(&Final, TRUE, MergedDacl, FALSE) ||
             !SetSecurityDescriptorControl(&Final,
                                           SE_DACL_PROTECTED | SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED,
                                           (MergedControl & (SE_DACL_PROTECTED | SE_DACL_AUTO_INHERITED)) |
                                           SE_DACL_AUTO_INHERIT_REQ))
    {
        Ret = AccpSetKeySecurityPlain(Key, SecurityInfo, pSecurityDescriptor);
        goto Cleanup;
    }

    /* the other parts of the caller's descriptor go along as they are */
    if (SecurityInfo & OWNER_SECURITY_INFORMATION)
        SetSecurityDescriptorOwner(&Final, Owner, FALSE);
    if (SecurityInfo & GROUP_SECURITY_INFORMATION)
        SetSecurityDescriptorGroup(&Final, Group, FALSE);
    if ((SecurityInfo & (SACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION)) &&
        GetSecurityDescriptorSacl(pSecurityDescriptor, &SaclPresent, &Sacl, &Defaulted))
    {
        SetSecurityDescriptorSacl(&Final, SaclPresent, Sacl, FALSE);
        SetSecurityDescriptorControl(&Final,
                                     SE_SACL_PROTECTED | SE_SACL_AUTO_INHERIT_REQ | SE_SACL_AUTO_INHERITED,
                                     Control & (SE_SACL_PROTECTED | SE_SACL_AUTO_INHERIT_REQ | SE_SACL_AUTO_INHERITED));
    }

    Ret = AccpSetKeySecurityPlain(Key, SecurityInfo, &Final);
    if (Ret == ERROR_SUCCESS)
    {
        NewSd = AccpQueryKeySd(Key, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION);
        if (NewSd != NULL)
            AccpPropagateToSubkeys(Key, NewSd, OldSd);
    }

Cleanup:
    if (NewSd != NULL)
        LocalFree(NewSd);
    if (MergedSd != NULL)
        RtlDeleteSecurityObject(&MergedSd);
    if (ProtectedDacl != NULL)
        LocalFree(ProtectedDacl);
    if (OldSd != NULL)
        LocalFree(OldSd);
    LocalFree(ParentSd);
    return Ret;
}


/*
 * Files and directories: the inheritable ACEs of a directory whose DACL is set go to the files and directories
 * that exist below it.
 *
 * Documented (Microsoft Learn, paraphrased): setting the DACL of an object with SetNamedSecurityInfoW makes the
 * system propagate its inheritable ACEs to the existing child objects by the ACE inheritance rules (its Remarks);
 * SetNamedSecurityInfo and SetSecurityInfo impose the current inheritance model on the ACLs of the objects below
 * the target ("Automatic Propagation of Inheritable ACEs"); SE_DACL_PROTECTED keeps a DACL from being changed by
 * inheritable ACEs (SECURITY_DESCRIPTOR_CONTROL); SetSecurityInfo's Remarks name cases where the propagation does
 * not happen, among them a handle opened with MAXIMUM_ALLOWED (not detected here: the access a handle was asked
 * for is not recorded in it).
 *
 * The rules are those of the subkeys (AccpPropagateToSubkeys, measured on Windows Server 2022 for keys and for
 * files), with the file generic mapping, and the inherited ACEs are deduplicated as those of a key are (a repeat
 * of an entry the child has inherited already, or one a larger entry covers, is not stored):
 *  - a child whose DACL is protected, and one without a DACL, is left alone with everything below it;
 *  - an auto-inherited child, or one with an ACE flagged INHERITED_ACE, keeps its ACEs that are not flagged
 *    inherited (in their order, first) and gets what the new DACL of the directory passes on (flagged inherited,
 *    after them); an auto-inherited child whose inherited ACEs are not the tail of its DACL is left alone;
 *  - a child that is neither, whose DACL holds every ACE the OLD DACL of the directory passed on (our file
 *    systems store what a new file inherits without INHERITED_ACE), is converted: those ACEs are the inherited
 *    ones (see AccpMatchOldInheritedSetEx);
 *  - any other child (ACEs of its own only, set by a legacy writer) is left alone with everything below it: no
 *    ACE is taken away or added, and nothing is reordered;
 *  - a child that changed and is a directory is walked the same way, with its old and new descriptor;
 *  - a reparse point (a junction, a symbolic link) gets its own DACL updated, through a handle to the link
 *    itself, and is never followed; a child that cannot be opened (access denied, a sharing violation) or set is
 *    skipped with what is below it; the call still succeeds;
 *  - whether a child is a directory is taken from the object opened, not from the listing; a file with more than
 *    one name (hard links) is left alone: its other names can lie outside the tree (not measured on Windows; the
 *    safe choice for a caller such as SYSTEM walking a tree that users can write to).
 * The walk opens every child relative to its directory's handle (no path length limit), keeps its state in a heap
 * array of frames (one per level, the depth capped at ACCP_MAX_FILE_DEPTH, deeper levels are not walked) and
 * stops below a child that already has what it would get.
 */
#define ACCP_MAX_FILE_DEPTH 1024
#define ACCP_FILE_DIR_BUFFER 0x1000

static GENERIC_MAPPING AccpFileMapping = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };

/* The owner, group and DACL of a file handle (LocalAlloc, self-relative), or NULL */
static PSECURITY_DESCRIPTOR
AccpQueryFileSd(IN HANDLE File)
{
    PSECURITY_DESCRIPTOR Sd;
    ULONG Size = 0x200, Needed;
    NTSTATUS Status;

    for (;;)
    {
        Sd = LocalAlloc(LMEM_FIXED, Size);
        if (Sd == NULL)
            return NULL;
        Status = NtQuerySecurityObject(File, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                       DACL_SECURITY_INFORMATION, Sd, Size, &Needed);
        if (NT_SUCCESS(Status))
            return Sd;
        LocalFree(Sd);
        if (Status != STATUS_BUFFER_TOO_SMALL || Needed <= Size)
            return NULL;
        Size = Needed;
    }
}

/* Opens Name relative to Directory (a name of Length bytes; an empty name reopens Directory itself), never following a reparse point */
static NTSTATUS
AccpOpenRelative(IN HANDLE Directory,
                 IN PCWSTR Name,
                 IN ULONG Length,
                 IN ACCESS_MASK Access,
                 IN ULONG Options,
                 OUT PHANDLE File,
                 OUT PBOOLEAN Synchronous OPTIONAL)
{
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING String;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    String.Buffer = (PWSTR)Name;
    String.Length = String.MaximumLength = (USHORT)Length;
    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE, Directory, NULL);
    Status = NtOpenFile(File, Access | SYNCHRONIZE, &Attributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        Options | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT);
    if (Synchronous != NULL)
        *Synchronous = TRUE;
    if (Status == STATUS_ACCESS_DENIED)
    {
        /*
         * A DACL that denies SYNCHRONIZE (to Everyone, say) does not keep Windows from changing and listing the object
         * (measured on Windows Server 2022: READ_CONTROL | WRITE_DAC and FILE_LIST_DIRECTORY open without it, an open
         * with it is refused). The handle is then not a synchronous one.
         */
        Status = NtOpenFile(File, Access, &Attributes, &Iosb,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            Options | FILE_OPEN_REPARSE_POINT);
        if (Synchronous != NULL)
            *Synchronous = FALSE;
    }
    return Status;
}

/* Sets an auto-inherited DACL on a file handle */
static BOOLEAN
AccpSetFileDacl(IN HANDLE File,
                IN PACL Dacl)
{
    SECURITY_DESCRIPTOR Absolute;

    return InitializeSecurityDescriptor(&Absolute, SECURITY_DESCRIPTOR_REVISION) &&
           SetSecurityDescriptorDacl(&Absolute, TRUE, Dacl, FALSE) &&
           SetSecurityDescriptorControl(&Absolute,
                                        SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED,
                                        SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED) &&
           NT_SUCCESS(NtSetSecurityObject(File, DACL_SECURITY_INFORMATION, &Absolute));
}

typedef struct _ACCP_FILE_FRAME
{
    HANDLE Directory;                   /* the directory whose entries this level lists (FILE_LIST_DIRECTORY) */
    BOOLEAN Synchronous;                /* the handle is a synchronous one (else the listing waits on the walk's event) */
    PSECURITY_DESCRIPTOR ParentSd;      /* its descriptor now (LocalAlloc) */
    PSECURITY_DESCRIPTOR OldParentSd;   /* its descriptor before (LocalAlloc) */
    PUCHAR Buffer;                      /* the entries of the last query (ACCP_FILE_DIR_BUFFER bytes) */
    ULONG Offset;                       /* the next entry in Buffer, or MAXULONG for a new query */
    BOOLEAN Restart;                    /* the first query of the directory */
} ACCP_FILE_FRAME, *PACCP_FILE_FRAME;

/* Statistics of a walk (for a debug line and the tests' cost rows) */
typedef struct _ACCP_FILE_WALK
{
    ULONG Checked, Updated, Skipped, TooDeep;
} ACCP_FILE_WALK, *PACCP_FILE_WALK;

/*
 * The walk below Directory (a handle with FILE_LIST_DIRECTORY, which the walk takes over and closes; Synchronous
 * says whether it is a synchronous one), whose descriptor was OldSd and is RootSd now (both LocalAlloc'd; the walk
 * frees them).
 */
static VOID
AccpPropagateToFiles(IN HANDLE Directory,
                     IN BOOLEAN Synchronous,
                     IN PSECURITY_DESCRIPTOR RootSd,
                     IN PSECURITY_DESCRIPTOR RootOldSd OPTIONAL,
                     OUT PACCP_FILE_WALK Walk)
{
    PACCP_FILE_FRAME Stack;
    HANDLE ListEvent = NULL;
    LONG Top;

    RtlZeroMemory(Walk, sizeof(*Walk));
    Stack = (PACCP_FILE_FRAME)LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, ACCP_MAX_FILE_DEPTH * sizeof(*Stack));
    if (Stack == NULL || (Stack[0].Buffer = (PUCHAR)LocalAlloc(LMEM_FIXED, ACCP_FILE_DIR_BUFFER)) == NULL)
    {
        if (Stack != NULL)
            LocalFree(Stack);
        NtClose(Directory);
        LocalFree(RootSd);
        if (RootOldSd != NULL)
            LocalFree(RootOldSd);
        return;
    }
    Stack[0].Directory = Directory;
    Stack[0].Synchronous = Synchronous;
    Stack[0].ParentSd = RootSd;
    Stack[0].OldParentSd = RootOldSd;
    Stack[0].Offset = MAXULONG;
    Stack[0].Restart = TRUE;
    Top = 0;

    while (Top >= 0)
    {
        PACCP_FILE_FRAME Frame = &Stack[Top];
        PFILE_DIRECTORY_INFORMATION Entry;
        PSECURITY_DESCRIPTOR OldSd = NULL, NewSd = NULL, StoredSd;
        SECURITY_DESCRIPTOR_CONTROL Control;
        PACL OldDacl = NULL, NewDacl = NULL, Matched = NULL;
        PSID Owner = NULL, Group = NULL;
        BOOL Present, Defaulted;
        BOOLEAN IsDirectory, IsReparse, Inherits, Changed = FALSE;
        HANDLE Child = NULL, ChildDirectory = NULL;
        FILE_STANDARD_INFORMATION Standard;
        IO_STATUS_BLOCK Iosb;
        DWORD Revision;
        NTSTATUS Status;

        /* the next entry of this level, querying the directory again when the buffer is used up */
        if (Frame->Offset == MAXULONG)
        {
            if (!Frame->Synchronous && ListEvent == NULL)
                ListEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
            if (!Frame->Synchronous && ListEvent == NULL)
                Status = STATUS_INSUFFICIENT_RESOURCES;
            else
            {
                Status = NtQueryDirectoryFile(Frame->Directory, Frame->Synchronous ? NULL : ListEvent, NULL, NULL,
                                              &Iosb, Frame->Buffer, ACCP_FILE_DIR_BUFFER, FileDirectoryInformation,
                                              FALSE, NULL, Frame->Restart);
                if (Status == STATUS_PENDING)
                {
                    WaitForSingleObject(ListEvent, INFINITE);
                    Status = Iosb.Status;
                }
            }
            Frame->Restart = FALSE;
            if (!NT_SUCCESS(Status))
            {
                /* the level is done (STATUS_NO_MORE_FILES, or the directory cannot be listed): back to its parent */
                NtClose(Frame->Directory);
                LocalFree(Frame->Buffer);
                LocalFree(Frame->ParentSd);
                if (Frame->OldParentSd != NULL)
                    LocalFree(Frame->OldParentSd);
                RtlZeroMemory(Frame, sizeof(*Frame));
                Top--;
                continue;
            }
            Frame->Offset = 0;
        }
        Entry = (PFILE_DIRECTORY_INFORMATION)(Frame->Buffer + Frame->Offset);
        Frame->Offset = Entry->NextEntryOffset ? Frame->Offset + Entry->NextEntryOffset : MAXULONG;

        if ((Entry->FileNameLength == sizeof(WCHAR) && Entry->FileName[0] == L'.') ||
            (Entry->FileNameLength == 2 * sizeof(WCHAR) && Entry->FileName[0] == L'.' && Entry->FileName[1] == L'.'))
            continue;
        IsDirectory = (Entry->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        IsReparse = (Entry->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        Walk->Checked++;

        if (!NT_SUCCESS(AccpOpenRelative(Frame->Directory, Entry->FileName, Entry->FileNameLength,
                                         READ_CONTROL | WRITE_DAC, 0, &Child, NULL)))
        {
            Walk->Skipped++;
            continue;
        }

        /*
         * What was opened, not what the listing said (the name may name another object by now): a directory or not,
         * and a file with more than one name is left alone. Its other names can lie outside the tree (a hard link
         * the owner of a directory in the tree made to a file elsewhere): its descriptor is not the tree's to change.
         */
        if (!NT_SUCCESS(NtQueryInformationFile(Child, &Iosb, &Standard, sizeof(Standard), FileStandardInformation)) ||
            (!Standard.Directory && Standard.NumberOfLinks > 1))
        {
            Walk->Skipped++;
            goto Next;
        }
        IsDirectory = Standard.Directory;

        OldSd = AccpQueryFileSd(Child);
        if (OldSd == NULL ||
            !GetSecurityDescriptorControl(OldSd, &Control, &Revision) || (Control & SE_DACL_PROTECTED) ||
            !GetSecurityDescriptorDacl(OldSd, &Present, &OldDacl, &Defaulted) || !Present || OldDacl == NULL)
        {
            goto Next;
        }
        GetSecurityDescriptorOwner(OldSd, &Owner, &Defaulted);
        GetSecurityDescriptorGroup(OldSd, &Group, &Defaulted);

        if (Control & SE_DACL_AUTO_INHERITED)
            Inherits = AccpInheritedAcesAreTail(OldDacl);
        else if (AccpHasInheritedAce(OldDacl))
            Inherits = TRUE;
        else
            Inherits = (Matched = AccpMatchOldInheritedSetEx(Frame->OldParentSd, Frame->ParentSd, Owner, Group, OldDacl,
                                                             TRUE, &AccpFileMapping, IsDirectory)) != NULL;
        if (!Inherits)
            goto Next;

        if (!NT_SUCCESS(AccpMergeInheritedDaclEx(Frame->ParentSd, Owner, Group, Matched != NULL ? Matched : OldDacl,
                                                 FALSE, TRUE, &AccpFileMapping, IsDirectory, &NewSd)) ||
            !GetSecurityDescriptorDacl(NewSd, &Present, &NewDacl, &Defaulted) || !Present || NewDacl == NULL)
        {
            Walk->Skipped++;
            goto Next;
        }

        /* nothing to do, here or below, if it has what it would get */
        if ((Control & SE_DACL_AUTO_INHERITED) && OldDacl->AclSize == NewDacl->AclSize &&
            RtlEqualMemory(OldDacl, NewDacl, NewDacl->AclSize))
            goto Next;

        if (!AccpSetFileDacl(Child, NewDacl))
        {
            Walk->Skipped++;
            goto Next;
        }
        Walk->Updated++;
        Changed = TRUE;

        /* a directory (never a link) that changed: walk it with the descriptor it has now, read back as stored */
        if (Changed && IsDirectory && !IsReparse)
        {
            if (Top + 1 >= ACCP_MAX_FILE_DEPTH)
            {
                Walk->TooDeep++;
                goto Next;
            }
            StoredSd = AccpQueryFileSd(Child);
            if (StoredSd == NULL)
                goto Next;
            if (!NT_SUCCESS(AccpOpenRelative(Child, NULL, 0, FILE_LIST_DIRECTORY, FILE_DIRECTORY_FILE, &ChildDirectory,
                                             &Stack[Top + 1].Synchronous)) ||
                (Stack[Top + 1].Buffer = (PUCHAR)LocalAlloc(LMEM_FIXED, ACCP_FILE_DIR_BUFFER)) == NULL)
            {
                if (ChildDirectory != NULL)
                    NtClose(ChildDirectory);
                LocalFree(StoredSd);
                Walk->Skipped++;
                goto Next;
            }
            Stack[Top + 1].Directory = ChildDirectory;
            Stack[Top + 1].ParentSd = StoredSd;
            Stack[Top + 1].OldParentSd = OldSd;
            Stack[Top + 1].Offset = MAXULONG;
            Stack[Top + 1].Restart = TRUE;
            OldSd = NULL;
            Top++;
        }

Next:
        if (Matched != NULL)
            LocalFree(Matched);
        if (NewSd != NULL)
            RtlDeleteSecurityObject(&NewSd);
        if (OldSd != NULL)
            LocalFree(OldSd);
        if (Child != NULL)
            NtClose(Child);
    }

    if (ListEvent != NULL)
        CloseHandle(ListEvent);
    LocalFree(Stack);
}

/*
 * SetSecurityInfo / SetNamedSecurityInfo on a file object with a DACL. If it is a directory (not a reparse point),
 * the change goes down to what exists below it (AccpPropagateToFiles) once the set has succeeded.
 */
static DWORD
AccpSetFileSecurity(IN HANDLE File,
                    IN SECURITY_INFORMATION SecurityInfo,
                    IN PSECURITY_DESCRIPTOR pSecurityDescriptor)
{
    FILE_BASIC_INFORMATION Basic;
    PSECURITY_DESCRIPTOR OldSd = NULL, NewSd;
    HANDLE Directory = NULL;
    BOOLEAN DirectorySynchronous = TRUE;
    IO_STATUS_BLOCK Iosb;
    ACCP_FILE_WALK Walk;
    NTSTATUS Status;

    /* the directory, reopened through the handle for the walk; not a link, not a file */
    if ((SecurityInfo & DACL_SECURITY_INFORMATION) &&
        NT_SUCCESS(AccpOpenRelative(File, NULL, 0, READ_CONTROL | FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, 0,
                                    &Directory, &DirectorySynchronous)))
    {
        if (!NT_SUCCESS(NtQueryInformationFile(Directory, &Iosb, &Basic, sizeof(Basic), FileBasicInformation)) ||
            !(Basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            (OldSd = AccpQueryFileSd(Directory)) == NULL)
        {
            NtClose(Directory);
            Directory = NULL;
        }
    }

    Status = NtSetSecurityObject(File, SecurityInfo, pSecurityDescriptor);
    if (!NT_SUCCESS(Status))
    {
        if (Directory != NULL)
            NtClose(Directory);
        if (OldSd != NULL)
            LocalFree(OldSd);
        return RtlNtStatusToDosError(Status);
    }

    if (Directory != NULL)
    {
        NewSd = AccpQueryFileSd(Directory);
        if (NewSd != NULL)
        {
            AccpPropagateToFiles(Directory, DirectorySynchronous, NewSd, OldSd, &Walk);
            DPRINT("Propagated: %lu checked, %lu updated, %lu skipped, %lu too deep\n",
                   Walk.Checked, Walk.Updated, Walk.Skipped, Walk.TooDeep);
        }
        else
        {
            NtClose(Directory);
            LocalFree(OldSd);
        }
    }
    return ERROR_SUCCESS;
}

/* The object types that Get/SetSecurityInfo refuse with ERROR_INVALID_PARAMETER, whatever the handle is
 * (measured on Windows Server 2022: advapi32_winetest security test_GetSecurityInfo) */
static BOOL
AccpIsInvalidHandleObjectType(SE_OBJECT_TYPE ObjectType)
{
    switch (ObjectType)
    {
        case SE_UNKNOWN_OBJECT_TYPE:
        case SE_DS_OBJECT:
        case SE_DS_OBJECT_ALL:
        case SE_PROVIDER_DEFINED_OBJECT:
        case SE_REGISTRY_WOW64_32KEY:
        case SE_REGISTRY_WOW64_64KEY:
            return TRUE;

        default:
            return (ULONG)ObjectType > (ULONG)SE_REGISTRY_WOW64_64KEY;
    }
}


/*
 * The handle of a registry key query must be a key: a handle of another object type is ERROR_INVALID_HANDLE
 * (RegGetKeySecurity itself does not look at the type), and HKEY_DYN_DATA is not implemented.
 */
static DWORD
AccpCheckRegistryKeyHandle(IN HANDLE Handle)
{
    union
    {
        OBJECT_TYPE_INFORMATION Info;
        BYTE Raw[sizeof(OBJECT_TYPE_INFORMATION) + 64 * sizeof(WCHAR)];
    } Type;
    NTSTATUS Status;

    /* the predefined keys are checked by the registry functions */
    if (((ULONG_PTR)Handle & 0xF0000000) == 0x80000000)
        return (HKEY)Handle == HKEY_DYN_DATA ? ERROR_CALL_NOT_IMPLEMENTED : ERROR_SUCCESS;

    Status = NtQueryObject(Handle, ObjectTypeInformation, &Type, sizeof(Type), NULL);
    if (!NT_SUCCESS(Status))
        return ERROR_INVALID_HANDLE;

    if (Type.Info.TypeName.Length != 3 * sizeof(WCHAR) ||
        _wcsnicmp(Type.Info.TypeName.Buffer, L"Key", 3) != 0)
        return ERROR_INVALID_HANDLE;

    return ERROR_SUCCESS;
}


/*
 * The SACL of a key through GetSecurityInfo: as measured on Windows Server 2022 the key is opened again by its name
 * with ACCESS_SYSTEM_SECURITY, so the privilege is checked when the SACL is read. A handle opened without the right
 * works while the caller holds SeSecurityPrivilege enabled, and a handle opened with it stops working once the
 * privilege is disabled (the kernel itself only looks at the right of the handle: NtQuerySecurityObject, measured
 * the same way). The caller closes the handle that is returned.
 */
static DWORD
AccpReopenKeyForSacl(IN HANDLE Handle,
                     OUT PHANDLE Reopened)
{
    BYTE Buffer[sizeof(OBJECT_NAME_INFORMATION) + 520 * sizeof(WCHAR)];
    POBJECT_NAME_INFORMATION Name = (POBJECT_NAME_INFORMATION)Buffer;
    OBJECT_ATTRIBUTES Oa;
    UNICODE_STRING Empty;
    NTSTATUS Status;

    *Reopened = NULL;

    /*
     * The key itself, not whatever has its name now: an open relative to the handle with an empty name. It cannot
     * pick another key after a rename, has no limit on the length of the name and does not resolve a link or a
     * redirected view again (OBJ_OPENLINK keeps a link key that was opened as such).
     */
    RtlInitUnicodeString(&Empty, L"");
    InitializeObjectAttributes(&Oa, &Empty, OBJ_CASE_INSENSITIVE | OBJ_OPENLINK, Handle, NULL);
    Status = NtOpenKey(Reopened, READ_CONTROL | ACCESS_SYSTEM_SECURITY, &Oa);
    if (NT_SUCCESS(Status))
        return ERROR_SUCCESS;
    *Reopened = NULL;

    /* Fallback: the name of the key (a rename in between can pick another key) */
    Status = NtQueryObject(Handle, ObjectNameInformation, Buffer, sizeof(Buffer), NULL);
    if (!NT_SUCCESS(Status) || Name->Name.Length == 0)
        return ERROR_INVALID_HANDLE;

    InitializeObjectAttributes(&Oa, &Name->Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(Reopened, READ_CONTROL | ACCESS_SYSTEM_SECURITY, &Oa);
    if (!NT_SUCCESS(Status))
    {
        *Reopened = NULL;
        return RtlNtStatusToDosError(Status);
    }

    return ERROR_SUCCESS;
}


/**********************************************************************
 * AccRewriteGetHandleRights				EXPORTED
 *
 * @unimplemented
 */
DWORD WINAPI
AccRewriteGetHandleRights(HANDLE handle,
                          SE_OBJECT_TYPE ObjectType,
                          SECURITY_INFORMATION SecurityInfo,
                          PSID* ppsidOwner,
                          PSID* ppsidGroup,
                          PACL* ppDacl,
                          PACL* ppSacl,
                          PSECURITY_DESCRIPTOR* ppSecurityDescriptor)
{
    PSECURITY_DESCRIPTOR pSD = NULL;
    ULONG SDSize = 0;
    NTSTATUS Status;
    DWORD LastErr;
    DWORD Ret;

    /* save the last error code */
    LastErr = GetLastError();

    do
    {
        Ret = ERROR_SUCCESS;

        /* allocate a buffer large enough to hold the
           security descriptor we need to return */
        SDSize += 0x100;
        if (pSD == NULL)
        {
            pSD = LocalAlloc(LMEM_FIXED,
                             (SIZE_T)SDSize);
        }
        else
        {
            PSECURITY_DESCRIPTOR newSD;

            newSD = LocalReAlloc((HLOCAL)pSD,
                                 (SIZE_T)SDSize,
                                 LMEM_MOVEABLE);
            if (newSD != NULL)
                pSD = newSD;
        }

        if (pSD == NULL)
        {
            Ret = GetLastError();
            break;
        }

        /* perform the actual query depending on the object type */
        switch (ObjectType)
        {
            case SE_REGISTRY_KEY:
            {
                HANDLE KeyHandle = handle;
                HANDLE Reopened = NULL;

                Ret = AccpCheckRegistryKeyHandle(handle);
                if (Ret != ERROR_SUCCESS)
                    break;

                /* the SACL: the key is opened again with ACCESS_SYSTEM_SECURITY (a predefined key has no handle to ask) */
                if ((SecurityInfo & SACL_SECURITY_INFORMATION) &&
                    ((ULONG_PTR)handle & 0xF0000000) != 0x80000000)
                {
                    Ret = AccpReopenKeyForSacl(handle, &Reopened);
                    if (Ret != ERROR_SUCCESS)
                        break;
                    KeyHandle = Reopened;
                }

                Ret = (DWORD)RegGetKeySecurity((HKEY)KeyHandle,
                                               SecurityInfo,
                                               pSD,
                                               &SDSize);
                if (Reopened != NULL)
                    NtClose(Reopened);
                break;
            }

            case SE_FILE_OBJECT:
                /* FIXME - handle console handles? */
            case SE_KERNEL_OBJECT:
            case SE_WMIGUID_OBJECT:
            {
                Status = NtQuerySecurityObject(handle,
                                               SecurityInfo,
                                               pSD,
                                               SDSize,
                                               &SDSize);
                if (!NT_SUCCESS(Status))
                {
                    Ret = RtlNtStatusToDosError(Status);
                }
                break;
            }

            case SE_SERVICE:
            {
                if (!QueryServiceObjectSecurity((SC_HANDLE)handle,
                                                SecurityInfo,
                                                pSD,
                                                SDSize,
                                                &SDSize))
                {
                    Ret = GetLastError();
                }
                break;
            }

            case SE_WINDOW_OBJECT:
            {
                if (!GetUserObjectSecurity(handle,
                                           &SecurityInfo,
                                           pSD,
                                           SDSize,
                                           &SDSize))
                {
                    Ret = GetLastError();
                }
                break;
            }

            default:
            {
                if (AccpIsInvalidHandleObjectType(ObjectType))
                {
                    Ret = ERROR_INVALID_PARAMETER;
                    break;
                }

                UNIMPLEMENTED;
                Ret = ERROR_CALL_NOT_IMPLEMENTED;
                break;
            }
        }

    } while (Ret == ERROR_INSUFFICIENT_BUFFER);

    if (Ret == ERROR_SUCCESS)
    {
        BOOL Present, Defaulted;

        /* the ACEs of a key that its parent passes on are reported as inherited */
        if (ObjectType == SE_REGISTRY_KEY && (SecurityInfo & DACL_SECURITY_INFORMATION))
        {
            PSECURITY_DESCRIPTOR ParentSd = AccpQueryParentKeySd((HKEY)handle, FALSE, NULL);

            if (ParentSd != NULL)
            {
                PSECURITY_DESCRIPTOR OwnerSd = NULL;
                PSID KeyOwner = NULL, KeyGroup = NULL;
                DWORD OwnerSize = 0;

                /* the expected set is built with the owner and group of the key, whatever was asked for */
                if ((SecurityInfo & (OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION)) !=
                    (OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION))
                {
                    RegGetKeySecurity((HKEY)handle, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION,
                                      NULL, &OwnerSize);
                    if (OwnerSize != 0)
                        OwnerSd = LocalAlloc(LMEM_FIXED, OwnerSize);
                    if (OwnerSd != NULL &&
                        RegGetKeySecurity((HKEY)handle, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION,
                                          OwnerSd, &OwnerSize) == ERROR_SUCCESS)
                    {
                        GetSecurityDescriptorOwner(OwnerSd, &KeyOwner, &Defaulted);
                        GetSecurityDescriptorGroup(OwnerSd, &KeyGroup, &Defaulted);
                    }
                }
                AccpMarkInheritedAces(pSD, ParentSd, KeyOwner, KeyGroup);
                AccpReportProtectedDacl(pSD, ParentSd, KeyOwner, KeyGroup);
                if (OwnerSd != NULL)
                    LocalFree(OwnerSd);
                LocalFree(ParentSd);
            }
        }

        if (SecurityInfo & OWNER_SECURITY_INFORMATION && ppsidOwner != NULL)
        {
            *ppsidOwner = NULL;
            if (!GetSecurityDescriptorOwner(pSD,
                                            ppsidOwner,
                                            &Defaulted))
            {
                Ret = GetLastError();
                goto Cleanup;
            }
        }

        if (SecurityInfo & GROUP_SECURITY_INFORMATION && ppsidGroup != NULL)
        {
            *ppsidGroup = NULL;
            if (!GetSecurityDescriptorGroup(pSD,
                                            ppsidGroup,
                                            &Defaulted))
            {
                Ret = GetLastError();
                goto Cleanup;
            }
        }

        if (SecurityInfo & DACL_SECURITY_INFORMATION && ppDacl != NULL)
        {
            *ppDacl = NULL;
            if (!GetSecurityDescriptorDacl(pSD,
                                           &Present,
                                           ppDacl,
                                           &Defaulted))
            {
                Ret = GetLastError();
                goto Cleanup;
            }
        }

        /* A label comes in the SACL */
        if ((SecurityInfo & (SACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION)) && ppSacl != NULL)
        {
            *ppSacl = NULL;
            if (!GetSecurityDescriptorSacl(pSD,
                                           &Present,
                                           ppSacl,
                                           &Defaulted))
            {
                Ret = GetLastError();
                goto Cleanup;
            }
        }

        *ppSecurityDescriptor = pSD;
    }
    else
    {
Cleanup:
        if (pSD != NULL)
        {
            LocalFree((HLOCAL)pSD);
        }
    }

    /* restore the last error code */
    SetLastError(LastErr);

    return Ret;
}



/*
 * What SetSecurityInfo and SetNamedSecurityInfo store of the ACEs the caller supplies, on Windows Server 2022
 * (measured, x64 and x86: (A;CI;GW;;;BA)(A;OI;GR;;;BU)(A;OICI;GA;;;SY) and (A;;GA;;;WD)(A;OICI;GR;;;BU) in an unprotected
 * and a protected DACL, (A;OICIIO;GA;;;CO)(A;CIIO;GR;;;BU)(A;;0x1F01FF;;;SY), and (AU;OICIIOSA;GW;;;WD)(AU;SA;0x10000;;;WD)
 * in a SACL, on a file, a directory and a key):
 *  - on a directory or a key an effective ACE with inheritance flags and generic rights becomes two ACEs: an effective one
 *    without inheritance flags (the kernel maps its rights) and an inherit-only copy with the inheritance flags and the
 *    generic rights as they were (CI -> CIIO, OI -> OIIO, OICI -> OICIIO);
 *  - on a file the inheritance flags of every ACE are not stored and its inherit-only ACEs are dropped, in the DACL and the SACL;
 *  - ACEs that are marked inherited, and ACEs of other objects, are left as they are.
 * Returns ERROR_SUCCESS and *NewAcl NULL when nothing changes, else the rewritten ACL (LocalAlloc).
 */
static DWORD
AccpRewriteAclForSet(IN PACL Acl,
                     IN BOOLEAN IsDacl,
                     IN BOOLEAN IsContainer,
                     OUT PACL *NewAcl)
{
    PACE_HEADER Ace;
    ULONG i, Size;
    BOOLEAN Change = FALSE;
    PACL New;
    DWORD Ret = ERROR_SUCCESS;

    *NewAcl = NULL;
    if (Acl == NULL || !IsValidAcl(Acl))
        return ERROR_SUCCESS;

    Ace = (PACE_HEADER)(Acl + 1);
    for (i = 0; i < Acl->AceCount; i++)
    {
        if ((PUCHAR)Ace + sizeof(ACE_HEADER) > (PUCHAR)Acl + Acl->AclSize ||
            (PUCHAR)Ace + Ace->AceSize > (PUCHAR)Acl + Acl->AclSize)
            return ERROR_SUCCESS;
        if (!(Ace->AceFlags & INHERITED_ACE))
        {
            if (!IsContainer)
            {
                if (Ace->AceFlags & (INHERIT_ONLY_ACE | OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | NO_PROPAGATE_INHERIT_ACE))
                    Change = TRUE;
            }
            else if (IsDacl &&
                     (Ace->AceType == ACCESS_ALLOWED_ACE_TYPE || Ace->AceType == ACCESS_DENIED_ACE_TYPE) &&
                     !(Ace->AceFlags & INHERIT_ONLY_ACE) &&
                     (Ace->AceFlags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)) &&
                     Ace->AceSize >= sizeof(ACCESS_ALLOWED_ACE) &&
                     (((PACCESS_ALLOWED_ACE)Ace)->Mask & (GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | GENERIC_ALL)))
                Change = TRUE;
        }
        Ace = (PACE_HEADER)((PUCHAR)Ace + Ace->AceSize);
    }
    if (!Change)
        return ERROR_SUCCESS;

    Size = Acl->AclSize * 2 + sizeof(ACL);
    New = (PACL)LocalAlloc(LMEM_FIXED, Size);
    if (New == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;
    if (!InitializeAcl(New, Size, Acl->AclRevision))
    {
        Ret = GetLastError();
        LocalFree(New);
        return Ret;
    }

    Ace = (PACE_HEADER)(Acl + 1);
    for (i = 0; i < Acl->AceCount && Ret == ERROR_SUCCESS; i++)
    {
        PACE_HEADER Copy = (PACE_HEADER)LocalAlloc(LMEM_FIXED, Ace->AceSize);
        UCHAR Flags = Ace->AceFlags;
        BOOLEAN Split = FALSE;

        if (Copy == NULL)
        {
            Ret = ERROR_NOT_ENOUGH_MEMORY;
            break;
        }
        RtlCopyMemory(Copy, Ace, Ace->AceSize);

        if (!(Flags & INHERITED_ACE))
        {
            if (!IsContainer)
            {
                if (Flags & INHERIT_ONLY_ACE)
                {
                    LocalFree(Copy);
                    Ace = (PACE_HEADER)((PUCHAR)Ace + Ace->AceSize);
                    continue;
                }
                Copy->AceFlags = Flags & ~(OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | NO_PROPAGATE_INHERIT_ACE);
            }
            else if (IsDacl &&
                     (Ace->AceType == ACCESS_ALLOWED_ACE_TYPE || Ace->AceType == ACCESS_DENIED_ACE_TYPE) &&
                     !(Flags & INHERIT_ONLY_ACE) &&
                     (Flags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)) &&
                     Ace->AceSize >= sizeof(ACCESS_ALLOWED_ACE) &&
                     (((PACCESS_ALLOWED_ACE)Ace)->Mask & (GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | GENERIC_ALL)))
            {
                /* the effective ACE first, without inheritance flags; its generic rights are mapped when it is stored */
                Copy->AceFlags = Flags & ~(OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | NO_PROPAGATE_INHERIT_ACE);
                Split = TRUE;
            }
        }

        if (!AddAce(New, Acl->AclRevision, MAXDWORD, Copy, Copy->AceSize))
            Ret = GetLastError();
        if (Ret == ERROR_SUCCESS && Split)
        {
            /* then the inherit-only copy with the generic rights */
            RtlCopyMemory(Copy, Ace, Ace->AceSize);
            Copy->AceFlags = (Flags & (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | NO_PROPAGATE_INHERIT_ACE)) | INHERIT_ONLY_ACE |
                             (Flags & ~VALID_INHERIT_FLAGS & ~INHERIT_ONLY_ACE);
            if (!AddAce(New, Acl->AclRevision, MAXDWORD, Copy, Copy->AceSize))
                Ret = GetLastError();
        }
        LocalFree(Copy);
        Ace = (PACE_HEADER)((PUCHAR)Ace + Ace->AceSize);
    }

    if (Ret != ERROR_SUCCESS)
    {
        LocalFree(New);
        return Ret;
    }
    *NewAcl = New;
    return ERROR_SUCCESS;
}

/* Whether the file or directory behind a handle is a directory; FALSE when that cannot be told (nothing is rewritten then) */
static BOOLEAN
AccpHandleIsDirectory(IN HANDLE Handle,
                      OUT PBOOLEAN Known)
{
    BYTE Buffer[sizeof(OBJECT_NAME_INFORMATION) + 520 * sizeof(WCHAR)];
    POBJECT_NAME_INFORMATION Name = (POBJECT_NAME_INFORMATION)Buffer;
    FILE_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK Iosb;
    OBJECT_ATTRIBUTES Oa;
    NTSTATUS Status;

    *Known = FALSE;
    Status = NtQueryInformationFile(Handle, &Iosb, &Basic, sizeof(Basic), FileBasicInformation);
    if (NT_SUCCESS(Status))
    {
        *Known = TRUE;
        return (Basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }

    /* no FILE_READ_ATTRIBUTES on the handle: ask for the attributes by the name of the object */
    Status = NtQueryObject(Handle, ObjectNameInformation, Buffer, sizeof(Buffer), NULL);
    if (!NT_SUCCESS(Status) || Name->Name.Length == 0)
        return FALSE;
    InitializeObjectAttributes(&Oa, &Name->Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtQueryAttributesFile(&Oa, &Basic);
    if (!NT_SUCCESS(Status))
        return FALSE;
    *Known = TRUE;
    return (Basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

/*
 * The descriptor to set for a key, a file or a directory (see AccpRewriteAclForSet): Rewritten is filled and returned when the DACL
 * or SACL changes, with the buffers to free in Dacl and Sacl; otherwise the caller's descriptor is returned.
 */
static PSECURITY_DESCRIPTOR
AccpRewriteForSet(IN HANDLE Handle,
                  IN SE_OBJECT_TYPE ObjectType,
                  IN SECURITY_INFORMATION SecurityInfo,
                  IN PSECURITY_DESCRIPTOR Sd,
                  OUT PSECURITY_DESCRIPTOR Rewritten,
                  OUT PACL *Dacl,
                  OUT PACL *Sacl)
{
    BOOLEAN IsContainer, Known = TRUE, Present, Defaulted;
    PACL OldDacl = NULL, OldSacl = NULL;
    PSID Owner = NULL, Group = NULL;
    SECURITY_DESCRIPTOR_CONTROL Control;
    ULONG Revision;
    BOOLEAN MarkAuto = FALSE;

    *Dacl = NULL;
    *Sacl = NULL;
    if (Sd == NULL || !(SecurityInfo & (DACL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION)))
        return Sd;
    if (ObjectType == SE_REGISTRY_KEY)
        IsContainer = TRUE;
    else if (ObjectType == SE_FILE_OBJECT)
        IsContainer = AccpHandleIsDirectory(Handle, &Known);
    else
        return Sd;
    if (!Known)
        return Sd;

    if (SecurityInfo & DACL_SECURITY_INFORMATION)
    {
        RtlGetDaclSecurityDescriptor(Sd, &Present, &OldDacl, &Defaulted);
        if (!Present || AccpRewriteAclForSet(OldDacl, TRUE, IsContainer, Dacl) != ERROR_SUCCESS)
            *Dacl = NULL;

        /*
         * The DACL of a file or directory that is set carries SE_DACL_AUTO_INHERITED afterwards, protected or not
         * (measured on Windows Server 2022, SetNamedSecurityInfo with PROTECTED_DACL_SECURITY_INFORMATION, with
         * UNPROTECTED_DACL_SECURITY_INFORMATION and with neither: the SDDL reads D:PAI, D:AI and D:AI)
         */
        if (ObjectType == SE_FILE_OBJECT && Present && OldDacl != NULL)
            MarkAuto = TRUE;
    }
    /* a key keeps its SACL as given */
    if ((SecurityInfo & SACL_SECURITY_INFORMATION) && ObjectType == SE_FILE_OBJECT)
    {
        RtlGetSaclSecurityDescriptor(Sd, &Present, &OldSacl, &Defaulted);
        if (!Present || AccpRewriteAclForSet(OldSacl, FALSE, IsContainer, Sacl) != ERROR_SUCCESS)
            *Sacl = NULL;
    }
    if (*Dacl == NULL && *Sacl == NULL && !MarkAuto)
        return Sd;

    /* the same descriptor with the rewritten ACLs: owner, group and control as given */
    RtlGetOwnerSecurityDescriptor(Sd, &Owner, &Defaulted);
    RtlGetGroupSecurityDescriptor(Sd, &Group, &Defaulted);
    RtlGetControlSecurityDescriptor(Sd, &Control, &Revision);
    RtlGetDaclSecurityDescriptor(Sd, &Present, &OldDacl, &Defaulted);
    RtlGetSaclSecurityDescriptor(Sd, &Present, &OldSacl, &Defaulted);
    InitializeSecurityDescriptor(Rewritten, SECURITY_DESCRIPTOR_REVISION);
    if (Owner)
        SetSecurityDescriptorOwner(Rewritten, Owner, FALSE);
    if (Group)
        SetSecurityDescriptorGroup(Rewritten, Group, FALSE);
    if (Control & SE_DACL_PRESENT)
        SetSecurityDescriptorDacl(Rewritten, TRUE, *Dacl ? *Dacl : OldDacl, FALSE);
    if (Control & SE_SACL_PRESENT)
        SetSecurityDescriptorSacl(Rewritten, TRUE, *Sacl ? *Sacl : OldSacl, FALSE);
    SetSecurityDescriptorControl(Rewritten,
                                 SE_DACL_PROTECTED | SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED |
                                 SE_SACL_PROTECTED | SE_SACL_AUTO_INHERIT_REQ | SE_SACL_AUTO_INHERITED,
                                 (Control & (SE_DACL_PROTECTED | SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED |
                                             SE_SACL_PROTECTED | SE_SACL_AUTO_INHERIT_REQ | SE_SACL_AUTO_INHERITED)) |
                                 (MarkAuto ? (SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED) : 0));
    return Rewritten;
}

/**********************************************************************
 * AccRewriteSetHandleRights				EXPORTED
 *
 * @unimplemented
 */
DWORD WINAPI
AccRewriteSetHandleRights(HANDLE handle,
                          SE_OBJECT_TYPE ObjectType,
                          SECURITY_INFORMATION SecurityInfo,
                          PSECURITY_DESCRIPTOR pSecurityDescriptor)
{
    NTSTATUS Status;
    DWORD LastErr;
    DWORD Ret = ERROR_SUCCESS;
    SECURITY_DESCRIPTOR Rewritten;
    PACL RewrittenDacl = NULL, RewrittenSacl = NULL;

    /* save the last error code */
    LastErr = GetLastError();

    /* what a key, a file or a directory stores of the ACEs the caller supplies (see AccpRewriteAclForSet) */
    pSecurityDescriptor = AccpRewriteForSet(handle, ObjectType, SecurityInfo, pSecurityDescriptor,
                                            &Rewritten, &RewrittenDacl, &RewrittenSacl);

    /* set the security according to the object type */
    switch (ObjectType)
    {
        case SE_REGISTRY_KEY:
        {
            Ret = AccpSetKeySecurity((HKEY)handle,
                                     SecurityInfo,
                                     pSecurityDescriptor);
            break;
        }

        case SE_FILE_OBJECT:
        {
            /* FIXME - handle console handles? */
            Ret = AccpSetFileSecurity(handle,
                                      SecurityInfo,
                                      pSecurityDescriptor);
            break;
        }

        case SE_KERNEL_OBJECT:
        case SE_WMIGUID_OBJECT:
        {
            Status = NtSetSecurityObject(handle,
                                         SecurityInfo,
                                         pSecurityDescriptor);
            if (!NT_SUCCESS(Status))
            {
                Ret = RtlNtStatusToDosError(Status);
            }
            break;
        }

        case SE_SERVICE:
        {
            if (!SetServiceObjectSecurity((SC_HANDLE)handle,
                                          SecurityInfo,
                                          pSecurityDescriptor))
            {
                Ret = GetLastError();
            }
            break;
        }

        case SE_WINDOW_OBJECT:
        {
            if (!SetUserObjectSecurity(handle,
                                       &SecurityInfo,
                                       pSecurityDescriptor))
            {
                Ret = GetLastError();
            }
            break;
        }

        default:
        {
            if (AccpIsInvalidHandleObjectType(ObjectType))
            {
                Ret = ERROR_INVALID_PARAMETER;
                break;
            }

            UNIMPLEMENTED;
            Ret = ERROR_CALL_NOT_IMPLEMENTED;
            break;
        }
    }


    if (RewrittenDacl != NULL)
        LocalFree(RewrittenDacl);
    if (RewrittenSacl != NULL)
        LocalFree(RewrittenSacl);

    /* restore the last error code */
    SetLastError(LastErr);

    return Ret;
}


static DWORD
AccpOpenNamedObject(LPWSTR pObjectName,
                    SE_OBJECT_TYPE ObjectType,
                    SECURITY_INFORMATION SecurityInfo,
                    PHANDLE Handle,
                    PHANDLE Handle2,
                    BOOL Write)
{
    LPWSTR lpPath;
    NTSTATUS Status;
    ACCESS_MASK DesiredAccess = (ACCESS_MASK)0;
    DWORD Ret = ERROR_SUCCESS;

    /* determine the required access rights */
    switch (ObjectType)
    {
        case SE_REGISTRY_KEY:
        case SE_FILE_OBJECT:
        case SE_KERNEL_OBJECT:
        case SE_SERVICE:
        case SE_WINDOW_OBJECT:
            if (Write)
            {
                SetSecurityAccessMask(SecurityInfo,
                                      (PDWORD)&DesiredAccess);
            }
            else
            {
                QuerySecurityAccessMask(SecurityInfo,
                                        (PDWORD)&DesiredAccess);
            }
            break;

        default:
            break;
    }

    /* make a copy of the path if we're modifying the string */
    switch (ObjectType)
    {
        case SE_REGISTRY_KEY:
        case SE_SERVICE:
            lpPath = (LPWSTR)LocalAlloc(LMEM_FIXED,
                                        (wcslen(pObjectName) + 1) * sizeof(WCHAR));
            if (lpPath == NULL)
            {
                Ret = GetLastError();
                goto Cleanup;
            }

            wcscpy(lpPath,
                   pObjectName);
            break;

        default:
            lpPath = pObjectName;
            break;
    }

    /* open a handle to the path depending on the object type */
    switch (ObjectType)
    {
        case SE_FILE_OBJECT:
        {
            IO_STATUS_BLOCK IoStatusBlock;
            OBJECT_ATTRIBUTES ObjectAttributes;
            UNICODE_STRING FileName;

            if (!RtlDosPathNameToNtPathName_U(pObjectName,
                                              &FileName,
                                              NULL,
                                              NULL))
            {
                Ret = ERROR_INVALID_NAME;
                goto Cleanup;
            }

            InitializeObjectAttributes(&ObjectAttributes,
                                       &FileName,
                                       OBJ_CASE_INSENSITIVE,
                                       NULL,
                                       NULL);

            /* Security queries and updates do no I/O on the handle and, as on Windows, apply to a junction or
               symbolic link itself. Asking for SYNCHRONIZE would make an
               explicit deny of SYNCHRONIZE (which icacls /deny W produces) lock the owner out of the DACL. */
            Status = NtOpenFile(Handle,
                                DesiredAccess,
                                &ObjectAttributes,
                                &IoStatusBlock,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                FILE_OPEN_REPARSE_POINT);

            RtlFreeHeap(RtlGetProcessHeap(),
                        0,
                        FileName.Buffer);

            if (!NT_SUCCESS(Status))
            {
                Ret = RtlNtStatusToDosError(Status);
            }
            break;
        }

        case SE_REGISTRY_KEY:
        {
            static const struct
            {
                HKEY hRootKey;
                LPCWSTR szRootKey;
            } AccRegRootKeys[] =
            {
                {HKEY_CLASSES_ROOT, L"CLASSES_ROOT"},
                {HKEY_CURRENT_USER, L"CURRENT_USER"},
                {HKEY_LOCAL_MACHINE, L"MACHINE"},
                {HKEY_USERS, L"USERS"},
                {HKEY_CURRENT_CONFIG, L"CONFIG"},
            };
            LPWSTR lpMachineName, lpRootKeyName, lpKeyName;
            HKEY hRootKey = NULL;
            UINT i;

            /* parse the registry path */
            if (lpPath[0] == L'\\' && lpPath[1] == L'\\')
            {
                lpMachineName = lpPath;

                lpRootKeyName = wcschr(lpPath + 2,
                                       L'\\');
                if (lpRootKeyName == NULL)
                    goto ParseRegErr;
                else
                    *(lpRootKeyName++) = L'\0';
            }
            else
            {
                lpMachineName = NULL;
                lpRootKeyName = lpPath;
            }

            lpKeyName = wcschr(lpRootKeyName,
                               L'\\');
            if (lpKeyName != NULL)
            {
                *(lpKeyName++) = L'\0';
            }

            for (i = 0;
                 i != sizeof(AccRegRootKeys) / sizeof(AccRegRootKeys[0]);
                 i++)
            {
                if (!_wcsicmp(lpRootKeyName,
                             AccRegRootKeys[i].szRootKey))
                {
                    hRootKey = AccRegRootKeys[i].hRootKey;
                    break;
                }
            }

            if (hRootKey == NULL)
            {
ParseRegErr:
                /* FIXME - right error code? */
                Ret = ERROR_INVALID_PARAMETER;
                goto Cleanup;
            }

            /* open the registry key */
            if (lpMachineName != NULL)
            {
                Ret = RegConnectRegistry(lpMachineName,
                                         hRootKey,
                                         (PHKEY)Handle2);

                if (Ret != ERROR_SUCCESS)
                    goto Cleanup;

                hRootKey = (HKEY)(*Handle2);
            }

            Ret = RegOpenKeyEx(hRootKey,
                               lpKeyName,
                               0,
                               (REGSAM)DesiredAccess,
                               (PHKEY)Handle);
            if (Ret != ERROR_SUCCESS)
            {
                if (*Handle2 != NULL)
                {
                    RegCloseKey((HKEY)(*Handle2));
                }

                goto Cleanup;
            }
            break;
        }

        case SE_SERVICE:
        {
            LPWSTR lpServiceName, lpMachineName;

            /* parse the service path */
            if (lpPath[0] == L'\\' && lpPath[1] == L'\\')
            {
                DesiredAccess |= SC_MANAGER_CONNECT;

                lpMachineName = lpPath;

                lpServiceName = wcschr(lpPath + 2,
                                       L'\\');
                if (lpServiceName == NULL)
                {
                    /* FIXME - right error code? */
                    Ret = ERROR_INVALID_PARAMETER;
                    goto Cleanup;
                }
                else
                    *(lpServiceName++) = L'\0';
            }
            else
            {
                lpMachineName = NULL;
                lpServiceName = lpPath;
            }

            /* open the service: the rights are the service's, the manager is only connected to (a user who may
               read or change the service's security has no such right on the service controller) */
            *Handle2 = (HANDLE)OpenSCManager(lpMachineName,
                                             NULL,
                                             SC_MANAGER_CONNECT);
            if (*Handle2 == NULL)
            {
                Ret = GetLastError();
                ASSERT(Ret != ERROR_SUCCESS);
                goto Cleanup;
            }

            DesiredAccess &= ~SC_MANAGER_CONNECT;
            *Handle = (HANDLE)OpenService((SC_HANDLE)(*Handle2),
                                          lpServiceName,
                                          (DWORD)DesiredAccess);
            if (*Handle == NULL)
            {
                Ret = GetLastError();
                ASSERT(Ret != ERROR_SUCCESS);
                ASSERT(*Handle2 != NULL);
                CloseServiceHandle((SC_HANDLE)(*Handle2));

                goto Cleanup;
            }
            break;
        }

        case SE_KERNEL_OBJECT:
        {
            /* A named kernel object, as the Create/Open functions take the name
               (e.g. "Global\\name"): the object type is not given, so try each
               type that has a name in turn. A name that exists with another type
               fails with ERROR_INVALID_HANDLE and the search goes on; a name that
               exists but is not readable ends it with ERROR_ACCESS_DENIED. */
            HANDLE WINAPI OpenJobObjectW(DWORD, BOOL, LPCWSTR);
            typedef HANDLE (WINAPI *PFN_OPENNAMED)(DWORD, BOOL, LPCWSTR);
            static const PFN_OPENNAMED OpenFns[] =
            {
                (PFN_OPENNAMED)OpenEventW,
                (PFN_OPENNAMED)OpenMutexW,
                (PFN_OPENNAMED)OpenSemaphoreW,
                (PFN_OPENNAMED)OpenWaitableTimerW,
                (PFN_OPENNAMED)OpenFileMappingW,
                (PFN_OPENNAMED)OpenJobObjectW,
            };
            DWORD Denied = ERROR_SUCCESS;
            UINT i;

            if (pObjectName[0] == L'\0')
            {
                /* Windows: GetNamedSecurityInfo(SE_KERNEL_OBJECT, L"") is ERROR_INVALID_HANDLE */
                Ret = ERROR_INVALID_HANDLE;
                goto Cleanup;
            }

            Ret = ERROR_FILE_NOT_FOUND;
            for (i = 0; i != sizeof(OpenFns) / sizeof(OpenFns[0]); i++)
            {
                HANDLE h = OpenFns[i]((DWORD)DesiredAccess, FALSE, pObjectName);
                if (h != NULL)
                {
                    *Handle = h;
                    Ret = ERROR_SUCCESS;
                    goto Cleanup;
                }
                if (GetLastError() == ERROR_ACCESS_DENIED)
                    Denied = ERROR_ACCESS_DENIED;
            }
            if (Denied != ERROR_SUCCESS)
                Ret = Denied;
            break;
        }

        default:
        {
            UNIMPLEMENTED;
            Ret = ERROR_CALL_NOT_IMPLEMENTED;
            break;
        }
    }

Cleanup:
    if (lpPath != NULL && lpPath != pObjectName)
    {
        LocalFree((HLOCAL)lpPath);
    }

    return Ret;
}


static VOID
AccpCloseObjectHandle(SE_OBJECT_TYPE ObjectType,
                      HANDLE Handle,
                      HANDLE Handle2)
{
    ASSERT(Handle != NULL);

    /* close allocated handles depending on the object type */
    switch (ObjectType)
    {
        case SE_REGISTRY_KEY:
            RegCloseKey((HKEY)Handle);
            if (Handle2 != NULL)
                RegCloseKey((HKEY)Handle2);
            break;

        case SE_FILE_OBJECT:
            NtClose(Handle);
            break;

        case SE_KERNEL_OBJECT:
        case SE_WINDOW_OBJECT:
            CloseHandle(Handle);
            break;

        case SE_SERVICE:
            CloseServiceHandle((SC_HANDLE)Handle);
            ASSERT(Handle2 != NULL);
            CloseServiceHandle((SC_HANDLE)Handle2);
            break;

        default:
            break;
    }
}


/**********************************************************************
 * AccRewriteGetNamedRights				EXPORTED
 *
 * @unimplemented
 */
DWORD WINAPI
AccRewriteGetNamedRights(LPWSTR pObjectName,
                         SE_OBJECT_TYPE ObjectType,
                         SECURITY_INFORMATION SecurityInfo,
                         PSID* ppsidOwner,
                         PSID* ppsidGroup,
                         PACL* ppDacl,
                         PACL* ppSacl,
                         PSECURITY_DESCRIPTOR* ppSecurityDescriptor)
{
    HANDLE Handle = NULL;
    HANDLE Handle2 = NULL;
    DWORD LastErr;
    DWORD Ret;

    /* save the last error code */
    LastErr = GetLastError();

    /* create the handle */
    Ret = AccpOpenNamedObject(pObjectName,
                              ObjectType,
                              SecurityInfo,
                              &Handle,
                              &Handle2,
                              FALSE);

    if (Ret == ERROR_SUCCESS)
    {
        ASSERT(Handle != NULL);

        /* perform the operation */
        Ret = AccRewriteGetHandleRights(Handle,
                                        ObjectType,
                                        SecurityInfo,
                                        ppsidOwner,
                                        ppsidGroup,
                                        ppDacl,
                                        ppSacl,
                                        ppSecurityDescriptor);

        /* close opened handles */
        AccpCloseObjectHandle(ObjectType,
                              Handle,
                              Handle2);
    }

    /* restore the last error code */
    SetLastError(LastErr);

    return Ret;
}



/*
 * Inheritance from the parent container for SetNamedSecurityInfo with
 * UNPROTECTED_DACL_SECURITY_INFORMATION: the new DACL holds the caller's explicit
 * ACEs followed by the parent's inheritable ACEs, marked INHERITED_ACE. The rules follow
 * the ones the kernel applies to a new object.
 */
static BOOLEAN
AccpShouldInheritAce(IN UCHAR AceFlags,
                     OUT PUCHAR NewAceFlags,
                     IN BOOLEAN IsDirectory)
{
    if (!IsDirectory)
    {
        if (!(AceFlags & OBJECT_INHERIT_ACE))
            return FALSE;

        *NewAceFlags = AceFlags & ~VALID_INHERIT_FLAGS;
        return TRUE;
    }

    if (AceFlags & NO_PROPAGATE_INHERIT_ACE)
    {
        if (!(AceFlags & CONTAINER_INHERIT_ACE))
            return FALSE;

        *NewAceFlags = AceFlags & ~VALID_INHERIT_FLAGS;
        return TRUE;
    }

    if (AceFlags & CONTAINER_INHERIT_ACE)
    {
        *NewAceFlags = CONTAINER_INHERIT_ACE | (AceFlags & OBJECT_INHERIT_ACE) | (AceFlags & ~VALID_INHERIT_FLAGS);
        return TRUE;
    }

    if (AceFlags & OBJECT_INHERIT_ACE)
    {
        *NewAceFlags = AceFlags | INHERIT_ONLY_ACE;
        return TRUE;
    }

    return FALSE;
}

static DWORD
AccpAddInheritedAce(IN OUT PACL Acl,
                    IN UCHAR AclRevision,
                    IN PACE_HEADER Ace,
                    IN BOOLEAN IsDirectory,
                    IN PSID Owner OPTIONAL,
                    IN PSID Group OPTIONAL)
{
    static GENERIC_MAPPING FileMapping = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
    static SID_IDENTIFIER_AUTHORITY CreatorAuthority = { SECURITY_CREATOR_SID_AUTHORITY };
    BYTE CreatorOwner[SECURITY_MAX_SID_SIZE], CreatorGroup[SECURITY_MAX_SID_SIZE];
    BYTE Buffer[FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + SECURITY_MAX_SID_SIZE];
    PACCESS_ALLOWED_ACE Out = (PACCESS_ALLOWED_ACE)Buffer;
    PACCESS_ALLOWED_ACE Source = (PACCESS_ALLOWED_ACE)Ace;
    UCHAR AceFlags;
    ACCESS_MASK Mask, SourceMask;
    PSID Sid, SourceSid;
    ULONG Size;
    BOOLEAN WriteTwo = FALSE;

    if (!AccpShouldInheritAce(Ace->AceFlags, &AceFlags, IsDirectory))
        return ERROR_SUCCESS;

    if (Ace->AceType > ACCESS_MAX_MS_V2_ACE_TYPE)
    {
        /* object and compound ACEs are copied with their flags changed only */
        PACE_HEADER Copy = (PACE_HEADER)LocalAlloc(LMEM_FIXED, Ace->AceSize);
        DWORD Ret = ERROR_SUCCESS;

        if (Copy == NULL)
            return ERROR_NOT_ENOUGH_MEMORY;
        RtlCopyMemory(Copy, Ace, Ace->AceSize);
        Copy->AceFlags = AceFlags | INHERITED_ACE;
        if (!AddAce(Acl, AclRevision, MAXDWORD, Copy, Ace->AceSize))
            Ret = GetLastError();
        LocalFree(Copy);
        return Ret;
    }

    SourceMask = Source->Mask;
    SourceSid = (PSID)&Source->SidStart;
    if (Ace->AceSize < FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + sizeof(SID) - sizeof(DWORD) ||
        !RtlValidSid(SourceSid) ||
        FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(SourceSid) > Ace->AceSize)
    {
        return ERROR_INVALID_ACL;
    }

    Mask = SourceMask;
    Sid = SourceSid;

    if (!(AceFlags & INHERIT_ONLY_ACE))
    {
        RtlMapGenericMask(&Mask, &FileMapping);
        Mask &= FileMapping.GenericAll;

        RtlInitializeSid((PSID)CreatorOwner, &CreatorAuthority, 1);
        *RtlSubAuthoritySid((PSID)CreatorOwner, 0) = SECURITY_CREATOR_OWNER_RID;
        RtlInitializeSid((PSID)CreatorGroup, &CreatorAuthority, 1);
        *RtlSubAuthoritySid((PSID)CreatorGroup, 0) = SECURITY_CREATOR_GROUP_RID;

        if (RtlEqualSid(Sid, (PSID)CreatorOwner))
        {
            if (Owner == NULL)
                return ERROR_INVALID_OWNER;
            Sid = Owner;
        }
        else if (RtlEqualSid(Sid, (PSID)CreatorGroup))
        {
            if (Group == NULL)
                return ERROR_INVALID_PRIMARY_GROUP;
            Sid = Group;
        }

        /* an inheritable ACE with generic rights or a creator SID becomes an effective ACE and an inherit-only ACE */
        if (IsDirectory && (AceFlags & CONTAINER_INHERIT_ACE) &&
            (Mask != SourceMask || Sid != SourceSid))
        {
            WriteTwo = TRUE;
        }
    }

    for (;;)
    {
        if (!RtlValidSid(Sid))
            return ERROR_INVALID_SID;
        Size = FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(Sid);

        Out->Header.AceType = Ace->AceType;
        Out->Header.AceFlags = (WriteTwo ? (AceFlags & ~VALID_INHERIT_FLAGS) : AceFlags) | INHERITED_ACE;
        Out->Header.AceSize = (USHORT)Size;
        Out->Mask = Mask;
        if (!NT_SUCCESS(RtlCopySid(Size - FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart), (PSID)&Out->SidStart, Sid)))
            return ERROR_INVALID_SID;
        if (!AddAce(Acl, AclRevision, MAXDWORD, Out, Size))
            return GetLastError();

        if (!WriteTwo)
            break;

        WriteTwo = FALSE;
        Mask = SourceMask;
        Sid = SourceSid;
        AceFlags |= INHERIT_ONLY_ACE;
    }

    return ERROR_SUCCESS;
}

/*
 * The length of the root part of a local or UNC path, including its trailing backslash when there is one:
 * "C:\", "\\server\share\", and the same behind "\\?\" (and "\\?\UNC\"). 0 for other paths.
 */
static SIZE_T
AccpGetPathRootLength(IN PCWSTR Path)
{
    PCWSTR p = Path, q;
    BOOLEAN Unc = FALSE;

    if (p[0] == L'\\' && p[1] == L'\\' && p[2] == L'?' && p[3] == L'\\')
    {
        p += 4;
        if (_wcsnicmp(p, L"UNC\\", 4) == 0)
        {
            p += 4;
            Unc = TRUE;
        }
    }
    else if (p[0] == L'\\' && p[1] == L'\\' && p[2] != L'.' && p[2] != L'?')
    {
        p += 2;
        Unc = TRUE;
    }

    if (!Unc)
    {
        if (((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z')) && p[1] == L':' && p[2] == L'\\')
            return (p + 3) - Path;
        return 0;
    }

    q = p;
    while (*q != UNICODE_NULL && *q != L'\\')
        q++;
    if (*q == UNICODE_NULL)
        return 0;
    q++;
    while (*q != UNICODE_NULL && *q != L'\\')
        q++;
    if (*q == L'\\')
        q++;
    return q - Path;
}

/*
 * Resolves a name to an absolute path once, so that every later query and the final open use the
 * same object even if the current directory changes. An extended path is used as it is:
 * GetFullPathNameW would normalise its components. The result is always an extended path.
 * It is freed with LocalFree.
 */
static DWORD
AccpResolvePath(IN PCWSTR Name,
                OUT PWSTR *Path)
{
    PWSTR Buffer;
    DWORD Length, Capacity = MAX_PATH;

    *Path = NULL;

    if (Name[0] == L'\\' && Name[1] == L'\\' && Name[2] == L'?' && Name[3] == L'\\')
    {
        Length = (DWORD)wcslen(Name);
        Buffer = (PWSTR)LocalAlloc(LMEM_FIXED, (Length + 1) * sizeof(WCHAR));
        if (Buffer == NULL)
            return ERROR_NOT_ENOUGH_MEMORY;
        RtlCopyMemory(Buffer, Name, (Length + 1) * sizeof(WCHAR));
        *Path = Buffer;
        return ERROR_SUCCESS;
    }

    /* the current directory can change between the calls, so retry while the result does not fit */
    for (;;)
    {
        Buffer = (PWSTR)LocalAlloc(LMEM_FIXED, Capacity * sizeof(WCHAR));
        if (Buffer == NULL)
            return ERROR_NOT_ENOUGH_MEMORY;
        Length = GetFullPathNameW(Name, Capacity, Buffer, NULL);
        if (Length == 0)
        {
            /* GetFullPathNameW can fail (an empty name) without setting an error */
            DWORD Ret = GetLastError();

            LocalFree(Buffer);
            return Ret != ERROR_SUCCESS ? Ret : ERROR_INVALID_NAME;
        }
        if (Length < Capacity)
            break;
        LocalFree(Buffer);
        Capacity = Length + 1;
    }

    /*
     * Write the result as an extended path, so that the later queries and the open take it as it is:
     * normalising a normalised path again can change it (trailing dots and spaces of components).
     */
    if (Buffer[0] == L'\\' && Buffer[1] == L'\\' && Buffer[2] != L'?' && Buffer[2] != L'.')
    {
        /* \\server\share\... becomes \\?\UNC\server\share\... */
        PWSTR Extended = (PWSTR)LocalAlloc(LMEM_FIXED, (Length + 8 + 1) * sizeof(WCHAR));

        if (Extended == NULL)
        {
            LocalFree(Buffer);
            return ERROR_NOT_ENOUGH_MEMORY;
        }
        RtlCopyMemory(Extended, L"\\\\?\\UNC\\", 8 * sizeof(WCHAR));
        RtlCopyMemory(Extended + 8, Buffer + 2, (Length - 2 + 1) * sizeof(WCHAR));
        LocalFree(Buffer);
        Buffer = Extended;
    }
    else if (((Buffer[0] >= L'A' && Buffer[0] <= L'Z') || (Buffer[0] >= L'a' && Buffer[0] <= L'z')) &&
             Buffer[1] == L':' && Buffer[2] == L'\\')
    {
        PWSTR Extended = (PWSTR)LocalAlloc(LMEM_FIXED, (Length + 4 + 1) * sizeof(WCHAR));

        if (Extended == NULL)
        {
            LocalFree(Buffer);
            return ERROR_NOT_ENOUGH_MEMORY;
        }
        RtlCopyMemory(Extended, L"\\\\?\\", 4 * sizeof(WCHAR));
        RtlCopyMemory(Extended + 4, Buffer, (Length + 1) * sizeof(WCHAR));
        LocalFree(Buffer);
        Buffer = Extended;
    }

    *Path = Buffer;
    return ERROR_SUCCESS;
}

/*
 * Path is an absolute path from AccpResolvePath.
 * Returns ERROR_SUCCESS with *NewDacl NULL if the object has no parent to inherit from
 * (a volume root, or a parent without DACL); any other failure is an error.
 */
static DWORD
AccpBuildInheritedDacl(IN PCWSTR Path,
                       IN PACL ExplicitDacl OPTIONAL,
                       IN PSID Owner OPTIONAL,
                       IN PSID Group OPTIONAL,
                       OUT PACL *NewDacl)
{
    PWSTR ParentPath = NULL;
    PWCHAR Last;
    DWORD Length, Attributes, Ret;
    SIZE_T RootLength;
    PACL ParentDacl = NULL, Acl = NULL;
    PSECURITY_DESCRIPTOR ParentSd = NULL;
    ACL_SIZE_INFORMATION ParentInfo, ExplicitInfo, NewInfo;
    BOOLEAN IsDirectory;
    ULONG i, AclSize;
    UCHAR Revision;
    PACE_HEADER Ace;

    *NewDacl = NULL;

    RootLength = AccpGetPathRootLength(Path);
    if (RootLength == 0)
        return ERROR_NOT_SUPPORTED;

    Length = (DWORD)wcslen(Path);
    ParentPath = (PWSTR)LocalAlloc(LMEM_FIXED, (Length + 1) * sizeof(WCHAR));
    if (ParentPath == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;
    RtlCopyMemory(ParentPath, Path, (Length + 1) * sizeof(WCHAR));

    while (Length > RootLength && ParentPath[Length - 1] == L'\\')
        ParentPath[--Length] = UNICODE_NULL;
    if (Length <= RootLength)
    {
        /* a volume root or a share has no parent: nothing to ask the file system about */
        Ret = ERROR_SUCCESS;
        goto Cleanup;
    }

    Attributes = GetFileAttributesW(ParentPath);
    if (Attributes == INVALID_FILE_ATTRIBUTES)
    {
        Ret = GetLastError();
        goto Cleanup;
    }
    IsDirectory = (Attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;

    Last = wcsrchr(ParentPath, L'\\');
    if ((SIZE_T)(Last - ParentPath) < RootLength)
        ParentPath[RootLength] = UNICODE_NULL;
    else
        *Last = UNICODE_NULL;

    Ret = AccRewriteGetNamedRights(ParentPath, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                   NULL, NULL, &ParentDacl, NULL, &ParentSd);
    if (Ret != ERROR_SUCCESS)
        goto Cleanup;
    if (ParentDacl == NULL)
    {
        /* a parent without DACL has nothing to inherit */
        Ret = ERROR_SUCCESS;
        goto Cleanup;
    }

    if (!GetAclInformation(ParentDacl, &ParentInfo, sizeof(ParentInfo), AclSizeInformation))
    {
        Ret = GetLastError();
        goto Cleanup;
    }

    ExplicitInfo.AceCount = 0;
    ExplicitInfo.AclBytesInUse = 0;
    Revision = ParentDacl->AclRevision;
    if (ExplicitDacl != NULL)
    {
        if (!GetAclInformation(ExplicitDacl, &ExplicitInfo, sizeof(ExplicitInfo), AclSizeInformation))
        {
            Ret = GetLastError();
            goto Cleanup;
        }
        if (ExplicitDacl->AclRevision > Revision)
            Revision = ExplicitDacl->AclRevision;
    }
    if (Revision < ACL_REVISION)
        Revision = ACL_REVISION;

    /* an inherited ACE can double (effective plus inherit-only) and a creator SID can be replaced by a longer one;
       the ACL is trimmed to the bytes in use afterwards, and AddAce fails if the result does not fit */
    AclSize = sizeof(ACL) + ExplicitInfo.AclBytesInUse + 2 * ParentInfo.AclBytesInUse +
              ParentInfo.AceCount * 2 * SECURITY_MAX_SID_SIZE;
    if (AclSize > 0xFFFC)
        AclSize = 0xFFFC;
    Acl = (PACL)LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, AclSize);
    if (Acl == NULL)
    {
        Ret = ERROR_NOT_ENOUGH_MEMORY;
        goto Cleanup;
    }
    if (!InitializeAcl(Acl, AclSize, Revision))
    {
        Ret = GetLastError();
        goto Cleanup;
    }

    /* the caller's ACEs that are marked inherited are replaced by the freshly computed ones */
    for (i = 0; i < ExplicitInfo.AceCount; i++)
    {
        if (!GetAce(ExplicitDacl, i, (PVOID *)&Ace))
        {
            Ret = GetLastError();
            goto Cleanup;
        }
        if (Ace->AceFlags & INHERITED_ACE)
            continue;
        if (!AddAce(Acl, Revision, MAXDWORD, Ace, Ace->AceSize))
        {
            Ret = GetLastError();
            goto Cleanup;
        }
    }

    for (i = 0; i < ParentInfo.AceCount; i++)
    {
        if (!GetAce(ParentDacl, i, (PVOID *)&Ace))
        {
            Ret = GetLastError();
            goto Cleanup;
        }
        Ret = AccpAddInheritedAce(Acl, Revision, Ace, IsDirectory, Owner, Group);
        if (Ret != ERROR_SUCCESS)
            goto Cleanup;
    }

    /* do not store the unused tail of the buffer in the descriptor */
    if (!GetAclInformation(Acl, &NewInfo, sizeof(NewInfo), AclSizeInformation))
    {
        Ret = GetLastError();
        goto Cleanup;
    }
    Acl->AclSize = (WORD)NewInfo.AclBytesInUse;

    *NewDacl = Acl;
    Acl = NULL;
    Ret = ERROR_SUCCESS;

Cleanup:
    if (Acl != NULL)
        LocalFree(Acl);
    if (ParentSd != NULL)
        LocalFree(ParentSd);
    if (ParentPath != NULL)
        LocalFree(ParentPath);
    return Ret;
}

/* The DACL of the object is protected from inheritance now; TRUE too when that cannot be read (nothing is merged then) */
static BOOLEAN
AccpObjectDaclProtected(IN LPWSTR pObjectName,
                        IN SE_OBJECT_TYPE ObjectType)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    DWORD Revision;
    BOOLEAN Protected = TRUE;

    if (AccRewriteGetNamedRights(pObjectName, ObjectType, DACL_SECURITY_INFORMATION,
                                 NULL, NULL, NULL, NULL, &Sd) == ERROR_SUCCESS)
    {
        if (GetSecurityDescriptorControl(Sd, &Control, &Revision))
            Protected = (Control & SE_DACL_PROTECTED) != 0;
        LocalFree(Sd);
    }
    return Protected;
}

/* The ACL header (revision, size, ACE count) is all zero: no ACL was ever built there */
static BOOLEAN
AccpIsZeroAclHeader(IN PACL Acl)
{
    return Acl->AclRevision == 0 && Acl->Sbz1 == 0 && Acl->AclSize == 0 &&
           Acl->AceCount == 0 && Acl->Sbz2 == 0;
}

/**********************************************************************
 * AccRewriteSetNamedRights				EXPORTED
 *
 * @unimplemented
 */
DWORD WINAPI
AccRewriteSetNamedRights(LPWSTR pObjectName,
                         SE_OBJECT_TYPE ObjectType,
                         SECURITY_INFORMATION SecurityInfo,
                         PSECURITY_DESCRIPTOR pSecurityDescriptor)
{
    HANDLE Handle = NULL;
    HANDLE Handle2 = NULL;
    DWORD LastErr;
    DWORD Ret;

    /* save the last error code */
    LastErr = GetLastError();

    /*
     * An unprotected DACL inherits the parent's inheritable ACEs. So does a DACL set without either protection flag
     * on an object whose DACL is not protected (measured on Windows Server 2022: an empty DACL leaves the inherited
     * entries and the object readable; only PROTECTED_DACL_SECURITY_INFORMATION, or an object that is already
     * protected, gives an empty DACL).
     */
    if (ObjectType == SE_FILE_OBJECT &&
        (SecurityInfo & DACL_SECURITY_INFORMATION) &&
        !(SecurityInfo & PROTECTED_DACL_SECURITY_INFORMATION) &&
        ((SecurityInfo & UNPROTECTED_DACL_SECURITY_INFORMATION) ||
         !AccpObjectDaclProtected(pObjectName, ObjectType)))
    {
        SECURITY_DESCRIPTOR InheritedSd;
        SECURITY_DESCRIPTOR_CONTROL Control;
        DWORD Revision;
        ACL EmptyAcl;
        PWSTR pFullPath = NULL;
        PSECURITY_DESCRIPTOR pOwnSd = NULL;
        PACL pExplicit = NULL, pInherited = NULL;
        PSID pOwner = NULL, pGroup = NULL;
        BOOLEAN Present = FALSE, Defaulted;

        RtlGetDaclSecurityDescriptor(pSecurityDescriptor, &Present, &pExplicit, &Defaulted);

        /*
         * An ACL whose header is all zero (revision, size and ACE count) is what a program gets from an
         * uninitialized ACL structure, and WiX Burn passes one to reset the permissions of its cached files
         * to the inherited ones. It carries no entries, so it is the empty ACL: the object gets the inherited
         * ACEs and nothing else. Any other ACL that is not valid is still refused.
         */
        if (Present && pExplicit != NULL && AccpIsZeroAclHeader(pExplicit) &&
            GetSecurityDescriptorControl(pSecurityDescriptor, &Control, &Revision) &&
            !(Control & SE_SELF_RELATIVE))
        {
            if (InitializeAcl(&EmptyAcl, sizeof(EmptyAcl), ACL_REVISION) &&
                NT_SUCCESS(RtlSetDaclSecurityDescriptor(pSecurityDescriptor, TRUE, &EmptyAcl, Defaulted)))
            {
                pExplicit = &EmptyAcl;
            }
        }

        /* a missing or NULL DACL is set as given */
        if (Present && pExplicit != NULL)
        {
            /* the name is resolved once: every query and the final open use this path */
            Ret = AccpResolvePath(pObjectName, &pFullPath);
            if (Ret != ERROR_SUCCESS)
            {
                SetLastError(LastErr);
                return Ret;
            }

            RtlGetOwnerSecurityDescriptor(pSecurityDescriptor, &pOwner, &Defaulted);
            RtlGetGroupSecurityDescriptor(pSecurityDescriptor, &pGroup, &Defaulted);

            if (pOwner == NULL || pGroup == NULL)
            {
                PSID pCurOwner = NULL, pCurGroup = NULL;

                /* the owner and group are only needed for CREATOR OWNER and CREATOR GROUP ACEs */
                if (AccRewriteGetNamedRights(pFullPath, ObjectType, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION,
                                             &pCurOwner, &pCurGroup, NULL, NULL, &pOwnSd) == ERROR_SUCCESS)
                {
                    if (pOwner == NULL)
                        pOwner = pCurOwner;
                    if (pGroup == NULL)
                        pGroup = pCurGroup;
                }
            }

            Ret = AccpBuildInheritedDacl(pFullPath, pExplicit, pOwner, pGroup, &pInherited);
            if (Ret != ERROR_SUCCESS)
            {
                if (pOwnSd != NULL)
                    LocalFree(pOwnSd);
                LocalFree(pFullPath);
                SetLastError(LastErr);
                return Ret;
            }

            if (pInherited != NULL)
            {
                PSID pSdOwner = NULL, pSdGroup = NULL;
                PACL pSdSacl = NULL;

                Ret = ERROR_SUCCESS;
                if (!InitializeSecurityDescriptor(&InheritedSd, SECURITY_DESCRIPTOR_REVISION) ||
                    !SetSecurityDescriptorDacl(&InheritedSd, TRUE, pInherited, FALSE))
                {
                    Ret = GetLastError();
                }

                if (Ret == ERROR_SUCCESS && (SecurityInfo & OWNER_SECURITY_INFORMATION))
                {
                    RtlGetOwnerSecurityDescriptor(pSecurityDescriptor, &pSdOwner, &Defaulted);
                    if (!SetSecurityDescriptorOwner(&InheritedSd, pSdOwner, FALSE))
                        Ret = GetLastError();
                }
                if (Ret == ERROR_SUCCESS && (SecurityInfo & GROUP_SECURITY_INFORMATION))
                {
                    RtlGetGroupSecurityDescriptor(pSecurityDescriptor, &pSdGroup, &Defaulted);
                    if (!SetSecurityDescriptorGroup(&InheritedSd, pSdGroup, FALSE))
                        Ret = GetLastError();
                }
                /* the mandatory label lives in the SACL; LABEL info must propagate it too, or the label is dropped */
                if (Ret == ERROR_SUCCESS && (SecurityInfo & (SACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION)))
                {
                    RtlGetSaclSecurityDescriptor(pSecurityDescriptor, &Present, &pSdSacl, &Defaulted);
                    if (!SetSecurityDescriptorSacl(&InheritedSd, Present, pSdSacl, FALSE))
                        Ret = GetLastError();

                    /* the SACL keeps the control bits of the caller's descriptor */
                    if (Ret == ERROR_SUCCESS &&
                        GetSecurityDescriptorControl(pSecurityDescriptor, &Control, &Revision) &&
                        !SetSecurityDescriptorControl(&InheritedSd,
                                                      SE_SACL_PROTECTED | SE_SACL_AUTO_INHERIT_REQ | SE_SACL_AUTO_INHERITED,
                                                      Control & (SE_SACL_PROTECTED | SE_SACL_AUTO_INHERIT_REQ | SE_SACL_AUTO_INHERITED)))
                    {
                        Ret = GetLastError();
                    }
                }

                if (Ret == ERROR_SUCCESS)
                {
                    Ret = AccpOpenNamedObject(pFullPath, ObjectType, SecurityInfo, &Handle, &Handle2, TRUE);
                    if (Ret == ERROR_SUCCESS)
                    {
                        Ret = AccRewriteSetHandleRights(Handle, ObjectType, SecurityInfo, &InheritedSd);
                        AccpCloseObjectHandle(ObjectType, Handle, Handle2);
                    }
                }

                LocalFree(pInherited);
                if (pOwnSd != NULL)
                    LocalFree(pOwnSd);
                LocalFree(pFullPath);
                SetLastError(LastErr);
                return Ret;
            }

            /* nothing to inherit (a root or a parent without DACL): set as given, on the resolved path */
            if (pOwnSd != NULL)
                LocalFree(pOwnSd);
            Ret = AccpOpenNamedObject(pFullPath, ObjectType, SecurityInfo, &Handle, &Handle2, TRUE);
            if (Ret == ERROR_SUCCESS)
            {
                Ret = AccRewriteSetHandleRights(Handle, ObjectType, SecurityInfo, pSecurityDescriptor);
                AccpCloseObjectHandle(ObjectType, Handle, Handle2);
            }
            LocalFree(pFullPath);
            SetLastError(LastErr);
            return Ret;
        }
    }

    /* create the handle */
    Ret = AccpOpenNamedObject(pObjectName,
                              ObjectType,
                              SecurityInfo,
                              &Handle,
                              &Handle2,
                              TRUE);

    if (Ret == ERROR_SUCCESS)
    {
        ASSERT(Handle != NULL);

        /* perform the operation */
        Ret = AccRewriteSetHandleRights(Handle,
                                        ObjectType,
                                        SecurityInfo,
                                        pSecurityDescriptor);

        /* close opened handles */
        AccpCloseObjectHandle(ObjectType,
                              Handle,
                              Handle2);
    }

    /* restore the last error code */
    SetLastError(LastErr);

    return Ret;
}


/* the three groups of an ACL in canonical order: audit, denied and allowed (everything else) */
#define ACEGROUP_AUDIT   0
#define ACEGROUP_DENIED  1
#define ACEGROUP_ALLOWED 2

static DWORD
AccpGetAceGroup(IN PACE_HEADER AceHeader)
{
    switch (AceHeader->AceType)
    {
        case SYSTEM_AUDIT_ACE_TYPE:
        case SYSTEM_ALARM_ACE_TYPE:
        case SYSTEM_MANDATORY_LABEL_ACE_TYPE:
        case SYSTEM_AUDIT_OBJECT_ACE_TYPE:
        case SYSTEM_ALARM_OBJECT_ACE_TYPE:
        case SYSTEM_AUDIT_CALLBACK_ACE_TYPE:
        case SYSTEM_ALARM_CALLBACK_ACE_TYPE:
        case SYSTEM_AUDIT_CALLBACK_OBJECT_ACE_TYPE:
        case SYSTEM_ALARM_CALLBACK_OBJECT_ACE_TYPE:
            return ACEGROUP_AUDIT;

        case ACCESS_DENIED_ACE_TYPE:
        case ACCESS_DENIED_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
            return ACEGROUP_DENIED;

        default:
            return ACEGROUP_ALLOWED;
    }
}

/* appends the new denied (Deny) or allowed (otherwise) entries of the list to the new ACL */
static DWORD
AccpAddNewAces(IN OUT PACL pNew,
               IN ULONG cCountOfExplicitEntries,
               IN PEXPLICIT_ACCESS_W pListOfExplicitEntries,
               IN BOOL Deny,
               IN OUT LSA_HANDLE *pPolicyHandle)
{
    GUID ObjectTypeGuid, InheritedObjectTypeGuid;
    DWORD ObjectsPresent;
    BOOL needToClean, bRet;
    PSID pSid;
    ULONG i;
    DWORD Ret;

    for (i = 0; i < cCountOfExplicitEntries; i++)
    {
        if (Deny)
        {
            if (pListOfExplicitEntries[i].grfAccessMode != DENY_ACCESS)
                continue;
        }
        else if (pListOfExplicitEntries[i].grfAccessMode != SET_ACCESS &&
                 pListOfExplicitEntries[i].grfAccessMode != GRANT_ACCESS)
            continue;

        Ret = AccpGetTrusteeSid(&pListOfExplicitEntries[i].Trustee,
                                pPolicyHandle,
                                &pSid,
                                &needToClean);
        if (Ret != ERROR_SUCCESS)
            return Ret;

        ObjectsPresent = AccpGetTrusteeObjects(&pListOfExplicitEntries[i].Trustee,
                                               &ObjectTypeGuid,
                                               &InheritedObjectTypeGuid);

        if (ObjectsPresent == 0)
        {
            if (Deny)
                bRet = AddAccessDeniedAceEx(pNew,
                                            ACL_REVISION,
                                            pListOfExplicitEntries[i].grfInheritance & VALID_INHERIT_FLAGS,
                                            pListOfExplicitEntries[i].grfAccessPermissions,
                                            pSid);
            else
                bRet = AddAccessAllowedAceEx(pNew,
                                             ACL_REVISION,
                                             pListOfExplicitEntries[i].grfInheritance & VALID_INHERIT_FLAGS,
                                             pListOfExplicitEntries[i].grfAccessPermissions,
                                             pSid);
        }
        else
        {
            /* FIXME: Call AddAccessDeniedObjectAce / AddAccessAllowedObjectAce */
            DPRINT1("Object ACEs not yet supported!\n");
            SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
            bRet = FALSE;
        }

        if (needToClean) LocalFree((HLOCAL)pSid);
        if (!bRet)
            return GetLastError();
    }

    return ERROR_SUCCESS;
}

/**********************************************************************
 * AccRewriteSetEntriesInAcl				EXPORTED
 *
 * @implemented
 */
DWORD WINAPI
AccRewriteSetEntriesInAcl(ULONG cCountOfExplicitEntries,
                          PEXPLICIT_ACCESS_W pListOfExplicitEntries,
                          PACL OldAcl,
                          PACL* NewAcl)
{
    PACL pNew = NULL;
    ACL_SIZE_INFORMATION SizeInformation;
    PACE_HEADER pAce;
    UCHAR Revision;
    BOOLEAN KeepAceBuf[8];
    BOOLEAN *pKeepAce = NULL;
    DWORD ObjectsPresent;
    BOOL needToClean;
    PSID pSid1, pSid2;
    ULONG i, j;
    LSA_HANDLE PolicyHandle = NULL;
    DWORD LastErr;
    DWORD Ret = ERROR_SUCCESS;

    /* save the last error code */
    LastErr = GetLastError();

    *NewAcl = NULL;

    /* Get information about previous ACL */
    if (OldAcl)
    {
        if (!GetAclInformation(OldAcl, &SizeInformation, sizeof(ACL_SIZE_INFORMATION), AclSizeInformation))
        {
            Ret = GetLastError();
            goto Cleanup;
        }

        if (SizeInformation.AceCount > sizeof(KeepAceBuf) / sizeof(KeepAceBuf[0]))
        {
            pKeepAce = (BOOLEAN *)LocalAlloc(LMEM_FIXED, SizeInformation.AceCount * sizeof(*pKeepAce));
            if (!pKeepAce)
            {
                Ret = ERROR_NOT_ENOUGH_MEMORY;
                goto Cleanup;
            }
        }
        else
            pKeepAce = KeepAceBuf;

        memset(pKeepAce, TRUE, SizeInformation.AceCount * sizeof(*pKeepAce));
    }
    else
    {
        ZeroMemory(&SizeInformation, sizeof(ACL_SIZE_INFORMATION));
        SizeInformation.AclBytesInUse = sizeof(ACL);
    }

    /* Get size required for new entries */
    for (i = 0; i < cCountOfExplicitEntries; i++)
    {
        Ret = AccpGetTrusteeSid(&pListOfExplicitEntries[i].Trustee,
                                &PolicyHandle,
                                &pSid1,
                                &needToClean);
        if (Ret != ERROR_SUCCESS)
            goto Cleanup;

        ObjectsPresent = AccpGetTrusteeObjects(&pListOfExplicitEntries[i].Trustee,
                                               NULL,
                                               NULL);

        switch (pListOfExplicitEntries[i].grfAccessMode)
        {
            case REVOKE_ACCESS:
            case SET_ACCESS:
                /* Discard all accesses for the trustee... */
                for (j = 0; j < SizeInformation.AceCount; j++)
                {
                    if (!pKeepAce[j])
                        continue;
                    if (!GetAce(OldAcl, j, (PVOID*)&pAce))
                    {
                        Ret = GetLastError();
                        goto Cleanup;
                    }

                    /* REVOKE_ACCESS removes the access-allowed and audit entries of the trustee: its deny
                       entries (and a mandatory label) stay. SET_ACCESS replaces everything. */
                    if (pListOfExplicitEntries[i].grfAccessMode == REVOKE_ACCESS &&
                        (AccpGetAceGroup(pAce) == ACEGROUP_DENIED ||
                         pAce->AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE))
                        continue;

                    pSid2 = AccpGetAceSid(pAce);
                    if (RtlEqualSid(pSid1, pSid2))
                    {
                        pKeepAce[j] = FALSE;
                        SizeInformation.AclBytesInUse -= pAce->AceSize;
                    }
                }
                if (pListOfExplicitEntries[i].grfAccessMode == REVOKE_ACCESS)
                    break;
                /* ...and replace by the current access */
            case GRANT_ACCESS:
            case DENY_ACCESS:
                /* Add to ACL */
                SizeInformation.AclBytesInUse += AccpCalcNeededAceSize(pSid1, ObjectsPresent);
                break;
            case SET_AUDIT_SUCCESS:
            case SET_AUDIT_FAILURE:
                /* FIXME */
                DPRINT1("Case not implemented!\n");
                break;
            default:
                DPRINT1("Unknown access mode 0x%x. Ignoring it\n", pListOfExplicitEntries[i].grfAccessMode);
                break;
        }

        if (needToClean)
            LocalFree((HLOCAL)pSid1);
    }

    /* Succeed, if no ACL needs to be allocated: with no entries and no old
       ACL Windows returns no ACL at all (a NULL result, not an empty ACL) */
    if (SizeInformation.AclBytesInUse == 0 ||
        (cCountOfExplicitEntries == 0 && OldAcl == NULL))
        goto Cleanup;

    /* OK, now create the new ACL */
    DPRINT("Allocating %u bytes for the new ACL\n", SizeInformation.AclBytesInUse);
    pNew = (PACL)LocalAlloc(LMEM_FIXED, SizeInformation.AclBytesInUse);
    if (!pNew)
    {
        Ret = ERROR_NOT_ENOUGH_MEMORY;
        goto Cleanup;
    }
    Revision = (OldAcl != NULL && OldAcl->AclRevision > ACL_REVISION) ? OldAcl->AclRevision : ACL_REVISION;
    if (!InitializeAcl(pNew, SizeInformation.AclBytesInUse, Revision))
    {
        Ret = GetLastError();
        goto Cleanup;
    }

    /* Fill it */
    /* New audit entries (SET_AUDIT_SUCCESS, SET_AUDIT_FAILURE): FIXME */

    /* The kept entries of the old ACL stay in their order. The new denied entries come before the
       first old denied or allowed entry, the new allowed entries before the first old allowed entry
       (an old ACL in canonical order thus gets: audit, new denied, old denied, new allowed, old
       allowed) and both go to the end if there is no such entry. */
    {
        BOOL DeniedAdded = FALSE, AllowedAdded = FALSE;

        for (j = 0; OldAcl != NULL && j < SizeInformation.AceCount; j++)
        {
            DWORD Group;

            if (!pKeepAce[j])
                continue;
            if (!GetAce(OldAcl, j, (PVOID *)&pAce))
            {
                Ret = GetLastError();
                goto Cleanup;
            }
            Group = AccpGetAceGroup(pAce);

            if (!DeniedAdded && Group != ACEGROUP_AUDIT)
            {
                DeniedAdded = TRUE;
                Ret = AccpAddNewAces(pNew, cCountOfExplicitEntries, pListOfExplicitEntries, TRUE, &PolicyHandle);
                if (Ret != ERROR_SUCCESS)
                    goto Cleanup;
            }
            if (!AllowedAdded && Group == ACEGROUP_ALLOWED)
            {
                AllowedAdded = TRUE;
                Ret = AccpAddNewAces(pNew, cCountOfExplicitEntries, pListOfExplicitEntries, FALSE, &PolicyHandle);
                if (Ret != ERROR_SUCCESS)
                    goto Cleanup;
            }

            if (!AddAce(pNew, Revision, MAXDWORD, pAce, pAce->AceSize))
            {
                Ret = GetLastError();
                goto Cleanup;
            }
        }

        if (!DeniedAdded)
        {
            Ret = AccpAddNewAces(pNew, cCountOfExplicitEntries, pListOfExplicitEntries, TRUE, &PolicyHandle);
            if (Ret != ERROR_SUCCESS)
                goto Cleanup;
        }
        if (!AllowedAdded)
        {
            Ret = AccpAddNewAces(pNew, cCountOfExplicitEntries, pListOfExplicitEntries, FALSE, &PolicyHandle);
            if (Ret != ERROR_SUCCESS)
                goto Cleanup;
        }
    }

    *NewAcl = pNew;

Cleanup:
    if (pKeepAce && pKeepAce != KeepAceBuf)
        LocalFree((HLOCAL)pKeepAce);

    if (pNew && Ret != ERROR_SUCCESS)
        LocalFree((HLOCAL)pNew);

    if (PolicyHandle)
        LsaClose(PolicyHandle);

    /* restore the last error code */
    SetLastError(LastErr);

    return Ret;
}


/**********************************************************************
 * AccGetInheritanceSource				EXPORTED
 *
 * @unimplemented
 */
DWORD WINAPI
AccGetInheritanceSource(LPWSTR pObjectName,
                        SE_OBJECT_TYPE ObjectType,
                        SECURITY_INFORMATION SecurityInfo,
                        BOOL Container,
                        GUID** pObjectClassGuids,
                        DWORD GuidCount,
                        PACL pAcl,
                        PFN_OBJECT_MGR_FUNCTS pfnArray,
                        PGENERIC_MAPPING pGenericMapping,
                        PINHERITED_FROMW pInheritArray)
{
    UNIMPLEMENTED;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/**********************************************************************
 * AccFreeIndexArray					EXPORTED
 *
 * @implemented
 */
DWORD WINAPI
AccFreeIndexArray(PINHERITED_FROMW pInheritArray,
                  USHORT AceCnt,
                  PFN_OBJECT_MGR_FUNCTS pfnArray  OPTIONAL)
{
    PINHERITED_FROMW pLast;

    UNREFERENCED_PARAMETER(pfnArray);

    pLast = pInheritArray + AceCnt;
    while (pInheritArray != pLast)
    {
        if (pInheritArray->AncestorName != NULL)
        {
            LocalFree((HLOCAL)pInheritArray->AncestorName);
            pInheritArray->AncestorName = NULL;
        }

        pInheritArray++;
    }

    return ERROR_SUCCESS;
}


/**********************************************************************
 * AccRewriteGetExplicitEntriesFromAcl			EXPORTED
 *
 * @implemented
 */
DWORD WINAPI
AccRewriteGetExplicitEntriesFromAcl(PACL pacl,
                                    PULONG pcCountOfExplicitEntries,
                                    PEXPLICIT_ACCESS_W* pListOfExplicitEntries)
{
    PACE_HEADER AceHeader;
    PSID Sid, SidTarget;
    ULONG ObjectAceCount = 0;
    POBJECTS_AND_SID ObjSid;
    SIZE_T Size;
    PEXPLICIT_ACCESS_W peaw;
    DWORD LastErr, SidLen;
    DWORD AceIndex = 0;
    DWORD ErrorCode = ERROR_SUCCESS;

    /* save the last error code */
    LastErr = GetLastError();

    if (pacl != NULL)
    {
        if (pacl->AceCount != 0)
        {
            Size = (SIZE_T)pacl->AceCount * sizeof(EXPLICIT_ACCESS_W);

            /* calculate the space needed */
            while (GetAce(pacl,
                          AceIndex,
                          (LPVOID*)&AceHeader))
            {
                Sid = AccpGetAceSid(AceHeader);
                Size += GetLengthSid(Sid);

                if (AccpIsObjectAce(AceHeader))
                    ObjectAceCount++;

                AceIndex++;
            }

            Size += ObjectAceCount * sizeof(OBJECTS_AND_SID);

            ASSERT(pacl->AceCount == AceIndex);

            /* allocate the array */
            peaw = (PEXPLICIT_ACCESS_W)LocalAlloc(LMEM_FIXED,
                                                  Size);
            if (peaw != NULL)
            {
                AceIndex = 0;
                ObjSid = (POBJECTS_AND_SID)(peaw + pacl->AceCount);
                SidTarget = (PSID)(ObjSid + ObjectAceCount);

                /* initialize the array */
                while (GetAce(pacl,
                              AceIndex,
                              (LPVOID*)&AceHeader))
                {
                    Sid = AccpGetAceSid(AceHeader);
                    SidLen = GetLengthSid(Sid);

                    peaw[AceIndex].grfAccessPermissions = AccpGetAceAccessMask(AceHeader);
                    peaw[AceIndex].grfAccessMode = AccpGetAceAccessMode(AceHeader);
                    peaw[AceIndex].grfInheritance = AceHeader->AceFlags & VALID_INHERIT_FLAGS;

                    if (CopySid(SidLen,
                                SidTarget,
                                Sid))
                    {
                        if (AccpIsObjectAce(AceHeader))
                        {
                            BuildTrusteeWithObjectsAndSid(&peaw[AceIndex].Trustee,
                                                          ObjSid++,
                                                          AccpGetObjectAceObjectType(AceHeader),
                                                          AccpGetObjectAceInheritedObjectType(AceHeader),
                                                          SidTarget);
                        }
                        else
                        {
                            BuildTrusteeWithSid(&peaw[AceIndex].Trustee,
                                                SidTarget);
                        }

                        SidTarget = (PSID)((ULONG_PTR)SidTarget + SidLen);
                    }
                    else
                    {
                        /* copying the SID failed, treat it as an fatal error... */
                        ErrorCode = GetLastError();

                        /* free allocated resources */
                        LocalFree(peaw);
                        peaw = NULL;
                        AceIndex = 0;
                        break;
                    }

                    AceIndex++;
                }

                *pcCountOfExplicitEntries = AceIndex;
                *pListOfExplicitEntries = peaw;
            }
            else
                ErrorCode = ERROR_NOT_ENOUGH_MEMORY;
        }
        else
        {
            goto EmptyACL;
        }
    }
    else
    {
EmptyACL:
        *pcCountOfExplicitEntries = 0;
        *pListOfExplicitEntries = NULL;
    }

    /* restore the last error code */
    SetLastError(LastErr);

    return ErrorCode;
}


/**********************************************************************
 * AccTreeResetNamedSecurityInfo			EXPORTED
 *
 * @unimplemented
 */
DWORD WINAPI
AccTreeResetNamedSecurityInfo(LPWSTR pObjectName,
                              SE_OBJECT_TYPE ObjectType,
                              SECURITY_INFORMATION SecurityInfo,
                              PSID pOwner,
                              PSID pGroup,
                              PACL pDacl,
                              PACL pSacl,
                              BOOL KeepExplicit,
                              FN_PROGRESSW fnProgress,
                              PROG_INVOKE_SETTING ProgressInvokeSetting,
                              PVOID Args)
{
    UNIMPLEMENTED;
    return ERROR_CALL_NOT_IMPLEMENTED;
}


/*
 * The walk of TreeSetNamedSecurityInfoW (advapi32) below an object whose own security it has set already.
 * Measured on Windows 10 19045 with a file tree and a key tree:
 *  - with DACL_SECURITY_INFORMATION every descendant gets the inheritable ACEs of its parent as inherited ACEs
 *    (the ones it inherited before are replaced), after its explicit ACEs, which are kept for TREE_SEC_INFO_SET,
 *    TREE_SEC_INFO_RESET_KEEP_EXPLICIT and the values outside 1..3, and dropped for TREE_SEC_INFO_RESET; a
 *    protected descendant is no longer protected;
 *  - with OWNER_SECURITY_INFORMATION every descendant gets the owner (its DACL and protection stay);
 *  - the progress function (ProgressInvokeEveryObject) is called for every descendant after its subtree, with
 *    Status 0 and SecuritySet TRUE; a descendant that is not the first one of its parent gets an earlier call with
 *    SecuritySet FALSE before it is handled; the name is the root's as given plus the relative path; the setting
 *    passed is the caller's, and so is Args. ProgressInvokeNever and ProgressInvokeOnError without an error: no call;
 *  - what the progress function writes to its setting: ProgressCancelOperation ends the walk at once (no further
 *    call, the objects not yet handled keep their security, the result is 5); ProgressInvokeNever stops all further
 *    calls (the root's too) and the walk goes on; ProgressRetryOperation, written at the call that follows an
 *    object, does that object again, with its subtree and the calls for it. The next call gets the caller's
 *    setting again (except after Never).
 * Not measured, and chosen to change no more than the caller could change itself: a descendant that cannot be
 * opened or changed is reported (Status, SecuritySet FALSE; also with ProgressInvokeOnError) and its subtree is
 * skipped; the walk goes on with its siblings. As the walk of SetNamedSecurityInfo (AccpPropagateToFiles,
 * AccpPropagateToSubkeys), it opens every child relative to its parent's handle, never follows a reparse point
 * or a key link (it changes the link object itself and does not walk below it), and leaves a file with more than
 * one name alone (another name can lie outside the tree). A value other than the three above that the progress
 * function writes to its setting is not used, nor is a retry written at a call before an object (not measured). Deeper than ACCP_TREE_MAX_DEPTH levels nothing is walked.
 */
#define ACCP_TREE_MAX_DEPTH 256
#define ACCP_TREE_MAX_PATH  32767

typedef struct _ACCP_TREE
{
    SECURITY_INFORMATION Info;      /* OWNER_ and/or DACL_SECURITY_INFORMATION: what changes below the root */
    PSID Owner;
    BOOLEAN KeepExplicit;
    FN_PROGRESSW Progress;
    PROG_INVOKE_SETTING Invoke;
    PVOID Args;
    BOOLEAN Cancelled;              /* the progress function wrote ProgressCancelOperation */
    PWSTR Path;                     /* the name of the current object (ACCP_TREE_MAX_PATH characters) */
    SIZE_T Length;                  /* its length in characters */
    HANDLE ListEvent;               /* for the listing of a directory handle that is not synchronous */
} ACCP_TREE, *PACCP_TREE;

/* TRUE when the progress function asks for the object it has just been told about to be done again */
static BOOLEAN
AccpTreeProgress(IN PACCP_TREE Tree,
                 IN DWORD Status,
                 IN BOOL SecuritySet)
{
    PROG_INVOKE_SETTING Setting;

    if (Tree->Progress == NULL)
        return FALSE;
    if (Tree->Invoke != ProgressInvokeEveryObject &&
        !(Tree->Invoke == ProgressInvokeOnError && Status != ERROR_SUCCESS))
        return FALSE;
    Setting = Tree->Invoke;
    Tree->Progress(Tree->Path, Status, &Setting, Tree->Args, SecuritySet);
    if (Setting == ProgressCancelOperation)
        Tree->Cancelled = TRUE;
    else if (Setting == ProgressInvokeNever)
        Tree->Invoke = ProgressInvokeNever;
    else if (Setting == ProgressRetryOperation)
        return SecuritySet ? TRUE : FALSE;
    return FALSE;
}

/* Appends \Name (Length bytes) to the path; FALSE if it does not fit */
static BOOLEAN
AccpTreePush(IN PACCP_TREE Tree,
             IN PCWSTR Name,
             IN SIZE_T Length)
{
    SIZE_T Chars = Length / sizeof(WCHAR);

    if (Tree->Length + 1 + Chars + 1 > ACCP_TREE_MAX_PATH)
        return FALSE;
    Tree->Path[Tree->Length] = L'\\';
    RtlCopyMemory(&Tree->Path[Tree->Length + 1], Name, Chars * sizeof(WCHAR));
    Tree->Length += 1 + Chars;
    Tree->Path[Tree->Length] = UNICODE_NULL;
    return TRUE;
}

static VOID
AccpTreePop(IN PACCP_TREE Tree,
            IN SIZE_T Length)
{
    Tree->Length = Length;
    Tree->Path[Length] = UNICODE_NULL;
}

/* The absolute descriptor with only an owner, or with a DACL that is auto-inherited and not protected */
static BOOL
AccpTreeOwnerSd(OUT PSECURITY_DESCRIPTOR Sd,
                IN PSID Owner)
{
    return InitializeSecurityDescriptor(Sd, SECURITY_DESCRIPTOR_REVISION) &&
           SetSecurityDescriptorOwner(Sd, Owner, FALSE);
}

static BOOL
AccpTreeDaclSd(OUT PSECURITY_DESCRIPTOR Sd,
               IN PACL Dacl)
{
    return InitializeSecurityDescriptor(Sd, SECURITY_DESCRIPTOR_REVISION) &&
           SetSecurityDescriptorDacl(Sd, TRUE, Dacl, FALSE) &&
           SetSecurityDescriptorControl(Sd,
                                        SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED,
                                        SE_DACL_AUTO_INHERIT_REQ | SE_DACL_AUTO_INHERITED);
}

/* The DACL a descendant gets: its explicit ACEs (none when they are not kept), then what ParentSd passes on.
   NewSd is freed with RtlDeleteSecurityObject. */
static NTSTATUS
AccpTreeChildDacl(IN PACCP_TREE Tree,
                  IN PSECURITY_DESCRIPTOR ParentSd,
                  IN PSECURITY_DESCRIPTOR OldSd,
                  IN PGENERIC_MAPPING Mapping,
                  IN BOOLEAN IsContainer,
                  OUT PSECURITY_DESCRIPTOR *NewSd)
{
    PSID Owner = NULL, Group = NULL;
    PACL OldDacl = NULL;
    BOOL Present = FALSE, Defaulted;
    ACL Empty;

    GetSecurityDescriptorOwner(OldSd, &Owner, &Defaulted);
    GetSecurityDescriptorGroup(OldSd, &Group, &Defaulted);
    if (!GetSecurityDescriptorDacl(OldSd, &Present, &OldDacl, &Defaulted) || !Present || OldDacl == NULL ||
        !Tree->KeepExplicit)
    {
        if (!InitializeAcl(&Empty, sizeof(Empty), ACL_REVISION))
            return STATUS_UNSUCCESSFUL;
        OldDacl = &Empty;
    }
    return AccpMergeInheritedDaclEx(ParentSd, Owner, Group, OldDacl, FALSE, TRUE, Mapping, IsContainer, NewSd);
}

static VOID
AccpTreeWalkFiles(IN PACCP_TREE Tree,
                  IN HANDLE Directory,
                  IN BOOLEAN Synchronous,
                  IN ULONG Depth);

/* One entry of a directory: the changes, then its subtree. *Set: its security was changed (or nothing was to change). */
static DWORD
AccpTreeFile(IN PACCP_TREE Tree,
             IN HANDLE Directory,
             IN PCWSTR Name,
             IN ULONG NameLength,
             IN ULONG Depth,
             IN BOOLEAN Announce,
             OUT PBOOL Set)
{
    PSECURITY_DESCRIPTOR ParentSd = NULL, OldSd = NULL, NewSd = NULL;
    SECURITY_DESCRIPTOR Absolute;
    FILE_STANDARD_INFORMATION Standard;
    FILE_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK Iosb;
    HANDLE Child = NULL, List = NULL;
    BOOLEAN ListSynchronous = TRUE;
    PACL NewDacl = NULL;
    BOOL Present, Defaulted;
    ACCESS_MASK Access = READ_CONTROL | FILE_READ_ATTRIBUTES;
    NTSTATUS Status;
    DWORD Ret = ERROR_SUCCESS;

    *Set = FALSE;
    if (Tree->Info & DACL_SECURITY_INFORMATION)
        Access |= WRITE_DAC;
    if (Tree->Info & OWNER_SECURITY_INFORMATION)
        Access |= WRITE_OWNER;
    Status = AccpOpenRelative(Directory, Name, NameLength, Access, 0, &Child, NULL);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    /* The call before a change comes when the object could be opened for it (measured: an object that cannot be
       gets one call, with the error); an object that is not the first of its directory has one */
    if (Announce)
    {
        AccpTreeProgress(Tree, ERROR_SUCCESS, FALSE);
        if (Tree->Cancelled)
            goto Done;
    }

    /* what was opened, not what the listing said; a file with another name is left alone */
    if (!NT_SUCCESS(NtQueryInformationFile(Child, &Iosb, &Standard, sizeof(Standard), FileStandardInformation)) ||
        !NT_SUCCESS(NtQueryInformationFile(Child, &Iosb, &Basic, sizeof(Basic), FileBasicInformation)) ||
        (!Standard.Directory && Standard.NumberOfLinks > 1))
    {
        goto Done;
    }

    if (Tree->Info & OWNER_SECURITY_INFORMATION)
    {
        if (!AccpTreeOwnerSd(&Absolute, Tree->Owner))
        {
            Ret = GetLastError();
            goto Done;
        }
        Status = NtSetSecurityObject(Child, OWNER_SECURITY_INFORMATION, &Absolute);
        if (!NT_SUCCESS(Status))
        {
            Ret = RtlNtStatusToDosError(Status);
            goto Done;
        }
    }

    if (Tree->Info & DACL_SECURITY_INFORMATION)
    {
        /* the parent's descriptor as it is stored now, and the child's after its owner changed */
        Status = STATUS_ACCESS_DENIED;
        if ((ParentSd = AccpQueryFileSd(Directory)) == NULL || (OldSd = AccpQueryFileSd(Child)) == NULL ||
            !NT_SUCCESS(Status = AccpTreeChildDacl(Tree, ParentSd, OldSd, &AccpFileMapping, Standard.Directory, &NewSd)) ||
            !GetSecurityDescriptorDacl(NewSd, &Present, &NewDacl, &Defaulted) || !Present || NewDacl == NULL ||
            !AccpTreeDaclSd(&Absolute, NewDacl) ||
            !NT_SUCCESS(Status = NtSetSecurityObject(Child, DACL_SECURITY_INFORMATION, &Absolute)))
        {
            Ret = RtlNtStatusToDosError(NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status);
            goto Done;
        }
    }
    *Set = TRUE;

    /* a directory (never a reparse point): walk it with the descriptor it has now */
    if (Standard.Directory && !(Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && Depth < ACCP_TREE_MAX_DEPTH &&
        NT_SUCCESS(AccpOpenRelative(Child, NULL, 0, READ_CONTROL | FILE_LIST_DIRECTORY, FILE_DIRECTORY_FILE, &List,
                                    &ListSynchronous)))
    {
        AccpTreeWalkFiles(Tree, List, ListSynchronous, Depth + 1);
        NtClose(List);
    }

Done:
    if (NewSd != NULL)
        RtlDeleteSecurityObject(&NewSd);
    if (OldSd != NULL)
        LocalFree(OldSd);
    if (ParentSd != NULL)
        LocalFree(ParentSd);
    NtClose(Child);
    return Ret;
}

static VOID
AccpTreeWalkFiles(IN PACCP_TREE Tree,
                  IN HANDLE Directory,
                  IN BOOLEAN Synchronous,
                  IN ULONG Depth)
{
    PFILE_DIRECTORY_INFORMATION Entry;
    IO_STATUS_BLOCK Iosb;
    PUCHAR Buffer;
    ULONG Offset, Index = 0;
    BOOLEAN Restart = TRUE;
    SIZE_T Saved = Tree->Length;
    NTSTATUS Status;
    DWORD Ret;
    BOOL Set;
    BOOLEAN Retry, Announce;

    Buffer =(PUCHAR)LocalAlloc(LMEM_FIXED, ACCP_FILE_DIR_BUFFER);
    if (Buffer == NULL)
        return;
    if (!Synchronous && Tree->ListEvent == NULL)
        Tree->ListEvent = CreateEventW(NULL, FALSE, FALSE, NULL);

    for (;;)
    {
        if (!Synchronous && Tree->ListEvent == NULL)
            break;
        Status = NtQueryDirectoryFile(Directory, Synchronous ? NULL : Tree->ListEvent, NULL, NULL, &Iosb, Buffer,
                                      ACCP_FILE_DIR_BUFFER, FileDirectoryInformation, FALSE, NULL, Restart);
        if (Status == STATUS_PENDING)
        {
            WaitForSingleObject(Tree->ListEvent, INFINITE);
            Status = Iosb.Status;
        }
        Restart = FALSE;
        if (!NT_SUCCESS(Status))
            break;

        for (Offset = 0;;)
        {
            Entry = (PFILE_DIRECTORY_INFORMATION)(Buffer + Offset);
            if (!((Entry->FileNameLength == sizeof(WCHAR) && Entry->FileName[0] == L'.') ||
                  (Entry->FileNameLength == 2 * sizeof(WCHAR) && Entry->FileName[0] == L'.' && Entry->FileName[1] == L'.')) &&
                AccpTreePush(Tree, Entry->FileName, Entry->FileNameLength))
            {
                Announce = (Index++ != 0);
                do
                {
                    Ret = AccpTreeFile(Tree, Directory, Entry->FileName, Entry->FileNameLength, Depth, Announce, &Set);
                    Retry = Tree->Cancelled ? FALSE : AccpTreeProgress(Tree, Ret, Set);
                } while (Retry);
                AccpTreePop(Tree, Saved);
                if (Tree->Cancelled)
                    goto Quit;
            }
            if (Entry->NextEntryOffset == 0)
                break;
            Offset += Entry->NextEntryOffset;
        }
    }
Quit:
    LocalFree(Buffer);
}

/* One subkey: the changes, then its subtree (see AccpTreeFile) */
static VOID
AccpTreeWalkKeys(IN PACCP_TREE Tree,
                 IN HKEY Key,
                 IN ULONG Depth);

static DWORD
AccpTreeKey(IN PACCP_TREE Tree,
            IN HKEY Parent,
            IN PCWSTR Name,
            IN ULONG Depth,
            IN BOOLEAN Announce,
            OUT PBOOL Set)
{
    PSECURITY_DESCRIPTOR ParentSd = NULL, OldSd = NULL, NewSd = NULL;
    SECURITY_DESCRIPTOR Absolute;
    REGSAM Access = READ_CONTROL;
    HKEY Child = NULL, List = NULL;
    PACL NewDacl = NULL;
    BOOL Present, Defaulted;
    NTSTATUS Status;
    DWORD Ret;

    *Set = FALSE;
    if (Tree->Info & DACL_SECURITY_INFORMATION)
        Access |= WRITE_DAC;
    if (Tree->Info & OWNER_SECURITY_INFORMATION)
        Access |= WRITE_OWNER;
    Ret = RegOpenKeyExW(Parent, Name, REG_OPTION_OPEN_LINK, Access, &Child);
    if (Ret != ERROR_SUCCESS)
        return Ret;

    /* as for a file: the call before the change comes once the key is open */
    if (Announce)
    {
        AccpTreeProgress(Tree, ERROR_SUCCESS, FALSE);
        if (Tree->Cancelled)
            goto Done;
    }

    if (Tree->Info & OWNER_SECURITY_INFORMATION)
    {
        if (!AccpTreeOwnerSd(&Absolute, Tree->Owner))
        {
            Ret = GetLastError();
            goto Done;
        }
        Ret = RegSetKeySecurity(Child, OWNER_SECURITY_INFORMATION, &Absolute);
        if (Ret != ERROR_SUCCESS)
            goto Done;
    }

    if (Tree->Info & DACL_SECURITY_INFORMATION)
    {
        Status = STATUS_ACCESS_DENIED;
        if ((ParentSd = AccpQueryKeySd(Parent, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                               DACL_SECURITY_INFORMATION)) == NULL ||
            (OldSd = AccpQueryKeySd(Child, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                           DACL_SECURITY_INFORMATION)) == NULL ||
            !NT_SUCCESS(Status = AccpTreeChildDacl(Tree, ParentSd, OldSd, &AccpKeyMapping, TRUE, &NewSd)) ||
            !GetSecurityDescriptorDacl(NewSd, &Present, &NewDacl, &Defaulted) || !Present || NewDacl == NULL ||
            !AccpTreeDaclSd(&Absolute, NewDacl))
        {
            Ret = RtlNtStatusToDosError(NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status);
            goto Done;
        }
        Ret = RegSetKeySecurity(Child, DACL_SECURITY_INFORMATION, &Absolute);
        if (Ret != ERROR_SUCCESS)
            goto Done;
    }
    *Set = TRUE;

    /* its subkeys (a link key has none: it is not followed) */
    if (Depth < ACCP_TREE_MAX_DEPTH &&
        RegOpenKeyExW(Child, L"", REG_OPTION_OPEN_LINK, READ_CONTROL | KEY_ENUMERATE_SUB_KEYS, &List) == ERROR_SUCCESS)
    {
        AccpTreeWalkKeys(Tree, List, Depth + 1);
        RegCloseKey(List);
    }

Done:
    if (NewSd != NULL)
        RtlDeleteSecurityObject(&NewSd);
    if (OldSd != NULL)
        LocalFree(OldSd);
    if (ParentSd != NULL)
        LocalFree(ParentSd);
    RegCloseKey(Child);
    return Ret;
}

static VOID
AccpTreeWalkKeys(IN PACCP_TREE Tree,
                 IN HKEY Key,
                 IN ULONG Depth)
{
    SIZE_T Saved = Tree->Length;
    PWSTR Name;
    DWORD Index, Length, Ret;
    BOOL Set;
    BOOLEAN Retry;

    Name = (PWSTR)LocalAlloc(LMEM_FIXED, 256 * sizeof(WCHAR));
    if (Name == NULL)
        return;
    for (Index = 0;; Index++)
    {
        Length = 256;
        if (RegEnumKeyExW(Key, Index, Name, &Length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (!AccpTreePush(Tree, Name, Length * sizeof(WCHAR)))
            continue;
        do
        {
            Ret = AccpTreeKey(Tree, Key, Name, Depth, Index != 0, &Set);
            Retry = Tree->Cancelled ? FALSE : AccpTreeProgress(Tree, Ret, Set);
        } while (Retry);
        AccpTreePop(Tree, Saved);
        if (Tree->Cancelled)
            break;
    }
    LocalFree(Name);
}

/**********************************************************************
 * NitroAccTreeSetNamedSecurityInfo			EXPORTED
 *
 * advapi32's TreeSetNamedSecurityInfoW, after it set the security of pObjectName itself: the walk below it.
 * SecurityInfo: OWNER_SECURITY_INFORMATION and/or DACL_SECURITY_INFORMATION. The root's progress call is the
 * caller's. *ProgressInvokeSetting is the caller's setting and comes back as what the walk left of it
 * (ProgressInvokeNever once the progress function wrote it, ProgressCancelOperation when it cancelled).
 * Returns ERROR_SUCCESS (what happens to a descendant goes to the progress function), or 5 for a cancelled
 * walk (measured).
 */
DWORD WINAPI
NitroAccTreeSetNamedSecurityInfo(LPWSTR pObjectName,
                                 SE_OBJECT_TYPE ObjectType,
                                 SECURITY_INFORMATION SecurityInfo,
                                 PSID pOwner,
                                 BOOL KeepExplicit,
                                 FN_PROGRESSW fnProgress,
                                 PROG_INVOKE_SETTING *ProgressInvokeSetting,
                                 PVOID Args)
{
    FILE_BASIC_INFORMATION Basic;
    IO_STATUS_BLOCK Iosb;
    ACCP_TREE Tree;
    HANDLE Handle = NULL, Handle2 = NULL, List = NULL;
    HKEY KeyList = NULL;
    BOOLEAN Synchronous = TRUE;
    DWORD LastErr = GetLastError();

    if (pObjectName == NULL || (ObjectType != SE_FILE_OBJECT && ObjectType != SE_REGISTRY_KEY) ||
        ((SecurityInfo & OWNER_SECURITY_INFORMATION) && pOwner == NULL))
        return ERROR_INVALID_PARAMETER;

    RtlZeroMemory(&Tree, sizeof(Tree));
    Tree.Info = SecurityInfo & (OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION);
    Tree.Owner = pOwner;
    Tree.KeepExplicit = KeepExplicit ? TRUE : FALSE;
    Tree.Progress = fnProgress;
    Tree.Invoke = *ProgressInvokeSetting;
    Tree.Args = Args;
    Tree.Length = wcslen(pObjectName);
    if (Tree.Length >= ACCP_TREE_MAX_PATH)
        return ERROR_SUCCESS;
    Tree.Path = (PWSTR)LocalAlloc(LMEM_FIXED, ACCP_TREE_MAX_PATH * sizeof(WCHAR));
    if (Tree.Path == NULL)
        return ERROR_SUCCESS;
    RtlCopyMemory(Tree.Path, pObjectName, (Tree.Length + 1) * sizeof(WCHAR));

    if (AccpOpenNamedObject(pObjectName, ObjectType, DACL_SECURITY_INFORMATION, &Handle, &Handle2, FALSE) == ERROR_SUCCESS)
    {
        if (ObjectType == SE_FILE_OBJECT)
        {
            /* a directory that is not a reparse point (the root itself is not followed either) */
            if (NT_SUCCESS(AccpOpenRelative(Handle, NULL, 0, READ_CONTROL | FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, 0,
                                            &List, &Synchronous)))
            {
                if (NT_SUCCESS(NtQueryInformationFile(List, &Iosb, &Basic, sizeof(Basic), FileBasicInformation)) &&
                    (Basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                {
                    AccpTreeWalkFiles(&Tree, List, Synchronous, 1);
                }
                NtClose(List);
            }
        }
        else if (RegOpenKeyExW((HKEY)Handle, L"", REG_OPTION_OPEN_LINK, READ_CONTROL | KEY_ENUMERATE_SUB_KEYS,
                               &KeyList) == ERROR_SUCCESS)
        {
            AccpTreeWalkKeys(&Tree, KeyList, 1);
            RegCloseKey(KeyList);
        }
        AccpCloseObjectHandle(ObjectType, Handle, Handle2);
    }

    if (Tree.ListEvent != NULL)
        CloseHandle(Tree.ListEvent);
    LocalFree(Tree.Path);
    SetLastError(LastErr);
    *ProgressInvokeSetting = Tree.Cancelled ? ProgressCancelOperation : Tree.Invoke;
    return Tree.Cancelled ? ERROR_ACCESS_DENIED : ERROR_SUCCESS;
}


BOOL WINAPI
DllMain(IN HINSTANCE hinstDLL,
        IN DWORD dwReason,
        IN LPVOID lpvReserved)
{
    switch (dwReason)
    {
        case DLL_PROCESS_ATTACH:
            hDllInstance = hinstDLL;
            DisableThreadLibraryCalls(hinstDLL);
            break;

        case DLL_PROCESS_DETACH:
            break;
    }
    return TRUE;
}

