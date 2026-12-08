/*
 * PROJECT:     Virtual CD-ROM class driver
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Private control interface of the virtual CD-ROM driver
 */

#ifndef _VCDIOCTL_H_
#define _VCDIOCTL_H_

#define IOCTL_VCDROM_BASE 0x2
#define IOCTL_VCDROM_CREATE_DRIVE CTL_CODE(IOCTL_VCDROM_BASE, 0xCC0, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_VCDROM_DELETE_DRIVE CTL_CODE(IOCTL_VCDROM_BASE, 0xCC1, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_VCDROM_MOUNT_IMAGE  CTL_CODE(IOCTL_VCDROM_BASE, 0xCC2, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_VCDROM_ENUMERATE_DRIVES CTL_CODE(IOCTL_VCDROM_BASE, 0xCC3, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_VCDROM_GET_IMAGE_PATH CTL_CODE(IOCTL_VCDROM_BASE, 0xCC4, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* Create a drive and mount the image in one step (control device only) */
#define IOCTL_VCDROM_ATTACH_IMAGE CTL_CODE(IOCTL_VCDROM_BASE, 0xCC5, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* Find the drive that serves the image behind a file handle (control device only) */
#define IOCTL_VCDROM_QUERY_IMAGE  CTL_CODE(IOCTL_VCDROM_BASE, 0xCC6, METHOD_BUFFERED, FILE_ANY_ACCESS)

/*
 * The image is given as a handle the caller opened itself, so the caller's own access rights decide
 * whether it may be mounted. FileHandle is 64 bits wide so that 32-bit and 64-bit callers use the
 * same layout (sign-extend a 32-bit handle). Path is for display and for persistent mounts only.
 */
typedef struct _MOUNT_PARAMETERS
{
    ULONG64 FileHandle;
    WCHAR Path[255];
    USHORT Length;
    ULONG Flags;
} MOUNT_PARAMETERS, *PMOUNT_PARAMETERS;

#define MOUNT_FLAG_SUPP_UDF    0x1
#define MOUNT_FLAG_SUPP_JOLIET 0x2

typedef struct _ATTACH_PARAMETERS
{
    MOUNT_PARAMETERS Mount;
    ULONG AttachFlags;
    WCHAR Letter;           /* 0: the first free letter from D: */
} ATTACH_PARAMETERS, *PATTACH_PARAMETERS;

/*
 * A self-relative security descriptor may follow ATTACH_PARAMETERS in the input buffer (all the bytes after the
 * structure, at most VCD_MAX_SD_LENGTH). Its DACL becomes the DACL of the drive. Without one, the drive is for the
 * user who attached it, the administrators and the system only.
 */
#define VCD_MAX_SD_LENGTH 0x10000

/* The drive goes away when the handle of the control device that attached it is closed */
#define ATTACH_FLAG_DETACH_ON_CLOSE 0x1

typedef struct _QUERY_IMAGE_PARAMETERS
{
    ULONG64 FileHandle;
} QUERY_IMAGE_PARAMETERS, *PQUERY_IMAGE_PARAMETERS;

typedef struct _DRIVES_LIST
{
    USHORT Count;
    WCHAR Drives[26];
} DRIVES_LIST, *PDRIVES_LIST;

typedef struct _IMAGE_PATH
{
    WCHAR Path[255];
    USHORT Length;
    USHORT Mounted;
} IMAGE_PATH, *PIMAGE_PATH;

/*
 * A 32-bit caller (WoW64 passes these buffers on unchanged) and the 64-bit driver must see the same layout. The
 * Windows ABI aligns a 64-bit member to 8 bytes on x86 too (the compilers of the tree target it: MinGW and MSVC);
 * a compiler that did not would fail here.
 */
C_ASSERT(FIELD_OFFSET(MOUNT_PARAMETERS, Path) == 8);
C_ASSERT(FIELD_OFFSET(MOUNT_PARAMETERS, Length) == 518);
C_ASSERT(FIELD_OFFSET(MOUNT_PARAMETERS, Flags) == 520);
C_ASSERT(sizeof(MOUNT_PARAMETERS) == 528);
C_ASSERT(FIELD_OFFSET(ATTACH_PARAMETERS, AttachFlags) == 528);
C_ASSERT(FIELD_OFFSET(ATTACH_PARAMETERS, Letter) == 532);
C_ASSERT(sizeof(ATTACH_PARAMETERS) == 536);
C_ASSERT(sizeof(QUERY_IMAGE_PARAMETERS) == 8);
C_ASSERT(sizeof(DRIVES_LIST) == 54);
C_ASSERT(sizeof(IMAGE_PATH) == 514);

#endif
