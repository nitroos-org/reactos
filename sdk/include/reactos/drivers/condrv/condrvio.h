/*
 * PROJECT:     NitroOS Console Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Interface of \Device\ConDrv shared by the driver, kernel32 and the tests
 *
 * The IOCTL numbers, message function numbers and structure layouts below are
 * the interface between a console server (such as OpenConsole.exe) and the
 * console driver. They are interface facts, written here from the public
 * microsoft/terminal repository (MIT), dep/Console/condrv.h at commit
 * 74da6b602c25b333e24261e39fc39a3820ddd0d0.
 */

#ifndef _CONDRVIO_H_
#define _CONDRVIO_H_

#ifdef __cplusplus
extern "C" {
#endif

#define CONDRV_DEVICE_NAME L"\\Device\\ConDrv"

/* Messages delivered to the server (CD_IO_DESCRIPTOR.Function) */
#define CONSOLE_IO_CONNECT        1
#define CONSOLE_IO_DISCONNECT     2
#define CONSOLE_IO_CREATE_OBJECT  3
#define CONSOLE_IO_CLOSE_OBJECT   4
#define CONSOLE_IO_RAW_WRITE      5
#define CONSOLE_IO_RAW_READ       6
#define CONSOLE_IO_USER_DEFINED   7
#define CONSOLE_IO_RAW_FLUSH      8

typedef struct _CD_IO_DESCRIPTOR
{
    LUID Identifier;
    ULONG_PTR Process;
    ULONG_PTR Object;
    ULONG Function;
    ULONG InputSize;
    ULONG OutputSize;
    ULONG Reserved;
} CD_IO_DESCRIPTOR, *PCD_IO_DESCRIPTOR;

/* CD_CREATE_OBJECT_INFORMATION.ObjectType */
#define CD_IO_OBJECT_TYPE_CURRENT_INPUT  1
#define CD_IO_OBJECT_TYPE_CURRENT_OUTPUT 2
#define CD_IO_OBJECT_TYPE_NEW_OUTPUT     3
#define CD_IO_OBJECT_TYPE_GENERIC        4

typedef struct _CD_CREATE_OBJECT_INFORMATION
{
    ULONG ObjectType;
    ULONG ShareMode;
    ACCESS_MASK DesiredAccess;
} CD_CREATE_OBJECT_INFORMATION, *PCD_CREATE_OBJECT_INFORMATION;

/* Extended attribute names of a \Connect open */
#define CD_BROKER_EA_NAME "broker"
#define CD_SERVER_EA_NAME "server"
#define CD_ATTACH_EA_NAME "attach"

typedef struct _CD_ATTACH_INFORMATION
{
    HANDLE ProcessId;
} CD_ATTACH_INFORMATION, *PCD_ATTACH_INFORMATION;

typedef struct _CD_CONNECTION_INFORMATION
{
    ULONG_PTR Process;
    ULONG_PTR Input;
    ULONG_PTR Output;
} CD_CONNECTION_INFORMATION, *PCD_CONNECTION_INFORMATION;

typedef struct _CD_IO_BUFFER
{
    ULONG Size;
    PVOID Buffer;
} CD_IO_BUFFER, *PCD_IO_BUFFER;

typedef struct _CD_USER_DEFINED_IO
{
    HANDLE Client;
    ULONG InputCount;
    ULONG OutputCount;
    CD_IO_BUFFER Buffers[ANYSIZE_ARRAY];
} CD_USER_DEFINED_IO, *PCD_USER_DEFINED_IO;

typedef struct _CD_IO_BUFFER_DESCRIPTOR
{
    PVOID Data;
    ULONG Size;
    ULONG Offset;
} CD_IO_BUFFER_DESCRIPTOR, *PCD_IO_BUFFER_DESCRIPTOR;

typedef struct _CD_IO_COMPLETE
{
    LUID Identifier;
    IO_STATUS_BLOCK IoStatus;
    CD_IO_BUFFER_DESCRIPTOR Write;
} CD_IO_COMPLETE, *PCD_IO_COMPLETE;

typedef struct _CD_IO_OPERATION
{
    LUID Identifier;
    CD_IO_BUFFER_DESCRIPTOR Buffer;
} CD_IO_OPERATION, *PCD_IO_OPERATION;

typedef struct _CD_IO_SERVER_INFORMATION
{
    HANDLE InputAvailableEvent;
} CD_IO_SERVER_INFORMATION, *PCD_IO_SERVER_INFORMATION;

#ifndef FILE_DEVICE_CONSOLE
#define FILE_DEVICE_CONSOLE 0x00000050
#endif

#define IOCTL_CONDRV_READ_IO                CTL_CODE(FILE_DEVICE_CONSOLE, 1, METHOD_OUT_DIRECT, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_COMPLETE_IO            CTL_CODE(FILE_DEVICE_CONSOLE, 2, METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_READ_INPUT             CTL_CODE(FILE_DEVICE_CONSOLE, 3, METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_WRITE_OUTPUT           CTL_CODE(FILE_DEVICE_CONSOLE, 4, METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_ISSUE_USER_IO          CTL_CODE(FILE_DEVICE_CONSOLE, 5, METHOD_OUT_DIRECT, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_DISCONNECT_PIPE        CTL_CODE(FILE_DEVICE_CONSOLE, 6, METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_SET_SERVER_INFORMATION CTL_CODE(FILE_DEVICE_CONSOLE, 7, METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_GET_SERVER_PID         CTL_CODE(FILE_DEVICE_CONSOLE, 8, METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_GET_DISPLAY_SIZE       CTL_CODE(FILE_DEVICE_CONSOLE, 9, METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_UPDATE_DISPLAY         CTL_CODE(FILE_DEVICE_CONSOLE, 10, METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_SET_CURSOR             CTL_CODE(FILE_DEVICE_CONSOLE, 11, METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_ALLOW_VIA_UIACCESS     CTL_CODE(FILE_DEVICE_CONSOLE, 12, METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_LAUNCH_SERVER          CTL_CODE(FILE_DEVICE_CONSOLE, 13, METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_GET_FONT_SIZE          CTL_CODE(FILE_DEVICE_CONSOLE, 14, METHOD_NEITHER, FILE_ANY_ACCESS)

/*
 * NitroOS private requests (function codes in the 0x800+ range reserved for
 * non-Microsoft use). Not part of the server protocol; used by kernel32 only.
 *
 * IOCTL_CONDRV_NITRO_QUERY_OBJECT: on any ConDrv handle; output CD_NITRO_OBJECT_INFO.
 * IOCTL_CONDRV_NITRO_GET_INPUT_EVENT: on a client handle; output a HANDLE (in the
 *   caller's table, SYNCHRONIZE only) to the event the server signals while
 *   console input is available. STATUS_NOT_FOUND if the server set none.
 */
#define IOCTL_CONDRV_NITRO_QUERY_OBJECT     CTL_CODE(FILE_DEVICE_CONSOLE, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_CONDRV_NITRO_GET_INPUT_EVENT  CTL_CODE(FILE_DEVICE_CONSOLE, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* CD_NITRO_OBJECT_INFO.Kind */
#define CD_NITRO_KIND_SERVER     1
#define CD_NITRO_KIND_REFERENCE  2
#define CD_NITRO_KIND_CONNECTION 3
#define CD_NITRO_KIND_INPUT      4
#define CD_NITRO_KIND_OUTPUT     5
#define CD_NITRO_KIND_OBJECT     6

typedef struct _CD_NITRO_OBJECT_INFO
{
    ULONG Kind;
    ULONG Flags;          /* CD_NITRO_FLAG_* */
    ULONG64 ServerProcessId;
} CD_NITRO_OBJECT_INFO, *PCD_NITRO_OBJECT_INFO;

#define CD_NITRO_FLAG_SERVER_DEAD 0x1
#define CD_NITRO_FLAG_CONNECTED   0x2   /* the caller has a live connection to this server */

#ifdef __cplusplus
}
#endif

#endif /* _CONDRVIO_H_ */
