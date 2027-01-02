/*
 * PROJECT:     NitroOS update engine (transaction core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Journaled apply of a verified release: staging, backup store, commit, recovery after a power cut,
 *              rollback of the last update, verify and repair, hold. Portable: all file access goes through nu_fs,
 *              so the same code runs against the Windows backend and against a fake file system that loses power
 *              at every operation.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#ifndef NU_TXN_H
#define NU_TXN_H

#include "nu_core.h"

/* ---- file system interface ----
 * Paths are '/' separated, relative to the system directory, and are always names the engine built itself from validated
 * release destinations or from the fixed engine paths below. The backend opens them without following reparse points.
 * File DATA is durable only after flush(file). A create, rename or remove takes effect at once for every program, atomically
 * and in order, but is durable only after flush_dir of the directory it happened in: until then a crash may keep or lose each
 * such operation independently of every other one (a later one can survive an earlier one), and may lose, tear or keep the
 * data that was written and not flushed, including data of a file that was renamed in the meantime. mkdirs is the exception:
 * the directories it made are durable when it returns. The engine calls flush_dir at every place where a later step depends on
 * an earlier create, rename or remove being on the medium. */
enum { NU_FS_OK = 0, NU_FS_NOENT, NU_FS_EXISTS, NU_FS_BUSY, NU_FS_NOSPACE, NU_FS_ERR, NU_FS_CRASH, NU_FS_UNTRUSTED };

typedef struct nu_fs
{
    void *ctx;
    int (*read)(void *ctx, const char *path, uint8_t **data, size_t *len, size_t maxlen);       /* NOENT, or ERR when larger than maxlen */
    int (*write_new)(void *ctx, const char *path, const uint8_t *data, size_t len);             /* exclusive create: EXISTS if present */
    int (*append)(void *ctx, const char *path, const uint8_t *data, size_t len);                /* creates when absent */
    int (*flush)(void *ctx, const char *path);                                                  /* the data (and size) of the file is durable */
    int (*flush_dir)(void *ctx, const char *dir);                                               /* creates, renames and removes in dir are durable; NOENT if no dir */
    int (*rename)(void *ctx, const char *from, const char *to);                                 /* replaces to; BUSY when to is in use. The file that
                                                                                                 * replaces another one has the owner, group and list of the
                                                                                                 * replaced one afterwards; when that cannot be done the rename fails */
    int (*remove)(void *ctx, const char *path);                                                 /* NOENT when absent, BUSY when in use */
    int (*hash)(void *ctx, const char *path, uint8_t out[32], int *exists, uint64_t *size);     /* SHA-256 of the whole file */
    int (*mkdirs)(void *ctx, const char *path);                                                 /* a directory and its parents, idempotent */
    int (*list)(void *ctx, const char *dir, int (*cb)(void *cbctx, const char *name), void *cbctx);   /* names one level down; NOENT if no dir */
    int (*free_space)(void *ctx, uint64_t *bytes);
    /* NU_FS_OK when only administrators (and the system) can create, replace or delete files in the directory, NU_FS_UNTRUSTED when anyone else can
     * ('dir' "" is the system directory), NOENT when it does not exist, another code when the answer cannot be read (treated as untrusted).
     * A volume without access control (FAT) answers UNTRUSTED for every directory: an apply on it is refused. May be NULL. */
    int (*dir_trusted)(void *ctx, const char *dir);
    /* the size in bytes of the unit the medium writes (or rewrites) at once: the physical block of the device the system volume is on. The journal pads
     * every record to 4096 bytes so that a torn write cannot reach an earlier record; that holds only when the unit is not larger. Required: apply
     * refuses when the method is absent, fails, or answers 0, more than 4096 or a size that does not divide 4096. */
    int (*block_size)(void *ctx, uint32_t *bytes);
    /* the owner, group and access list of a file (with the flag that says the list is protected) as lower case hex text of at most NU_SD_HEXMAX
     * characters: NOENT when there is no such file, ERR when it cannot be read or is larger. set_sd gives a file those rights again (ERR when it
     * does not take them). Required for an apply, like dir_trusted: without them the rights of a replaced file cannot be kept or given back. */
    int (*get_sd)(void *ctx, const char *path, char *hex, size_t cap);
    int (*set_sd)(void *ctx, const char *path, const char *hex);
    /* rename for a file that is made again where none is: the file gets exactly the rights in hex BEFORE it is visible under its new name (a stop
     * between the two leaves the file under its old name with the right rights, and a run that goes on does the whole of it again), and it replaces
     * nothing: EXISTS when the name is taken, ERR when the text is not a valid descriptor or the rights cannot be set. Required, like set_sd. */
    int (*rename_sd)(void *ctx, const char *from, const char *to, const char *hex);
    /* 1 when the text is a rights block this backend would give a file (what set_sd and rename_sd accept), 0 otherwise. The engine asks before anything
     * is changed: for the rights it reads at plan time and for every rights text that it reads back from a journal or a record. Required. */
    int (*sd_valid)(void *ctx, const char *hex);
} nu_fs;
#define NU_SD_HEXMAX 2048

/* fixed engine paths (below the system directory) */
#define NU_P_ENGINE     "system32/nitro"
#define NU_P_JOURNAL    "system32/nitro/journal"
#define NU_P_JOURNALOLD "system32/nitro/journal.old"
#define NU_P_JRESERVE   "system32/nitro/journal.reserve"   /* two journal blocks kept free while a transaction runs, so that its ending record always fits */
#define NU_P_INSTALLED  "system32/nitro/installed.json"
#define NU_P_PROGRAM    "system32/nitro-update.exe"    /* the update program: see nu_txn_record_stale */
#define NU_P_HOLD       "system32/nitro/hold.json"
#define NU_P_STATE      "system32/nitro/state.json"       /* last root version, last channel seq, last signature time: never goes back */
#define NU_P_ROOTCACHE  "system32/nitro/rootchain.json"    /* the root files of the last verified chain: a cache, never a root (see nu_rootcache) */
#define NU_P_STATE_BAD  "system32/nitro/state.json.unreadable"
#define NU_P_STORE      "system32/nitro/store"
#define NU_P_OBJECTS    "system32/nitro/store/objects"
#define NU_P_LAST       "system32/nitro/store/last.json"
#define NU_P_PREV       "system32/nitro/store/installed.prev.json"
#define NU_P_REPAIRED   "system32/nitro/store/repaired.json"
#define NU_STAGE_SUFFIX ".nitro-new"

#define NU_TXN_MAX_FILE  NU_MAX_FILE         /* largest file a release may install */
#define NU_TXN_MAX_META  (16u << 20)         /* installed.json, journal and the manifests */

/* The format of what an update leaves on the disk: the journal (its plan record), installed.json, last.json and the record before it. It is written
 * into each and read back. A program leaves a journal or record of another number alone: nothing is finished, undone, rewritten or removed
 * (NU_E_FORMAT). The program that runs before the logon is never replaced by an update, so whatever changes the meaning of these files must take a
 * new number, a wider directory table or another built-in list included. A journal of another number still begins {"k":"PLAN","v": followed by
 * anything but 1 and a comma, so that it is known whatever else changed. The other records stay JSON of at most NU_TXN_MAX_META bytes with a whole
 * number "v" at the top level: the step before the logon finishes nothing beside one it cannot read. A program that hands a system back to an
 * older one leaves the records in the older format. */
#define NU_TXN_FORMAT   1
#define NU_FORMAT_TEXT  "the update records of this system are of another format than this update program reads (a newer program wrote them): they are left as they are"
int nu_txn_format_check(const nu_fs *fs);      /* NU_E_FORMAT, or NU_OK: what is absent or damaged is for the reader of it to say */

/* what the host knows besides the file system */
typedef struct nu_txn_env
{
    nu_fs *fs;
    /* 1 when the file at dest is boot-critical on this machine, 2 when that cannot be decided (see nu_host); may be NULL */
    int (*is_boot_critical)(void *ctx, const char *dest);
    void *boot_ctx;
    /* not 0 when dest belongs to a component that is not installed (see nu_host); may be NULL */
    int (*is_left_out)(void *ctx, const char *dest);
    void *left_ctx;
    /* called with the text of every journal record right after it was flushed (debug port in test runs); may be NULL */
    void (*on_record)(void *ctx, const char *line);
    void *record_ctx;
    /* free space the engine must leave over after staging, in bytes. The free_space method is required: without it, or when it fails, apply
     * refuses with NU_E_NOSPACE (the free space is unknown) */
    uint64_t reserve;
} nu_txn_env;

/* supplies the compressed blob of a release file (from the download cache); the engine verifies it with nu_verify_blob */
typedef struct nu_txn_blobs
{
    int (*get)(void *ctx, const nu_file *f, uint8_t **blob, size_t *len);      /* NU_OK or a code; malloc'ed */
    void *ctx;
} nu_txn_blobs;

enum nu_txn_state { NU_TX_NONE = 0, NU_TX_COMMITTED, NU_TX_ABORTED, NU_TX_ROLLED_BACK, NU_TX_PENDING /* waits for files in use */ };

typedef struct nu_txn_result
{
    int      state;             /* nu_txn_state */
    int      noop;              /* nothing to do: the system already is the release */
    int      set_aside;         /* an unfinished transaction was closed and nothing more of it written: another update program since */
    size_t   nchanged;          /* files written, replaced or removed */
    size_t   nnew, nremoved;
    size_t   nkept;             /* config files left alone: kept, locally changed */
    char   **kept;              /* ... their names */
    size_t   npending;          /* files in use: finished by recovery */
    size_t   nleft;             /* files another program changed after the update touched them (or, for a removal, before it): left as they are */
    size_t   nrepaired;
    size_t   nunrepairable;     /* repair: damaged boot files that an update never writes; offender names the first */
    uint64_t bytes_staged;
    int      gc_skipped;        /* the store was not cleaned (a manifest or the store could not be read): nothing was deleted, nothing is wrong */
    char     offender[200];     /* the file a refusal or failure is about */
} nu_txn_result;
void nu_txn_result_free(nu_txn_result *r);

/* Finishes or undoes whatever a power cut left behind. Safe to run at any time and any number of times; a transaction that waits for
 * files in use is retried. Returns NU_OK when the engine directory is in a clean state (res->state tells what was found), NU_E_PENDING
 * when files are still in use, or an error when the journal or the store is damaged (then nothing further is attempted). */
int nu_txn_recover(const nu_txn_env *env, nu_txn_result *res);
/* Every function that fills a nu_txn_result clears it first: the result passed in must not own allocations (free it with nu_txn_result_free before reuse). */

/* Reads the journal and changes nothing: *needed is 1 when recovery has renames and removals of an already decided transaction to finish (the last
 * record is ARMED, FILESDONE or RBSTART). For the program that runs before the logon. NU_E_JOURNAL when the journal is damaged,
 * NU_E_FORMAT when it is of another format, NU_E_STORE when there is work and a record cannot be read. */
int nu_txn_boot_pending(const nu_txn_env *env, int *needed);

/* Removes the record of unfinished attempts of the step before the logon: done before a new transaction and on a recovery the user asks for.
 * NU_OK when there is none; NU_E_FS when it cannot be removed. */
int nu_txn_forget_boot_attempts(const nu_txn_env *env);

/* Installs the release. Refuses when hold is set (NU_E_HELD), when the previous transaction cannot be finished, on any rule of the plan
 * (boot-critical, directory, config class), and when free space is short. Nothing is changed before the plan is durable in the journal. */
int nu_txn_apply(const nu_txn_env *env, const nu_release *rel, const nu_txn_blobs *blobs, nu_txn_result *res);

/* A verified release that a plan refuses only because this engine cannot do what it asks (nu_txn_engine_cannot: it changes boot-critical files,
 * has a file in a directory no release of this engine may change, or lists registry operations) may still bring a newer update program.
 * nu_txn_engine_offer: *file is the release's program when that holds (another program than the one on the disk, from a newer release than it),
 * NULL otherwise; image_seq is the release number of the running image (0: not stated). Changes nothing.
 * nu_txn_apply_engine installs that one file as a journaled transaction: the installed release number stays, the record gets the new mark and
 * remembers the release the program came from. NU_E_NOTHING when there is no such offer. NU_TX_PENDING when the program is running. */
int nu_txn_engine_cannot(int rc);
int nu_txn_engine_offer(const nu_txn_env *env, const nu_release *rel, int64_t image_seq, const nu_file **file);
int nu_txn_apply_engine(const nu_txn_env *env, const nu_release *rel, int64_t image_seq, const nu_txn_blobs *blobs, nu_txn_result *res);

/* Puts the files of the last committed update back from the store (itself a journaled transaction; running it again redoes the update). Refused with
 * NU_E_STALE_RECORD unless the update program on the disk is the one that update left. */
int nu_txn_rollback(const nu_txn_env *env, nu_txn_result *res);

/* verify: compares every file of the installed release record with the disk. */
typedef struct nu_txn_report
{
    size_t  nfiles, nok;
    size_t  nmissing, nchanged;     /* non-config files */
    size_t  nconfig_changed;        /* config files edited locally: fine, listed */
    char  **bad;                    /* missing or changed non-config files (dest) */
    size_t  nbad;
    char  **config_changed;
    size_t  ncc;
    size_t  nkept;                  /* boot files of this system that are not a release's and are left as they are */
    char  **kept;
    size_t  nk;
    int64_t seq;
    int     only_program;           /* the record holds the update program alone, installed from a newer release: no other file was compared */
} nu_txn_report;
int nu_txn_verify(const nu_txn_env *env, nu_txn_report *rep);
void nu_txn_report_free(nu_txn_report *rep);

/* Puts every missing or changed non-config file back (from the store when it still has the bytes, else from the blob source) as a
 * journaled transaction. rel must be the verified release that the installed record names (same seq). The rollback point is kept. */
int nu_txn_repair(const nu_txn_env *env, const nu_release *rel, const nu_txn_blobs *blobs, nu_txn_result *res);

/* hold: while set, apply refuses; check and verify still work */
int nu_hold_set(const nu_txn_env *env);
int nu_hold_clear(const nu_txn_env *env);
int nu_hold_get(const nu_txn_env *env, int *held);

/* Seq of the release recorded as installed (0 and NU_OK when there is no record). */
int nu_txn_installed_seq(const nu_txn_env *env, int64_t *seq);
/* *stale is 1 when the installed record was written by an earlier installation: the system was installed again and the engine's directory stayed.
 * Such a record counts as none for planning; roll-back, verify and repair refuse it (NU_E_STALE_RECORD). */
int nu_txn_record_stale(const nu_txn_env *env, int *stale);

/* What an apply of this release would do on this system, as an apply plans it (the files on the disk, the boot list and the installed record).
 * The commands that report or prefetch use this and no plan of their own. NU_OK with *plan and *out filled (free them with nu_plan_free and
 * nu_txn_outlook_free), or the refusal an apply would give, the removal of a boot-critical file included; *offender then names the file. */
typedef struct nu_txn_outlook
{
    char   **remove;            /* the recorded files the release no longer has and the apply removes (lower case names) */
    size_t   nremove;
    int      noop;              /* the apply would change nothing and write nothing: no file changes, none goes, the record already is this release */
    char     offender[200];     /* the file a refusal is about when the offender is a removal */
    size_t   nleft_boot;        /* boot files the release no longer has that stay, because they are not what a release put there */
    char     left_boot[200];    /* ... the first */
} nu_txn_outlook;
int nu_txn_plan(const nu_txn_env *env, const nu_release *rel, nu_plan *plan, const char **offender, nu_txn_outlook *out);
void nu_txn_outlook_free(nu_txn_outlook *out);

/* Reads the journal and changes nothing: *unfinished is 1 when a transaction was started and not ended (the last record is not COMMIT, ABORT or
 * RBDONE). The disk then is part way between two releases until nu_txn_recover has run. NU_E_JOURNAL when the journal is damaged. */
int nu_txn_unfinished(const nu_txn_env *env, int *unfinished);

/* Atomic replace of a small file (new name, flush, rename): used for the persisted state. */
int nu_txn_save_file(const nu_txn_env *env, const char *path, const uint8_t *data, size_t len);

/* Removes store objects that no manifest needs any more (see the retention rule in the engine notes). */
int nu_store_gc(const nu_txn_env *env, size_t *removed);        /* NU_OK also when it kept everything because it could not read a manifest */

#endif
