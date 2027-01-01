/*
 * PROJECT:     ReactOS cmlib regression tests
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Stands in for the boot loader's freeldr.h, so that registry.c and
 *              wlregistry.c of boot/freeldr/freeldr/ntldr compile on the host as
 *              they are. Only what these two files use; the functions are in
 *              LoaderHive.c, those no test calls are only declared.
 */

#pragma once

#include <cmlib.h>
#include <stdio.h>
#include <string.h>

/* ---- annotations and names of the kernel headers ---- */
#define _In_z_
#define _Out_opt_
#define _Inout_opt_
#define _Inout_z_
#define CODE_SEG(Name)
#define FORCEINLINE static __inline
#define MAX_PATH 260
typedef ULONG LOGICAL;
typedef ULONG_PTR PFN_NUMBER;
typedef enum { BootLoad } SERVICE_LOAD_TYPE;

#define ERROR_SUCCESS           0
#define ERROR_FILE_NOT_FOUND    2
#define ERROR_PATH_NOT_FOUND    3
#define ERROR_INVALID_DATA      13
#define ERROR_NO_MORE_ITEMS     259

#define RtlEqualUnicodeString(a, b, i)  (RtlCompareUnicodeString(a, b, i) == 0)
#define RtlInitEmptyUnicodeString(s, b, n) \
    ((s)->Buffer = (b), (s)->Length = 0, (s)->MaximumLength = (n))
#define DECLARE_UNICODE_STRING_SIZE(v, n) \
    WCHAR v##_buffer[n]; UNICODE_STRING v = { 0, (n) * sizeof(WCHAR), v##_buffer }
NTSTATUS NTAPI RtlAppendUnicodeToString(PUNICODE_STRING To, PCWSTR From);
NTSTATUS NTAPI RtlAppendUnicodeStringToString(PUNICODE_STRING To, PCUNICODE_STRING From);
BOOLEAN NTAPI RtlCreateUnicodeString(PUNICODE_STRING To, PCWSTR From);
VOID NTAPI RtlFreeUnicodeString(PUNICODE_STRING String);
size_t ldr_wcslen(PCWSTR String);
#define wcslen ldr_wcslen

#define RtlStringCbCopyA(To, Size, From)    snprintf(To, Size, "%s", From)
#define RtlStringCbCatA(To, Size, From)     strncat(To, From, (Size) - strlen(To) - 1)
NTSTATUS RtlStringCbPrintfA(PSTR To, SIZE_T Size, PCSTR Format, ...);

/* ---- debug output: none ---- */
#define DBG_DEFAULT_CHANNEL(Channel)
#define ERR(...)    do { } while (0)
#define WARN        ERR
#define TRACE       ERR

/* ---- memory ---- */
#define MM_PAGE_SIZE            4096
#define MM_PAGE_MASK            0xFFF
#define MM_PAGE_SHIFT           12
#define MM_SIZE_TO_PAGES(a)     (((a) >> MM_PAGE_SHIFT) + ((a) & MM_PAGE_MASK ? 1 : 0))

typedef enum
{
    LoaderFirmwareTemporary,
    LoaderRegistryData,
    LoaderNlsData
} TYPE_OF_MEMORY;

PVOID MmAllocateMemoryWithType(SIZE_T MemorySize, TYPE_OF_MEMORY MemoryType);
VOID MmFreeMemory(PVOID MemoryPointer);
PVOID FrLdrHeapAlloc(SIZE_T Size, ULONG Tag);
VOID FrLdrHeapFree(PVOID Ptr, ULONG Tag);
#define FrLdrTempAlloc  FrLdrHeapAlloc
#define FrLdrTempFree   FrLdrHeapFree
#define VaToPa(Va)      ((PVOID)(Va))
#define PaToVa(Pa)      ((PVOID)(Pa))

/* ---- files ---- */
typedef ULONG ARC_STATUS;
enum { ESUCCESS = 0, EIO = 5, ENOENT = 2 };
typedef enum { OpenReadOnly } OPENMODE;
typedef struct
{
    LARGE_INTEGER EndingAddress;
} FILEINFORMATION;
ARC_STATUS ArcOpen(PCSTR Path, OPENMODE Mode, ULONG *FileId);
ARC_STATUS ArcClose(ULONG FileId);
ARC_STATUS ArcRead(ULONG FileId, PVOID Buffer, ULONG Length, ULONG *Count);
ARC_STATUS ArcGetFileInformation(ULONG FileId, FILEINFORMATION *Information);
PCWSTR FsGetServiceName(ULONG FileId);

/* ---- messages to the user ---- */
VOID UiMessageBox(PCSTR Format, ...) __attribute__((format(printf, 1, 2)));

/* ---- the loader block ---- */
typedef struct
{
    PVOID AnsiCodePageData;
    PVOID OemCodePageData;
    PVOID UnicodeCodePageData;
} NLS_DATA_BLOCK, *PNLS_DATA_BLOCK;

typedef struct
{
    LIST_ENTRY BootDriverListHead;
    ULONG RegistryLength;
    PVOID RegistryBase;
    PNLS_DATA_BLOCK NlsData;
    PVOID OemFontFile;
} LOADER_PARAMETER_BLOCK, *PLOADER_PARAMETER_BLOCK;

typedef struct
{
    LIST_ENTRY Link;
    UNICODE_STRING FilePath;
    UNICODE_STRING RegistryPath;
} BOOT_DRIVER_LIST_ENTRY, *PBOOT_DRIVER_LIST_ENTRY;

/* Parts of structures winldr.h declares and the two files do not look into */
typedef struct { int Unused; } LOADER_PARAMETER_EXTENSION, SETUP_LOADER_BLOCK, HEADLESS_LOADER_BLOCK,
                               ARC_DISK_INFORMATION, LOADER_PERFORMANCE_DATA;
typedef struct _CONFIGURATION_COMPONENT_DATA *PCONFIGURATION_COMPONENT_DATA;
#define TAG_WLDR_NAME 'mNlW'
