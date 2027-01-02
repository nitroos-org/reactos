/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The commands of the update program (check, download, apply, verify, repair, hold, rollback) as functions of a configuration, so
 *              that the program and the tests run the same code. Nothing here knows where its root comes from.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#ifndef NU_CMD_H
#define NU_CMD_H

#include <windef.h>
#include "nu_core.h"

/* exit codes of a command */
enum { NU_CMD_OK = 0, NU_CMD_PENDING = 10, NU_CMD_FAILED = 11, NU_CMD_BUSY = 12, NU_CMD_FORMAT = 14, NU_CMD_NOT_NTFS = 15 };

/* apply: the release cannot be installed by this program; only its newer update program was (restart and run the command again) */
enum { NU_CMD_ENGINE_UPDATED = 16 };

typedef struct nu_cmd_cfg
{
    const uint8_t *root;                /* the pinned root file; NULL when the build has none: the commands that need one refuse */
    size_t         root_len;
    int64_t        image_seq;           /* the release number of the image this program is part of (0: not stated): no release older than it is
                                         * ever installed, with or without a record of an earlier update */
    const char    *channel;             /* the channel the image was built for; NULL: "stable" */
    int64_t        image_time;          /* when the image was built, seconds since 1970 (0: not stated): channel metadata signed before it is older
                                         * than the image and is refused, on a system that has kept no signing time yet too */
    const WCHAR   *sysdir;              /* NULL: the system directory of this machine */
    const char *const *test_ids;        /* key ids of test material (the installed program passes none, so plain http is never allowed) */
    size_t         ntest_ids;
    int64_t        now;                 /* seconds since 1970; 0 = the clock */
    DWORD          lock_wait_ms;        /* how long to wait for another run (0: do not wait) */
    void         (*say)(void *ctx, const char *line);
    void          *say_ctx;
} nu_cmd_cfg;

/* Updates need a system volume formatted with NTFS: the engine trusts its directory by its access lists, as NTFS keeps them. Every command that changes
 * the system asks this first (before the lock, a download or a write): NU_CMD_OK, or NU_CMD_NOT_NTFS with the one line said. The commands below ask it
 * themselves. */
int nu_cmd_need_ntfs(const nu_cmd_cfg *cfg);

/* The step that runs before the logon replaces the files that are in use while the system runs. Without it in the session manager's BootExecute list
 * they would stay as they are for good, beside the new ones: apply (and so the installation of a newer update program alone), repair and rollback
 * refuse before they make or write anything. Read only. NU_BOOT_STEP_OK: the list of this system names the step. Else text says what to do and why,
 * without a full stop: the list does not name it; or it does not and is not a list of strings, which an upgrade or a repair leaves as it is; or it
 * cannot be read (no memory, no access, longer than any list of this system). */
enum { NU_BOOT_STEP_OK = 0, NU_BOOT_STEP_NOT_LISTED, NU_BOOT_STEP_WRONG_TYPE, NU_BOOT_STEP_UNREADABLE };
#define NU_BOOT_STEP_TEXT 320
int nu_cmd_boot_step(char *text, size_t cap);
#ifdef NU_TEST_HOOKS
extern const WCHAR *nu_cmd_test_boot_list;  /* a list as BootExecute holds it (names, each ended by a zero, then one more); NULL: the registry is read */
extern const WCHAR *nu_cmd_test_boot_key;   /* the key below HKEY_LOCAL_MACHINE that is read then; NULL: the session manager's */
#endif

/* channel NULL: the channel of the image (cfg->channel) */
int nu_cmd_check(const nu_cmd_cfg *cfg, const char *channel);       /* verifies the mirror's metadata, says what would change, writes only the state */
int nu_cmd_download(const nu_cmd_cfg *cfg, const char *channel);    /* check, then the blobs of the changed files into the cache */
int nu_cmd_apply(const nu_cmd_cfg *cfg, const char *channel);       /* check, download, apply */
int nu_cmd_verify(const nu_cmd_cfg *cfg);                           /* the installed files against the installed record; changes nothing */
int nu_cmd_repair(const nu_cmd_cfg *cfg, const char *channel);      /* puts back missing or changed files of the installed release */
int nu_cmd_hold(const nu_cmd_cfg *cfg, int mode);                   /* mode 1 set, 0 clear, -1 say which */
int nu_cmd_rollback(const nu_cmd_cfg *cfg);
int nu_cmd_forget_state(const nu_cmd_cfg *cfg);                     /* an administrator's way out of a saved state that cannot be read: puts it aside */

#endif
