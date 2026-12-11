/*
 * PROJECT:     NitroOS unit tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Packages built at run time for the container rows and the fuzz loop of the package reader
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef APPXPKG_TEST_CONTAINER_H
#define APPXPKG_TEST_CONTAINER_H

#define CONTAINER_MAX_PARTS 24

struct cbuf
{
    BYTE *d;
    DWORD n, cap;
    BOOL failed;
};

/* one part: its zip name, its block-map name (NULL: none), its bytes */
struct cpart
{
    const char *zip_name, *map_name;
    const BYTE *data;
    DWORD len;
    BOOL deflate;           /* stored deflated */
    BOOL zip64;             /* sizes and offset in zip64 extra fields */
    DWORD map_twice;        /* the block map names it this many more times */
    const BYTE *cdata;      /* with DEFLATE: these compressed bytes instead of deflating DATA */
    DWORD clen;
};

/* where the structures of a built package are */
struct container
{
    struct cbuf data;
    DWORD count;
    DWORD local[CONTAINER_MAX_PARTS], payload[CONTAINER_MAX_PARTS], dirent[CONTAINER_MAX_PARTS];
    DWORD dir_offset, end64, locator, end;
};

#define CB_DEFLATE      1   /* the manifest and the block map deflated */
#define CB_ZIP64_END    2   /* zip64 end record and locator */
#define CB_NO_MANIFEST  4
#define CB_NO_BLOCK_MAP 8

extern const char container_manifest[];

void cbuf_add(struct cbuf *b, const void *p, DWORD n);
void cbuf_addf(struct cbuf *b, const char *fmt, ...);
void put16(BYTE *p, DWORD v);
void put32(BYTE *p, DWORD v);
void put64(BYTE *p, ULONGLONG v);
BOOL container_build(const struct cpart *parts, DWORD count, DWORD flags, struct container *cp);
void container_free(struct container *cp);
DWORD container_read_all(const BYTE *data, ULONGLONG size, const struct appxpkg_limits *limits, ULONGLONG part_limit,
                         ULONGLONG max_file_size, BOOL *over);

#endif
