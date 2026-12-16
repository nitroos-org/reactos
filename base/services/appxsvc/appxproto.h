/*
 * PROJECT:     NitroOS app package deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The records the sandboxed package worker (appxwork.exe) sends to the service over its pipe
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A record is a 1-byte type and a 4-byte length (little-endian), then LENGTH bytes. Whatever is in them comes from
 * a package a user chose and from a process that may have been taken over by that package: the service reads
 * every record with bounds, in the order below, and reads nothing else from the pipe.
 *
 *   HELLO                                  exactly once, first: DWORD version
 *   PACKAGE                                once: the manifest summary (see appxrec.c)
 *   TABLE_BEGIN                            once: DWORD count, DWORD reserved (0)
 *   TABLE_FILE x count                     DWORD index (0, 1, 2, ...), DWORD kind, ULONGLONG size, DWORD path length
 *                                          in UTF-16 units, the path (relative, '\'-separated, no NUL)
 *   (FILE, DATA x n, END) x count          the files in table order: FILE DWORD index; DATA the bytes (at most
 *                                          64 KB each, in sum exactly the table's size); END DWORD index
 *   DONE                                   last: DWORD status (0 = the package was read in full), DWORD extended
 *                                          (the reader's refusal class, or a Win32 error)
 * A DONE with a status may come at any point, instead of what is next.
 *
 * PACKAGE: DWORD architecture, WORD version[4], WORD min_version[4], DWORD full_trust, DWORD capabilities,
 * DWORD capability set (APPXPKG_CAP_*), DWORD application count, DWORD extension count; then the strings name, publisher, resource id, display name,
 * publisher display name, logo (a string is a DWORD length in UTF-16 units and the units, no NUL); then per
 * application: id, executable, display name (strings) and DWORD table index of the executable; then per extension:
 * DWORD application, DWORD kind, category, name and value (strings), DWORD flags, DWORD port_min, DWORD port_max,
 * DWORD remote_min, DWORD remote_max (the local and the remote ports of a firewall rule; 0 and 0 for every other kind).
 * The application's kind word carries one more bit: APPXW_APP_UNLISTED (the manifest says AppListEntry="none").
 * (Version 3. The service checks every one of these again, parses the signed manifest itself and refuses the package when
 * its own summary differs from this one in any field; "needs elevation" is not sent, the service works it out. A worker of
 * another version is refused at HELLO.)
 */

#ifndef APPXPROTO_H
#define APPXPROTO_H

#define APPXW_APP_UNLISTED  0x100   /* in an application's kind word: AppListEntry="none" */
#define APPXW_VERSION           3

#define APPXW_HELLO             1
#define APPXW_PACKAGE           2
#define APPXW_TABLE_BEGIN       3
#define APPXW_TABLE_FILE        4
#define APPXW_FILE              5
#define APPXW_DATA              6
#define APPXW_END               7
#define APPXW_DONE              8

#define APPXW_HEADER_SIZE       5
#define APPXW_MAX_RECORD        (1024 * 1024)
#define APPXW_MAX_DATA          (64 * 1024)
#define APPXW_MAX_FILES         (1024 * 1024)
#define APPXW_MAX_FILE_SIZE     ((ULONGLONG)1 << 40)
#define APPXW_MAX_STRING        4096    /* UTF-16 units of one manifest string */

#define APPXW_KIND_PAYLOAD      0       /* a file of the block map: every 64 KB block is checked by the worker */
#define APPXW_KIND_FOOTPRINT    1       /* [Content_Types].xml, AppxBlockMap.xml, AppxSignature.p7x, CodeIntegrity.cat */

/* the worker's refusals that are not the reader's (APPXPKG_E_*, below 100) */
#define APPXW_E_BLOCK_HASH      1001    /* a block, or the number of blocks, that the block map does not give */
#define APPXW_E_HASHER          1002    /* the hash could not be computed */
#define APPXW_E_PIPE            1003    /* the pipe to the service failed */
#define APPXW_E_PART_READ       1004    /* a part that cannot be read (damaged zip data, wrong size) */
#define APPXW_E_CRC             1005    /* the CRC-32 of a part is not the zip directory's */
#define APPXW_E_SYSTEM          0x10000 /* ORed with the Win32 error of a system call that failed in the worker */

/* the version of the system the manifest's TargetDeviceFamily MinVersion is compared with */
#define APPXW_SYSTEM_VERSION_0  10
#define APPXW_SYSTEM_VERSION_1  0
#define APPXW_SYSTEM_VERSION_2  19045
#define APPXW_SYSTEM_VERSION_3  0

#endif
