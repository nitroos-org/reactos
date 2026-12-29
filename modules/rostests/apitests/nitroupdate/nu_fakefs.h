/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A file system in memory that loses power at a chosen operation, for the update engine's transaction tests.
 *              Two layers: the live view (what the running system sees) and the durable view (what is on the medium).
 *              File DATA becomes durable with flush(file). A create, rename or remove becomes durable only with flush_dir of the
 *              directory it happened in (mkdirs is durable when it returns). After a crash the machine comes back with the
 *              durable view plus ANY subset of the namespace operations that were not flushed (each one independently kept or
 *              lost, so a later operation can survive an earlier one), and each file's unflushed data lost, torn (half),
 *              zero-filled or kept.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#ifndef NU_FAKEFS_H
#define NU_FAKEFS_H

#include "nu_txn.h"

typedef struct ff_ino                   /* a file or directory object; names point at it */
{
    uint8_t *data;
    size_t   len, flushed;
    int      is_dir;
    char     sd[NU_SD_HEXMAX + 2];  /* the rights of the file as the interface hands them out; empty = the rights of a new file */
} ff_ino;

typedef struct ff_ent                   /* a name */
{
    char    *key;           /* lower case path */
    char    *name;          /* path as created */
    size_t   ino;           /* index in the pool */
    int      busy;          /* rename onto it / remove fail with BUSY until the next boot */
} ff_ent;

typedef struct ff_ns { ff_ent *e; size_t n, cap; } ff_ns;

typedef struct ff_op                    /* an unflushed namespace operation */
{
    int     kind;           /* FFO_CREATE, FFO_RENAME, FFO_REMOVE */
    char   *key, *name;     /* the name created, removed, or renamed TO */
    char   *key2;           /* renamed FROM */
    char   *dir, *dir2;     /* lower case directories it belongs to (dir2 only for a rename) */
    size_t  ino;
} ff_op;

typedef struct nufs
{
    ff_ino **pool;
    size_t   npool, cappool;
    ff_ns    live, dur;
    ff_op   *pend;
    size_t   npend, cappend;
    unsigned ops;           /* mutating operations since the last reset */
    unsigned crash_at;      /* crash instead of executing mutating operation number crash_at (1 based); 0 = never */
    int      crashed;
    uint64_t free_bytes;
    unsigned corrupt_write; /* flip a byte of the data of write_new number N (1 based): a disk that returns what it was not given */
    unsigned nwrites;
    unsigned mut_at;        /* before mutating operation number N: replace the file mut_path by mut_data (another program changed it) */
    const char *mut_path;
    const char *mut_data;
    const char *untrusted_dir;  /* dir_trusted answers UNTRUSTED for this directory (exact, case-insensitive) */
    int      untrusted_all; /* ... for every directory (a volume without access control) */
    int      root_missing;  /* dir_trusted answers NOENT for the system directory itself (a backend error) */
    int      damage_block;  /* a cut that loses, tears or zero-fills an append also destroys the bytes of the previous 4 KiB block that were already
                             * flushed (a device that rewrites the whole block or sector when it is appended to) */
    int      no_free_space; /* the free_space method is absent (NULL) */
    int      free_space_error;  /* free_space fails */
    int      space_lie;     /* free_space reports plenty whatever free_bytes is: the volume fills up after the engine looked (free_bytes is still enforced) */
    int      no_block_size; /* the block_size method is absent (NULL) */
    int      block_size_error;  /* block_size fails */
    unsigned block_bytes;   /* what block_size answers; 0 means 512 */
    unsigned mutations;     /* operations that changed something (for "recovery of a clean state writes nothing") */
    unsigned ndirflush;     /* flush_dir calls that happened */
    const char *bad_sd;         /* sd_valid refuses exactly this text */
    const char *sd_fail_path;   /* get_sd and set_sd fail for this path (exact, case-insensitive) */
    const char *hash_fail_path; /* hash fails for this path (exact) */
    unsigned flushdir_fail_at;  /* the flush_dir call number N (counted by ndirflush, 1 based) fails with an error and flushes nothing */
} nufs;

enum { FFO_CREATE = 1, FFO_RENAME, FFO_REMOVE };

/* crash variants: (data rule, namespace rule) */
enum
{
    FF_LOST = 0,        /* unflushed data lost, no unflushed namespace operation kept */
    FF_TORN,            /* data torn, every second unflushed operation kept (1st, 3rd ...) */
    FF_ZERO,            /* data zero-filled, the other half kept (2nd, 4th ...) */
    FF_KEPT,            /* everything kept */
    FF_LOST_NSKEPT,     /* data lost, namespace kept: a rename that survived without its data */
    FF_KEPT_NSLOST,     /* data kept, namespace lost */
    FF_LOST_ODD,
    FF_KEPT_EVEN,
    FF_NVARIANT
};

void nufs_init(nufs *s);
void nufs_free(nufs *s);
void nufs_clone(nufs *dst, const nufs *src);
nu_fs nufs_iface(nufs *s);
void nufs_reboot(nufs *s, int variant);                   /* apply the crash variant, clear busy and crashed */
void nufs_set_busy(nufs *s, const char *path, int busy);
const ff_ino *nufs_find(const nufs *s, const char *path);
int nufs_put(nufs *s, const char *path, const void *data, size_t len);   /* test setup: durable file (parent directories are made) */
void nufs_drop_prefix(nufs *s, const char *prefix);       /* test setup: remove every file below prefix (live and durable) */
int nufs_any_suffix(const nufs *s, const char *suffix, char *found, size_t cap);   /* 1 if a file name ends with suffix */
int nufs_put_sd(nufs *s, const char *path, const char *hex);   /* test setup: give a file rights */
const char *nufs_get_sd(const nufs *s, const char *path);      /* the rights text of a file, or NULL when there is no file */
size_t nufs_npending(const nufs *s);                      /* unflushed namespace operations */

#endif
