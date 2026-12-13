/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Builds app packages for the deployment tests: a stored zip, a block map with real SHA-256 block hashes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef PKGBUILD_H
#define PKGBUILD_H

struct pk_part
{
    const char *zip_name;
    const BYTE *data;
    DWORD len;
    const char *map_name;       /* the File name in the block map (NULL: the part is not in the map) */
    BOOL deflate;               /* the zip holds the part deflated (method 8); the block map describes the inflated bytes */
    BOOL tamper;                /* the zip holds the data with its first byte changed; the block map has the real hashes */
};

extern const char pk_default_manifest[];
/* the package's [Content_Types].xml (NULL: an empty Types element without a namespace) */
extern const char *pk_content_types;

/* A package of PARTS and a manifest (NULL: pk_default_manifest), with its block map; FREE the result with free() */
BYTE *pk_build(const struct pk_part *parts, DWORD count, const char *manifest, DWORD *size);
/* Writes the bytes to a new file in the test's directory and returns a synchronous read handle of it (NULL: failed);
 * PATH receives its name. */
HANDLE pk_open(const BYTE *data, DWORD size, WCHAR *path);

/* the architecture of the test packages: the one of this build (a 32-bit system refuses x64 packages) */
#ifdef _WIN64
#define PKG_ARCH "x64"
#else
#define PKG_ARCH "x86"
#endif

#endif
