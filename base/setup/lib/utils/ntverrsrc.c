/*
 * PROJECT:     ReactOS Setup Library
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     NT Version Resource Management API
 * COPYRIGHT:   Copyright 2017-2018 Hermes Belusca-Maito
 *
 * NOTE 1: Adapted from Wine-synced dll/win32/version DLL.
 * NOTE 2: We only deal with 32-bit PE executables.
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"
#include <ndk/ldrtypes.h>
#include <ndk/ldrfuncs.h>

#include "ntverrsrc.h"

#define NDEBUG
#include <debug.h>


/* FUNCTIONS ****************************************************************/

#define MAKEINTRESOURCE(i)  ((ULONG_PTR)(USHORT)(i))
#define RT_VERSION          MAKEINTRESOURCE(16) // See psdk/winuser.h
#define VS_VERSION_INFO     1                   // See psdk/verrsrc.h
#define VS_FILE_INFO        RT_VERSION

NTSTATUS
NtGetVersionResource(
    IN PVOID BaseAddress,
    OUT PVOID* Resource,
    OUT PULONG ResourceSize OPTIONAL)
{
    NTSTATUS Status;
    LDR_RESOURCE_INFO ResourceInfo;
    PIMAGE_RESOURCE_DATA_ENTRY ResourceDataEntry;
    PVOID Data = NULL;
    ULONG Size = 0;

    /* Try to find the resource (language-neutral) */
    ResourceInfo.Type = RT_VERSION;
    ResourceInfo.Name = VS_VERSION_INFO;
    ResourceInfo.Language = MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL);

    Status = LdrFindResource_U(BaseAddress,
                               &ResourceInfo,
                               RESOURCE_DATA_LEVEL,
                               &ResourceDataEntry);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtGetVersionResource: Version resource not found, Status 0x%08lx\n", Status);
        return Status;
    }

    /* Access the resource */
    Status = LdrAccessResource(BaseAddress,
                               ResourceDataEntry,
                               &Data,
                               &Size);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtGetVersionResource: Cannot access Version resource, Status 0x%08lx\n", Status);
        return Status;
    }

    *Resource = Data;
    if (ResourceSize) *ResourceSize = Size;

    return STATUS_SUCCESS;
}

/* NOTE: the xxx_STRUCT16 version differs by storing strings in ANSI, not in UNICODE */
typedef struct _VS_VERSION_INFO_STRUCT32
{
    WORD  wLength;
    WORD  wValueLength;
    WORD  wType; /* 1:Text, 0:Binary */
    WCHAR szKey[1];
#if 0   /* variable length structure */
    /* DWORD aligned */
    BYTE  Value[];
    /* DWORD aligned */
    VS_VERSION_INFO_STRUCT32 Children[];
#endif
}   VS_VERSION_INFO_STRUCT32, *PVS_VERSION_INFO_STRUCT32;
typedef const VS_VERSION_INFO_STRUCT32 *PCVS_VERSION_INFO_STRUCT32;

#define DWORD_ALIGN( base, ptr ) \
    ( (ULONG_PTR)(base) + ((((ULONG_PTR)(ptr) - (ULONG_PTR)(base)) + 3) & ~3) )

#define VersionInfo32_Value( ver )  \
    DWORD_ALIGN( (ver), (ver)->szKey + wcslen((ver)->szKey) + 1 )

/*
 * The version block is read only inside the resource, and every node only inside its parent: a node is used if its
 * header fits, its wLength is not less than its header and not more than what is left of its parent, and its key
 * ends with a terminator inside it. VersionInfo32_Value is used only on such nodes.
 */
static BOOLEAN
VersionInfo32_Valid(
    IN PCVS_VERSION_INFO_STRUCT32 info,
    IN ULONG_PTR End)
{
    ULONG_PTR p = (ULONG_PTR)info;
    SIZE_T avail, n;

    if (p >= End)
        return FALSE;
    avail = End - p;
    if (avail < FIELD_OFFSET(VS_VERSION_INFO_STRUCT32, szKey) + sizeof(WCHAR))
        return FALSE;
    if (info->wLength < FIELD_OFFSET(VS_VERSION_INFO_STRUCT32, szKey) + sizeof(WCHAR) || info->wLength > avail)
        return FALSE;
    for (n = 0; n < (info->wLength - FIELD_OFFSET(VS_VERSION_INFO_STRUCT32, szKey)) / sizeof(WCHAR); n++)
    {
        if (!info->szKey[n])
            return TRUE;
    }
    return FALSE;
}

/* The bytes from a node's (aligned) value to the end of the node; 0 when the value lies past the end */
static ULONG
VersionInfo32_BytesLeft(
    IN PCVS_VERSION_INFO_STRUCT32 info)
{
    SIZE_T off = VersionInfo32_Value(info) - (ULONG_PTR)info;

    return off < info->wLength ? (ULONG)(info->wLength - off) : 0;
}

/*
 * Whether a valid node's value is returned: its aligned offset is not past the end of the node, and its wValueLength,
 * taken as a number, is not more than the bytes left in the node after that offset (also for text, whose wValueLength
 * counts characters: a text that states its length in bytes is returned)
 */
static BOOLEAN
VersionInfo32_ValueFits(
    IN PCVS_VERSION_INFO_STRUCT32 info)
{
    SIZE_T off = VersionInfo32_Value(info) - (ULONG_PTR)info;

    return off <= info->wLength && info->wValueLength <= info->wLength - off;
}

/* info is a valid node: its wLength bytes lie inside the block */
static PCVS_VERSION_INFO_STRUCT32
VersionInfo32_FindChild(
    IN PCVS_VERSION_INFO_STRUCT32 info,
    IN PCWSTR szKey,
    IN UINT cchKey)
{
    ULONG_PTR End = (ULONG_PTR)info + info->wLength;
    SIZE_T off = (VersionInfo32_Value(info) - (ULONG_PTR)info) +
                 ((info->wValueLength * (info->wType ? 2 : 1) + 3) & ~3);

    while (off < info->wLength)
    {
        PCVS_VERSION_INFO_STRUCT32 child = (PCVS_VERSION_INFO_STRUCT32)((ULONG_PTR)info + off);

        if (!VersionInfo32_Valid(child, End))
            return NULL;
        if (wcslen(child->szKey) == cchKey && !_wcsnicmp(child->szKey, szKey, cchKey))
            return child;
        off += (child->wLength + 3) & ~3;
    }

    return NULL;
}

static NTSTATUS
VersionInfo32_QueryValue(
    IN PCVS_VERSION_INFO_STRUCT32 info,
    IN PCWSTR lpSubBlock,
    OUT PVOID* lplpBuffer,
    OUT PUINT puLen OPTIONAL,
    OUT BOOL* pbText OPTIONAL)
{
    PCWSTR lpNextSlash;
    ULONG len;

    DPRINT("lpSubBlock : (%S)\n", lpSubBlock);

    while (*lpSubBlock)
    {
        /* Find next path component */
        for (lpNextSlash = lpSubBlock; *lpNextSlash; lpNextSlash++)
        {
            if (*lpNextSlash == '\\')
                break;
        }

        /* Skip empty components */
        if (lpNextSlash == lpSubBlock)
        {
            lpSubBlock++;
            continue;
        }

        /* We have a non-empty component: search info for key */
        info = VersionInfo32_FindChild(info, lpSubBlock, lpNextSlash - lpSubBlock);
        if (!info)
        {
            if (puLen) *puLen = 0;
            return STATUS_RESOURCE_TYPE_NOT_FOUND;
        }

        /* Skip path component */
        lpSubBlock = lpNextSlash;
    }

    /*
     * A value that does not fit inside its node is not returned; an empty value is NULL. The length of a text is
     * not more than the characters left in the node, so the caller reads nothing past it.
     */
    if (!VersionInfo32_ValueFits(info))
        return STATUS_RESOURCE_TYPE_NOT_FOUND;
    len = info->wValueLength;
    if (info->wType && len > VersionInfo32_BytesLeft(info) / sizeof(WCHAR))
        len = VersionInfo32_BytesLeft(info) / sizeof(WCHAR);
    *lplpBuffer = len ? (PVOID)VersionInfo32_Value(info) : NULL;
    if (puLen)
        *puLen = len;
    if (pbText)
        *pbText = info->wType;

    return STATUS_SUCCESS;
}

/*
 * pBlock is the version resource of BlockSize bytes (as NtGetVersionResource returns it). Nothing outside it is
 * read: the root node must fit in it, and every node inside its parent. A node whose value lies past its end, or whose
 * wValueLength is more than the bytes left in it, is not found; *puLen counts characters for text (at most the
 * characters left in the node), bytes otherwise; an empty value is returned as NULL with a length of 0.
 */
static NTSTATUS
VersionResource_Query(
    IN const VOID* pBlock,
    IN ULONG BlockSize,
    IN PCWSTR lpSubBlock,
    OUT PVOID* lplpBuffer,
    OUT PUINT puLen OPTIONAL,
    OUT BOOL* pbText OPTIONAL)
{
    PCVS_VERSION_INFO_STRUCT32 info = pBlock;

    DPRINT("%s (%p, %lu, %S, %p, %p)\n", __FUNCTION__, pBlock, BlockSize, lpSubBlock, lplpBuffer, puLen);

    *lplpBuffer = NULL;
    if (puLen) *puLen = 0;

    if (!pBlock)
        return STATUS_INVALID_PARAMETER;

    if (!VersionInfo32_Valid(info, (ULONG_PTR)pBlock + BlockSize))
        return STATUS_RESOURCE_DATA_NOT_FOUND;

    if (!lpSubBlock || !*lpSubBlock)
        lpSubBlock = L"\\";

    return VersionInfo32_QueryValue(info, lpSubBlock, lplpBuffer, puLen, pbText);
}

NTSTATUS
NtVerQueryValue(
    IN const VOID* pBlock,
    IN ULONG BlockSize,
    IN PCWSTR lpSubBlock,
    OUT PVOID* lplpBuffer,
    OUT PUINT puLen)
{
    return VersionResource_Query(pBlock, BlockSize, lpSubBlock, lplpBuffer, puLen, NULL);
}

/*
 * As NtVerQueryValue, for a value that must be text: a value whose node is not of the text type (wType 0, where
 * wValueLength counts bytes) is not found. *pcchText counts characters and is at most the characters left in the node,
 * so a caller that reads *pcchText characters stays inside the node.
 */
NTSTATUS
NtVerQueryText(
    IN const VOID* pBlock,
    IN ULONG BlockSize,
    IN PCWSTR lpSubBlock,
    OUT PCWSTR* pText,
    OUT PUINT pcchText)
{
    PVOID Value = NULL;
    UINT Length = 0;
    BOOL IsText = FALSE;
    NTSTATUS Status;

    *pText = NULL;
    *pcchText = 0;
    Status = VersionResource_Query(pBlock, BlockSize, lpSubBlock, &Value, &Length, &IsText);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!IsText)
        return STATUS_RESOURCE_TYPE_NOT_FOUND;
    *pText = Value;
    *pcchText = Length;
    return STATUS_SUCCESS;
}

/* EOF */
