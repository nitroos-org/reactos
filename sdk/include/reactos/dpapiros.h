/*
 * PROJECT:     ReactOS LSA
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     ReactOS private messages of the MSV1_0 authentication package for the data protection API
 *              (CryptProtectData / CryptUnprotectData of crypt32): the keys of the users stay inside the LSA.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * crypt32 connects untrusted and sends one of these messages with LsaCallAuthenticationPackage. The package judges
 * the caller by its token (the thread's, else the process's): a blob is made with, and opened only with, a key of
 * that user. The messages are flat (offsets, no pointers): the same for 32-bit and 64-bit callers (WoW64 passes
 * them through unchanged).
 */

#pragma once

/* MessageType of LsaCallAuthenticationPackage for the MSV1_0 package */
#define MsV1_0RosDpapiProtect       0x4d530010
#define MsV1_0RosDpapiUnprotect     0x4d530011

/* Flags of the request (the CRYPTPROTECT_* flags the package acts on) */
#define DPAPI_ROS_LOCAL_MACHINE     0x00000004  /* CRYPTPROTECT_LOCAL_MACHINE: a key of the computer, not of the user */

/* The protocol status for a blob or a request whose key is not available to the caller: a key of the user that
 * only the user's password opens and no logon with the password is alive, a blob of another user, a key that was
 * replaced when an administrator set a new password (a customer status: crypt32 answers NTE_BAD_KEY_STATE) */
#define STATUS_ROS_DPAPI_NO_KEY     ((NTSTATUS)0xE0000010)

/* The largest data, entropy and description of one request (the LSA takes submit buffers up to 1 MB) */
#define DPAPI_ROS_MAX_DATA          (0x100000 - 0x1000)

/* The request; the bytes it names follow it (offsets from the start of the request) */
typedef struct _MSV1_0_ROS_DPAPI_REQUEST
{
    ULONG MessageType;
    ULONG Flags;
    ULONG DataOffset;           /* Protect: the plain data; Unprotect: the blob */
    ULONG DataLength;
    ULONG EntropyOffset;        /* the optional entropy (0 bytes: none) */
    ULONG EntropyLength;
    ULONG DescriptionOffset;    /* Protect: the description, UTF-16, not terminated (0 bytes: none) */
    ULONG DescriptionLength;
} MSV1_0_ROS_DPAPI_REQUEST, *PMSV1_0_ROS_DPAPI_REQUEST;

/* The answer (in memory of the caller, to release with LsaFreeReturnBuffer); the bytes follow it */
typedef struct _MSV1_0_ROS_DPAPI_RESPONSE
{
    ULONG MessageType;
    ULONG Flags;
    ULONG DataOffset;           /* Protect: the blob; Unprotect: the plain data */
    ULONG DataLength;
    ULONG DescriptionOffset;    /* Unprotect: the description, UTF-16, not terminated */
    ULONG DescriptionLength;
} MSV1_0_ROS_DPAPI_RESPONSE, *PMSV1_0_ROS_DPAPI_RESPONSE;

/* The same layout for 32-bit and 64-bit callers */
C_ASSERT(sizeof(MSV1_0_ROS_DPAPI_REQUEST) == 32);
C_ASSERT(sizeof(MSV1_0_ROS_DPAPI_RESPONSE) == 24);
