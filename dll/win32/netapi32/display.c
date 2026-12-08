/*
 * PROJECT:     NetAPI DLL
 * LICENSE:     GPL-2.0 (https://spdx.org/licenses/GPL-2.0)
 * PURPOSE:     SAM service interface code
 * COPYRIGHT:   Copyright 2017 Eric Kohl (eric.kohl@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include "netapi32.h"

WINE_DEFAULT_DEBUG_CHANNEL(netapi32);

/* FUNCTIONS *****************************************************************/

/* Size of a counted string with its terminating zero */
static
ULONG
StringBytes(
    _In_ const UNICODE_STRING *String)
{
    return String->Length + sizeof(WCHAR);
}


/* Copies a counted string behind the structures, as a zero terminated string, and moves the cursor */
static
LPWSTR
PlaceString(
    _In_ const UNICODE_STRING *String,
    _Inout_ PBYTE *Cursor)
{
    LPWSTR Result = (LPWSTR)*Cursor;

    if (String->Length != 0 && String->Buffer != NULL)
        RtlCopyMemory(Result, String->Buffer, String->Length);

    Result[String->Length / sizeof(WCHAR)] = UNICODE_NULL;
    *Cursor += StringBytes(String);

    return Result;
}


/* Builds the NET_DISPLAY_* array of a level, with its strings, in one buffer for NetApiBufferFree */
static
NET_API_STATUS
ConvertDisplayEntries(
    _In_ DWORD Level,
    _In_ DWORD Count,
    _In_ PVOID SamBuffer,
    _Out_ PVOID *NetBuffer)
{
    PDOMAIN_DISPLAY_USER Users = SamBuffer;
    PDOMAIN_DISPLAY_MACHINE Machines = SamBuffer;
    PDOMAIN_DISPLAY_GROUP Groups = SamBuffer;
    PBYTE Result, Cursor;
    ULONG Size = 0, i;
    NET_API_STATUS ApiStatus;

    *NetBuffer = NULL;

    if (Count == 0 || SamBuffer == NULL)
        return NERR_Success;

    for (i = 0; i < Count; i++)
    {
        switch (Level)
        {
            case 1:
                Size += sizeof(NET_DISPLAY_USER) + StringBytes(&Users[i].LogonName) +
                        StringBytes(&Users[i].AdminComment) + StringBytes(&Users[i].FullName);
                break;

            case 2:
                Size += sizeof(NET_DISPLAY_MACHINE) + StringBytes(&Machines[i].Machine) +
                        StringBytes(&Machines[i].Comment);
                break;

            default:
                Size += sizeof(NET_DISPLAY_GROUP) + StringBytes(&Groups[i].Group) +
                        StringBytes(&Groups[i].Comment);
                break;
        }
    }

    ApiStatus = NetApiBufferAllocate(Size, (PVOID *)&Result);
    if (ApiStatus != NERR_Success)
        return ApiStatus;

    switch (Level)
    {
        case 1:
            Cursor = Result + Count * sizeof(NET_DISPLAY_USER);
            for (i = 0; i < Count; i++)
            {
                PNET_DISPLAY_USER Entry = &((PNET_DISPLAY_USER)Result)[i];

                Entry->usri1_name = PlaceString(&Users[i].LogonName, &Cursor);
                Entry->usri1_comment = PlaceString(&Users[i].AdminComment, &Cursor);
                Entry->usri1_flags = GetAccountFlags(Users[i].AccountControl, NULL);
                Entry->usri1_full_name = PlaceString(&Users[i].FullName, &Cursor);
                Entry->usri1_user_id = Users[i].Rid;
                Entry->usri1_next_index = Users[i].Index + 1;
            }
            break;

        case 2:
            Cursor = Result + Count * sizeof(NET_DISPLAY_MACHINE);
            for (i = 0; i < Count; i++)
            {
                PNET_DISPLAY_MACHINE Entry = &((PNET_DISPLAY_MACHINE)Result)[i];

                Entry->usri2_name = PlaceString(&Machines[i].Machine, &Cursor);
                Entry->usri2_comment = PlaceString(&Machines[i].Comment, &Cursor);
                Entry->usri2_flags = GetAccountFlags(Machines[i].AccountControl, NULL);
                Entry->usri2_user_id = Machines[i].Rid;
                Entry->usri2_next_index = Machines[i].Index + 1;
            }
            break;

        default:
            Cursor = Result + Count * sizeof(NET_DISPLAY_GROUP);
            for (i = 0; i < Count; i++)
            {
                PNET_DISPLAY_GROUP Entry = &((PNET_DISPLAY_GROUP)Result)[i];

                Entry->grpi3_name = PlaceString(&Groups[i].Group, &Cursor);
                Entry->grpi3_comment = PlaceString(&Groups[i].Comment, &Cursor);
                Entry->grpi3_group_id = Groups[i].Rid;
                Entry->grpi3_attributes = Groups[i].Attributes;
                Entry->grpi3_next_index = Groups[i].Index + 1;
            }
            break;
    }

    *NetBuffer = Result;
    return NERR_Success;
}


/* Frees what SamQueryDisplayInformation returned */
static
VOID
FreeDisplayEntries(
    _In_ DWORD Level,
    _In_ DWORD Count,
    _In_opt_ PVOID SamBuffer)
{
    PDOMAIN_DISPLAY_USER Users = SamBuffer;
    PDOMAIN_DISPLAY_MACHINE Machines = SamBuffer;
    PDOMAIN_DISPLAY_GROUP Groups = SamBuffer;
    DWORD i;

    if (SamBuffer == NULL)
        return;

    for (i = 0; i < Count; i++)
    {
        switch (Level)
        {
            case 1:
                SamFreeMemory(Users[i].LogonName.Buffer);
                SamFreeMemory(Users[i].AdminComment.Buffer);
                SamFreeMemory(Users[i].FullName.Buffer);
                break;

            case 2:
                SamFreeMemory(Machines[i].Machine.Buffer);
                SamFreeMemory(Machines[i].Comment.Buffer);
                break;

            default:
                SamFreeMemory(Groups[i].Group.Buffer);
                SamFreeMemory(Groups[i].Comment.Buffer);
                break;
        }
    }

    SamFreeMemory(SamBuffer);
}

/* PUBLIC FUNCTIONS **********************************************************/

NET_API_STATUS
WINAPI
NetQueryDisplayInformation(
    _In_ LPCWSTR ServerName,
    _In_ DWORD Level,
    _In_ DWORD Index,
    _In_ DWORD EntriesRequested,
    _In_ DWORD PreferredMaximumLength,
    _Out_ LPDWORD ReturnedEntryCount,
    _Out_ PVOID *SortedBuffer)
{
    UNICODE_STRING ServerNameString;
    SAM_HANDLE ServerHandle = NULL;
    SAM_HANDLE DomainHandle = NULL;
    DOMAIN_DISPLAY_INFORMATION DisplayInformation;
    DWORD LocalTotalBytesAvailable;
    DWORD LocalTotalBytesReturned;
    DWORD LocalReturnedEntryCount;
    PVOID LocalSortedBuffer = NULL;
    PVOID LocalNetBuffer = NULL;
    NET_API_STATUS ApiStatus = NERR_Success;
    NET_API_STATUS ConvertStatus;
    NTSTATUS Status;

    TRACE("NetQueryDisplayInformation(%s, %ld, %ld, %ld, %ld, %p, %p)\n",
          debugstr_w(ServerName), Level, Index, EntriesRequested,
          PreferredMaximumLength, ReturnedEntryCount, SortedBuffer);

    *ReturnedEntryCount = 0;
    *SortedBuffer = NULL;

    switch (Level)
    {
        case 1:
            DisplayInformation = DomainDisplayUser;
            break;

        case 2:
            DisplayInformation = DomainDisplayMachine;
            break;

        case 3:
            DisplayInformation = DomainDisplayGroup;
            break;

        default:
            return ERROR_INVALID_LEVEL;
    }

    if (ServerName != NULL)
        RtlInitUnicodeString(&ServerNameString, ServerName);

    /* Connect to the SAM Server */
    Status = SamConnect((ServerName != NULL) ? &ServerNameString : NULL,
                        &ServerHandle,
                        SAM_SERVER_CONNECT | SAM_SERVER_LOOKUP_DOMAIN,
                        NULL);
    if (!NT_SUCCESS(Status))
    {
        ERR("SamConnect failed (Status %08lx)\n", Status);
        ApiStatus = NetpNtStatusToApiStatus(Status);
        goto done;
    }

    /* Open the Account Domain */
    Status = OpenAccountDomain(ServerHandle,
                               (ServerName != NULL) ? &ServerNameString : NULL,
                               DOMAIN_LIST_ACCOUNTS,
                               &DomainHandle);
    if (!NT_SUCCESS(Status))
    {
        ERR("OpenAccountDomain failed (Status %08lx)\n", Status);
        ApiStatus = NetpNtStatusToApiStatus(Status);
        goto done;
    }

    /* Query the information */
    Status = SamQueryDisplayInformation(DomainHandle,
                                        DisplayInformation,
                                        Index,
                                        EntriesRequested,
                                        PreferredMaximumLength,
                                        &LocalTotalBytesAvailable,
                                        &LocalTotalBytesReturned,
                                        &LocalReturnedEntryCount,
                                        &LocalSortedBuffer);
    if (!NT_SUCCESS(Status))
    {
        ERR("SamQueryDisplayInformation failed (Status %08lx)\n", Status);
        ApiStatus = NetpNtStatusToApiStatus(Status);
        goto done;
    }

    /* More entries are available than were returned */
    if (Status == STATUS_MORE_ENTRIES)
        ApiStatus = ERROR_MORE_DATA;

    ConvertStatus = ConvertDisplayEntries(Level,
                                          LocalReturnedEntryCount,
                                          LocalSortedBuffer,
                                          &LocalNetBuffer);
    FreeDisplayEntries(Level, LocalReturnedEntryCount, LocalSortedBuffer);
    if (ConvertStatus != NERR_Success)
    {
        ApiStatus = ConvertStatus;
        goto done;
    }

    *ReturnedEntryCount = LocalReturnedEntryCount;
    *SortedBuffer = LocalNetBuffer;

done:
    if (DomainHandle != NULL)
        SamCloseHandle(DomainHandle);

    if (ServerHandle != NULL)
        SamCloseHandle(ServerHandle);

    return ApiStatus;
}


NET_API_STATUS
WINAPI
NetGetDisplayInformationIndex(
    _In_ LPCWSTR ServerName,
    _In_ DWORD Level,
    _In_ LPCWSTR Prefix,
    _Out_ LPDWORD Index)
{
    UNICODE_STRING ServerNameString, PrefixString;
    SAM_HANDLE ServerHandle = NULL;
    SAM_HANDLE DomainHandle = NULL;
    DOMAIN_DISPLAY_INFORMATION DisplayInformation;
    NET_API_STATUS ApiStatus = NERR_Success;
    NTSTATUS Status;

    TRACE("NetGetDisplayInformationIndex(%s %ld %s %p)\n",
          debugstr_w(ServerName), Level, debugstr_w(Prefix), Index);

    switch (Level)
    {
        case 1:
            DisplayInformation = DomainDisplayUser;
            break;

        case 2:
            DisplayInformation = DomainDisplayMachine;
            break;

        case 3:
            DisplayInformation = DomainDisplayGroup;
            break;

        default:
            return ERROR_INVALID_LEVEL;
    }

    if (ServerName != NULL)
        RtlInitUnicodeString(&ServerNameString, ServerName);

    /* Connect to the SAM Server */
    Status = SamConnect((ServerName != NULL) ? &ServerNameString : NULL,
                        &ServerHandle,
                        SAM_SERVER_CONNECT | SAM_SERVER_LOOKUP_DOMAIN,
                        NULL);
    if (!NT_SUCCESS(Status))
    {
        ERR("SamConnect failed (Status %08lx)\n", Status);
        ApiStatus = NetpNtStatusToApiStatus(Status);
        goto done;
    }

    /* Open the Account Domain */
    Status = OpenAccountDomain(ServerHandle,
                               (ServerName != NULL) ? &ServerNameString : NULL,
                               DOMAIN_LIST_ACCOUNTS,
                               &DomainHandle);
    if (!NT_SUCCESS(Status))
    {
        ERR("OpenAccountDomain failed (Status %08lx)\n", Status);
        ApiStatus = NetpNtStatusToApiStatus(Status);
        goto done;
    }

    RtlInitUnicodeString(&PrefixString, Prefix);

    /* Get the index */
    Status = SamGetDisplayEnumerationIndex(DomainHandle,
                                           DisplayInformation,
                                           &PrefixString,
                                           Index);
    if (!NT_SUCCESS(Status))
    {
        ERR("SamGetDisplayEnumerationIndex failed (Status %08lx)\n", Status);
        ApiStatus = NetpNtStatusToApiStatus(Status);
    }

done:
    if (DomainHandle != NULL)
        SamCloseHandle(DomainHandle);

    if (ServerHandle != NULL)
        SamCloseHandle(ServerHandle);

    return ApiStatus;
}

/* EOF */
