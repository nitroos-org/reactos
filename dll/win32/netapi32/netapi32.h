#ifndef __WINE_NETAPI32_H__
#define __WINE_NETAPI32_H__

#include <wine/config.h>

#include <limits.h>
#include <stdarg.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <windef.h>
#include <winbase.h>
#include <lmaccess.h>
#include <lmapibuf.h>
#include <lmerr.h>
#include <ntsecapi.h>
#include <nb30.h>
#include <iphlpapi.h>

#include <wine/debug.h>
#include <wine/unicode.h>

#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>

#include <ntsam.h>

#include "nbnamecache.h"
#include "netbios.h"

extern LIST_ENTRY g_EnumContextListHead;
extern CRITICAL_SECTION g_EnumContextListLock;

/* misc.c */

NTSTATUS
GetAccountDomainSid(IN PUNICODE_STRING ServerName,
                    OUT PSID *AccountDomainSid);

NTSTATUS
GetBuiltinDomainSid(OUT PSID *BuiltinDomainSid);

NTSTATUS
OpenAccountDomain(IN SAM_HANDLE ServerHandle,
                  IN PUNICODE_STRING ServerName,
                  IN ULONG DesiredAccess,
                  OUT PSAM_HANDLE DomainHandle);

NTSTATUS
OpenBuiltinDomain(IN SAM_HANDLE ServerHandle,
                  IN ULONG DesiredAccess,
                  OUT SAM_HANDLE *DomainHandle);

ULONG
GetAccountFlags(IN ULONG AccountControl,
                IN PACL Dacl);

NET_API_STATUS
BuildSidFromSidAndRid(IN PSID SrcSid,
                      IN ULONG RelativeId,
                      OUT PSID *DestSid);

VOID
CopySidFromSidAndRid(
    _Out_ PSID DstSid,
    _In_ PSID SrcSid,
    _In_ ULONG RelativeId);

PSTR
WINAPI
NetpAllocAnsiStrFromWStr(
    _In_ PWSTR InString);

PSTR
WINAPI
NetpAllocStrFromWStr(
    _In_ PWSTR InString);

PWSTR
WINAPI
NetpAllocWStrFromAnsiStr(
    _In_ PSTR InString);

PWSTR
WINAPI
NetpAllocWStrFromStr(
    _In_ PSTR InString);

PWSTR
WINAPI
NetpAllocWStrFromWStr(
    _In_ PWSTR InString);

NET_API_STATUS
WINAPI
NetpNtStatusToApiStatus(
    _In_ NTSTATUS Status);

NET_API_STATUS
WINAPI
NetpRpcStatusToApiStatus(
    _In_ DWORD Status);

/* utils.c */

NET_API_STATUS
NetpPackEnumEntries(
    _In_ ULONG Count,
    _In_ PVOID *Blocks,
    _In_ PULONG BlockSizes,
    _In_ ULONG FixedSize,
    _In_ const USHORT *PtrOffsets,
    _In_ ULONG OffsetCount,
    _Out_ PVOID *Buffer);

VOID
NetpPackStructArray(
    _Inout_ PVOID *Block,
    _In_ ULONG Count,
    _In_ ULONG FixedSize,
    _In_ const USHORT *StrOffsets,
    _In_ ULONG StrCount);

VOID
NetpPackStruct(
    _Inout_ PVOID *Block,
    _In_ ULONG FixedSize,
    _In_ const USHORT *StrOffsets,
    _In_ ULONG StrCount);

/* wksta.c */

BOOL
NETAPI_IsLocalComputer(LMCSTR ServerName);

#endif /* __WINE_NETAPI32_H__ */
