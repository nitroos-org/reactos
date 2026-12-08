/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Reader of app packages (.appx, .msix): the zip container and the block map
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef APPXPKG_H
#define APPXPKG_H

/* limits on what is read into memory */
#define MAX_DIRECTORY_SIZE  (64 * 1024 * 1024)
#define MAX_ENTRIES         (1024 * 1024)
#define MAX_SIGNATURE_SIZE  (4 * 1024 * 1024)
#define MAX_PART_SIZE       ((ULONGLONG)256 * 1024 * 1024)
#define MAX_END_EXTRA       65536
#define MAX_HASH            64
#define CHUNK               (64 * 1024)

#define LOCAL_HEADER_SIZE   30
#define DIR_HEADER_SIZE     46
#define END_SIZE            22
#define END64_SIZE          56
#define LOCATOR_SIZE        20

static const char signature_name[] = "AppxSignature.p7x";
static const char content_types_name[] = "[Content_Types].xml";
static const char block_map_name[] = "AppxBlockMap.xml";
static const char code_integrity_name[] = "AppxMetadata/CodeIntegrity.cat";
static const char bundle_manifest_name[] = "AppxMetadata/AppxBundleManifest.xml";
static const char manifest_name[] = "AppxManifest.xml";

struct source
{
    HANDLE file;
    const BYTE *mem;
    ULONGLONG size;
};

struct entry
{
    const char *name;   /* inside the directory copy, not terminated */
    DWORD name_len;
    WORD flags;
    WORD method;
    DWORD crc;
    ULONGLONG csize;
    ULONGLONG usize;
    ULONGLONG offset;   /* of the local header */
    ULONGLONG data;     /* of the data, after the layout check */
    DWORD dir_pos;      /* of the directory entry */
};

struct package
{
    struct source src;
    BYTE *dir;
    DWORD dir_size;
    ULONGLONG dir_offset;
    struct entry *entries;
    DWORD count;
    /* end records */
    BOOL zip64;
    WORD end64_made, end64_needed;
    BYTE *end64_extra;
    DWORD end64_extra_len;
    DWORD locator_disk, locator_disks;
    BOOL count_marker, size_marker, offset_marker;
    BYTE *comment;
    WORD comment_len;
    BOOL trailing;      /* bytes follow the end record */
    /* parts */
    int signature, content_types, block_map, code_integrity, bundle_manifest, manifest;
    /* the block map's hash method: the digest algorithm of the package */
    ALG_ID map_alg;
    DWORD map_hash_len;
};

struct hasher
{
    HCRYPTPROV prov;
    HCRYPTHASH hash;
};

typedef BOOL (*part_sink)(void *context, const BYTE *data, DWORD len);

/* sets ERROR_BAD_FORMAT and returns FALSE */
BOOL bad_format(void);
/* ASCII lower case */
int fold(BYTE c);
BOOL read_at(const struct source *src, ULONGLONG offset, void *buffer, DWORD len);
/* reads the container of SRC and checks it and the block map's entry of the manifest */
BOOL open_package(struct package *pkg, const struct source *src);
void free_package(struct package *pkg);
BOOL read_part(const struct package *pkg, const struct entry *e, ULONGLONG limit, part_sink sink, void *context);
BOOL hasher_start(struct hasher *h, ALG_ID alg);
BOOL hasher_add(struct hasher *h, const BYTE *data, DWORD len);
BOOL hasher_finish(struct hasher *h, BYTE *out, DWORD len);
void hasher_abort(struct hasher *h);

#endif /* APPXPKG_H */
