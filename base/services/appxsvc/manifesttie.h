/*
 * PROJECT:     ReactOS Appx deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Ties the manifest the writer gets to the signature (review 3c M2, manifest_verified)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _APPXSVC_MANIFESTTIE_H
#define _APPXSVC_MANIFESTTIE_H

#include "appxhost.h"
#include "appxpkg.h"

/* The signature (WinVerifyTrust on the service's deny-write copy of the package) covers every local file record of the zip, so the
 * inflated AppxManifest.xml of that copy is the signed manifest. The service reads it itself (the zip reader is the one the
 * signature check already runs in this process) and compares every byte the untrusted worker streams for the manifest with it: what
 * the registration then acts on is the signed manifest, never something the worker made up. */
struct manifest_tie;

/* Reads the signed manifest from COPY (a handle of the verified file, read from offset 0). FALSE: it cannot be read (too large,
 * damaged, no manifest): the caller must not set manifest_verified. */
BOOL appx_tie_load(HANDLE copy, struct manifest_tie **tie);
/* The table the worker sent: exactly one File is AppxManifest.xml, of the signed size. FALSE: refuse the package. */
BOOL appx_tie_table(struct manifest_tie *tie, const struct appxrec_table *table);
/* Data of file INDEX: for the manifest, a byte that is not the signed one (or one beyond its end) is FALSE. */
BOOL appx_tie_data(struct manifest_tie *tie, DWORD index, const BYTE *data, DWORD length);
/* End of file INDEX: for the manifest, FALSE when fewer bytes than the signed manifest came. */
BOOL appx_tie_end(struct manifest_tie *tie, DWORD index);
void appx_tie_free(struct manifest_tie *tie);

/* The service parses the signed manifest itself, with the parser the worker uses (appxpkg_parse_manifest, sdk/lib/appxpkg/deploy.c, the
 * one entry point of that library the service calls on package bytes besides appxpkg_open_package / appxpkg_read_part of appx_tie_load),
 * on its own copy of the bytes, under the limits of the worker's parse: at most MANIFEST_LIMIT (1 MB) of manifest, 32 levels of elements,
 * 64 attributes, 512 namespaces, 1000 extensions, 100 applications. TABLE is the worker's table, already tied (appx_tie_table): its payload
 * files are what an Executable is looked up in, and the ENTRY of such a file is its index in TABLE. */
struct tie_manifest
{
    struct appxpkg_manifest manifest;
    struct appxpkg_file *files;         /* what manifest.applications[].file point into */
};
/* ERROR_SUCCESS, or the library's refusal (APPXPKG_E_*) */
DWORD appx_tie_parse(struct manifest_tie *tie, const struct appxrec_table *table, struct tie_manifest *out);
void appx_tie_manifest_free(struct tie_manifest *parsed);

#endif
