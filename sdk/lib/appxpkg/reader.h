/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Reader of app packages: what the deployment's part of the library (deploy.c) uses of the container
 *              and XML reader (appxpkg.c). Private to the library.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The library is two objects so that the signature handler, which calls only the reader, links only the reader:
 * appxpkg.c (container, parts, digests, XML reader, block map) and deploy.c (names, paths, file table, manifest).
 */

#ifndef APPXPKG_READER_H
#define APPXPKG_READER_H

#define MAX_BLOCK_MAP_SIZE  (16 * 1024 * 1024)
#define BLOCK_SIZE          65536
#define MAX_XML_DEPTH       16
#define MAX_ATTRIBUTES      16

/* the manifest's limits (deeper and with more attributes than a block map; its walk has its memory allocated) */
#define XML_DEPTH_CAP       32
#define XML_ATTRIBUTES_CAP  64

/* (pointers first: no padding on 64-bit, the walker keeps 16 of these on the signature check's stack) */
struct xml_attr
{
    const char *name;
    char *value;
    /* set by xml_namespaces: the attribute's namespace (NULL: none, also for declarations) */
    const char *uri;
    DWORD name_len;
    DWORD value_len;
    DWORD uri_len;
};

/* where the local name of an attribute with a namespace starts in its name (after the one ':'); 0 without one */
static __inline DWORD xml_attr_local(const struct xml_attr *a)
{
    const char *colon = a->uri ? memchr(a->name, ':', a->name_len) : NULL;

    return colon ? (DWORD)(colon - a->name) + 1 : 0;
}

struct buffer_sink
{
    BYTE *data;
    DWORD len, cap;
};

/* The block map's root, and the File and Block elements of the manifest */
struct map_state
{
    const struct entry *target;
    const char *target_name;
    ALG_ID alg;
    DWORD hash_len, found, blocks, blocks_expected;
    BOOL in_target;
    BYTE *hashes;
};

static const char block_map_ns[] = "http://schemas.microsoft.com/appx/2010/blockmap";

/* The events of the walker. START: a start tag at DEPTH (0: the root), URI its namespace (NULL or empty: none),
 * LOCAL its name without the prefix; EMPTY: the tag is also its end, END follows at once. DEPTH goes up to
 * MAX_DEPTH itself: a start tag there is reported, then the walk refuses it unless it is empty (as the signature
 * check always did), so a handler that keeps a value per depth needs MAX_DEPTH + 1 of them. END: the end of the
 * element at DEPTH. TEXT: character data of the element at DEPTH, references replaced and line ends made line feeds,
 * in pieces (comments and processing instructions split it); without TEXT, only white space may appear between
 * tags. */
struct xml_handler
{
    DWORD max_depth, max_attributes;
    BOOL (*start)(void *context, int depth, const char *uri, DWORD uri_len, const char *local, DWORD local_len,
                  const struct xml_attr *attrs, DWORD count, BOOL empty);
    BOOL (*end)(void *context, int depth);
    BOOL (*text)(void *context, int depth, const char *text, DWORD len);
};

/* Namespace declarations in scope (pointers first: no padding on 64-bit, 272 of these are on the stack) */
struct xml_ns
{
    const char *prefix;
    const char *uri;    /* NULL or empty: no namespace */
    DWORD prefix_len;
    DWORD uri_len;
};

/* declarations in scope at most: for a block map, all it can make within its limits; for a manifest, 512 */
#define MAX_XML_NS ((MAX_XML_DEPTH + 1) * MAX_ATTRIBUTES)
#define MANIFEST_XML_NS 512

/* An element the walker has open: its qualified name (measured again at its end tag) and the declarations in scope
 * before it */
struct xml_level
{
    const char *name;
    DWORD ns_count;
};

/* The walker's memory, given by its caller: LEVELS for the handler's max_depth, ATTRS for its max_attributes, NS for
 * MAX_NS declarations in scope. A block map's walk keeps them on the stack, of the sizes the signature check always
 * had; a manifest's walk (twice as deep, four times the attributes) allocates them. */
struct xml_work
{
    struct xml_level *levels;
    struct xml_attr *attrs;
    struct xml_ns *ns;
    DWORD max_ns;
};

BOOL appxpkg_xml_space(char c);
const struct xml_attr *appxpkg_xml_find(const struct xml_attr *attrs, DWORD count, const char *name);
BOOL appxpkg_xml_local_name_is(const char *local, DWORD len, const char *name);
BOOL appxpkg_parse_number(const struct xml_attr *a, ULONGLONG *out);
BOOL appxpkg_base64_decode(const struct xml_attr *a, BYTE *out, DWORD len);
BOOL appxpkg_buffer_sink(void *context, const BYTE *data, DWORD len);
BOOL appxpkg_map_start(void *context, int depth, const char *uri, DWORD uri_len, const char *local, DWORD local_len,
                       const struct xml_attr *attrs, DWORD count, BOOL empty);
BOOL appxpkg_map_end(void *context, int depth);
BOOL appxpkg_xml_walk(const struct xml_handler *h, const struct xml_work *w, void *context, char *data, DWORD len);
/* a block map's walk with H (the block map's limits), its memory on the stack */
BOOL appxpkg_walk_block_map(const struct xml_handler *h, void *context, char *data, DWORD len);

#endif /* APPXPKG_READER_H */
