/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The commands of the update program, see nu_cmd.h
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include "nu_win.h"
#include "nu_cmd.h"
#include "nu_fs_win32.h"
#include "nu_lock.h"

#define STATE_MAX   4096
#define ROOTCACHE_FILE_MAX (4u << 20)
#define LOG_CAP     3072
#define NET_TIMEOUT 20000
#define SPACE_RESERVE ((uint64_t)256 << 20)

typedef struct sess
{
    const nu_cmd_cfg *cfg;
    WCHAR       sysdir[MAX_PATH];
    nu_w32fs   *w;
    nu_fs      *fs;
    nu_lock    *lock;
    int         locked;
    nu_sysview *sv;
    nu_txn_env  env;
    nu_state    st;
    nu_net     *net;
    nu_verified ver;
    nu_rootcache rcache;                    /* the persisted root chain, as read (see nu_core.h) */
    int         have_ver;
    nu_plan     plan;
    nu_txn_outlook ol;                      /* ... and the rest of what an apply does: removals, whether it writes a record */
    int         have_plan;
    char      **mir;
    size_t      nmir;
    char        log[LOG_CAP];
    int64_t     record_seq;                 /* the installed record's release, 0 when there is none */
} sess;

static void say(const nu_cmd_cfg *cfg, const char *fmt, ...)
{
    char buf[400];
    va_list ap;

    va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    buf[sizeof(buf) - 1] = 0;
    va_end(ap);
    if (cfg->say)
        cfg->say(cfg->say_ctx, buf);
}

/* the lines of a log, one answer each (a log has one line per mirror and ends in a newline) */
static void say_log(const nu_cmd_cfg *cfg, const char *log)
{
    while (*log)
    {
        const char *nl = strchr(log, '\n');
        size_t n = nl ? (size_t)(nl - log) : strlen(log);

        if (n)
            say(cfg, "%.*s", (int)n, log);
        log += n + (nl ? 1 : 0);
    }
}

static int64_t clock_now(void)
{
    FILETIME ft;
    ULARGE_INTEGER u;

    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (int64_t)(u.QuadPart / 10000000ULL) - 11644473600LL;
}

static void close_session(sess *s)
{
    if (s->have_plan)
    {
        nu_plan_free(&s->plan);
        nu_txn_outlook_free(&s->ol);
    }
    if (s->have_ver)
        nu_verified_free(&s->ver);
    if (s->net)
        nu_net_free(s->net);
    nu_rootcache_free(&s->rcache);
    for (size_t i = 0; i < s->nmir; i++)
        free(s->mir[i]);
    free(s->mir);
    if (s->sv)
        nu_sysview_close(s->sv);
    if (s->lock)
        nu_lock_release(s->lock);
    if (s->w)
        nu_fs_win32_close(s->w);
    memset(s, 0, sizeof(*s));
}

/* create: 1 for a command that writes (the engine directory is made when it is not there), 0 for one that only reads.
 * Returns NU_CMD_OK, or the exit code of the refusal (said already). NU_CMD_OK with s->fs set and s->lock NULL: a read-only command on a system
 * that has no engine directory. */
static int open_session(const nu_cmd_cfg *cfg, int create, sess *s)
{
    int rc, lk;

    memset(s, 0, sizeof(*s));
    s->cfg = cfg;
    if (cfg->sysdir)
        wcsncpy(s->sysdir, cfg->sysdir, MAX_PATH - 1);
    else if (!GetSystemWindowsDirectoryW(s->sysdir, MAX_PATH))
    {
        say(cfg, "refused: no system directory");
        return NU_CMD_FAILED;
    }
    rc = nu_fs_win32_open(s->sysdir, &s->w, &s->fs);
    if (rc)
    {
        say(cfg, "refused: the system directory cannot be opened (%s)", nu_code_name(rc));
        s->w = NULL;
        return NU_CMD_FAILED;
    }
    lk = nu_lock_acquire(s->w, &s->lock, cfg->lock_wait_ms, create);
    if (lk == NU_LOCK_BUSY)
    {
        say(cfg, "another run of the update program is working: try again later");
        close_session(s);
        return NU_CMD_BUSY;
    }
    if (lk == NU_LOCK_ERROR)
    {
        say(cfg, "refused: the engine lock cannot be taken (the engine directory is not trusted or not readable)");
        close_session(s);
        return NU_CMD_FAILED;
    }
    if (nu_txn_format_check(s->fs))         /* every command: nothing is written beside records that another program's format owns */
    {
        say(cfg, "refused: " NU_FORMAT_TEXT);
        close_session(s);
        return NU_CMD_FORMAT;
    }
    memset(&s->env, 0, sizeof(s->env));
    s->env.fs = s->fs;
    s->env.reserve = SPACE_RESERVE;
    /* for the commands that only read as well: what is missing depends on which components are installed (this makes nothing on disk) */
    s->sv = nu_sysview_open(cfg->sysdir ? s->sysdir : NULL);
    if (!s->sv)
    {
        say(cfg, "refused: the installed system cannot be read");
        close_session(s);
        return NU_CMD_FAILED;
    }
    s->env.is_boot_critical = nu_sysview_host(s->sv)->is_boot_critical;
    s->env.boot_ctx = nu_sysview_host(s->sv)->ctx;
    s->env.is_left_out = nu_sysview_host(s->sv)->is_left_out;
    s->env.left_ctx = nu_sysview_host(s->sv)->ctx;
    return NU_CMD_OK;
}

/* a failure of the engine, said with its offender */
static int failed(const nu_cmd_cfg *cfg, const char *what, int rc, const char *offender)
{
    unsigned long status = (unsigned long)nu_fs_win32_last_status();

    if (rc == NU_E_FORMAT)
    {
        say(cfg, "%s: " NU_FORMAT_TEXT, what);
        return NU_CMD_FORMAT;
    }
    if (status)
        say(cfg, "%s: %s%s%s (status 0x%08lx)", what, nu_code_name(rc), offender && offender[0] ? " " : "", offender ? offender : "", status);
    else
        say(cfg, "%s: %s%s%s", what, nu_code_name(rc), offender && offender[0] ? " " : "", offender ? offender : "");
    return NU_CMD_FAILED;
}

static int load_state(sess *s)
{
    uint8_t *d = NULL;
    size_t n = 0;
    int r = s->fs->read(s->fs->ctx, NU_P_STATE, &d, &n, STATE_MAX), rc;

    memset(&s->st, 0, sizeof(s->st));
    if (r == NU_FS_NOENT)
        return NU_OK;                           /* never checked */
    if (r)
        return NU_E_FS;
    rc = nu_state_parse(d, n, &s->st);
    free(d);
    return rc;                                  /* a state that cannot be read is not replaced by an empty one: that would forget the rollback floor */
}

static int save_state(sess *s)
{
    char text[STATE_MAX];
    int rc = nu_state_format(&s->st, text, sizeof(text));

    if (rc)
        return rc;
    return nu_txn_save_file(&s->env, NU_P_STATE, (const uint8_t *)text, strlen(text));
}

/* the persisted root chain: a cache of what the walk read below root/ (never a root of its own: the walk starts from the pinned root every run, and a file that
 * does not walk is ignored). A file that cannot be read as a cache is ignored and said. */
static void load_rootcache(sess *s)
{
    uint8_t *d = NULL;
    size_t n = 0;
    int r = s->fs->read(s->fs->ctx, NU_P_ROOTCACHE, &d, &n, ROOTCACHE_FILE_MAX);

    nu_rootcache_free(&s->rcache);
    if (r == NU_FS_NOENT)
        return;
    if (r || nu_rootcache_parse(d, n, &s->rcache))
        say(s->cfg, "the persisted root file (rootchain.json) cannot be read as one and is ignored");
    free(d);
}

/* after a verified check: what the walk read below root/ is kept, when it differs from what the file holds. A failure to keep it is said and does not fail
 * the check: the file is a cache. */
static void save_rootcache(sess *s)
{
    int used = 0;
    const nu_rootcache *chain = nu_net_rootchain(s->net, &used);
    uint8_t *d = NULL;
    size_t n = 0;
    int rc;

    if (used)
        say(s->cfg, "the mirror does not serve the whole root chain: the persisted one was used (it was walked from the pinned root like a served one)");
    if (!chain->n || nu_rootcache_equal(chain, &s->rcache))
        return;
    rc = nu_rootcache_format(chain, &d, &n);
    if (!rc)
        rc = nu_txn_save_file(&s->env, NU_P_ROOTCACHE, d, n);
    free(d);
    if (rc)
        say(s->cfg, "the root chain cannot be kept: %s", nu_code_name(rc));
}

/* the metadata of the mirrors named by the pinned root, verified; the state moves forward (never back) */
static int remote_check(sess *s, const char *channel, int *exit_code)
{
    const nu_cmd_cfg *cfg = s->cfg;
    size_t used = 0;
    int rc, http;
    int64_t seq = 0;
    nu_state floor;

    if (!channel)
        channel = cfg->channel ? cfg->channel : "stable";

    if (!cfg->root || !cfg->root_len)
    {
        say(cfg, "refused: this build has no pinned root, so there is nothing to trust a mirror with");
        return *exit_code = NU_CMD_FAILED, NU_E_ROOT_VERSION;
    }
    rc = load_state(s);
    if (rc)
    {
        *exit_code = failed(cfg, "the saved state cannot be read", rc, "");
        return rc;
    }
    rc = nu_txn_installed_seq(&s->env, &seq);
    if (rc)
    {
        *exit_code = failed(cfg, "the installed release cannot be read", rc, rc == NU_E_STORE ? NU_P_INSTALLED : "");
        return rc;
    }
    s->record_seq = seq;
    s->st.installed_seq = seq > cfg->image_seq ? seq : cfg->image_seq;
    rc = nu_root_file_mirrors(cfg->root, cfg->root_len, &s->mir, &s->nmir);
    if (rc || !s->nmir)
    {
        say(cfg, "refused: the pinned root names no mirror");
        *exit_code = NU_CMD_FAILED;
        return rc ? rc : NU_E_MISSING;
    }
    http = nu_root_allows_http(cfg->root, cfg->root_len, cfg->test_ids, cfg->ntest_ids);
    load_rootcache(s);
    s->net = nu_net_new((const char *const *)s->mir, s->nmir, http, NET_TIMEOUT);
    if (!s->net)
    {
        *exit_code = failed(cfg, "no memory", NU_E_NOMEM, "");
        return NU_E_NOMEM;
    }
    if (s->rcache.n)
        nu_net_set_rootcache(s->net, &s->rcache);
    floor = s->st;
    if (cfg->image_time && (rc = nu_state_raise(&floor, channel, 0, cfg->image_time)) != 0)
    {
        *exit_code = failed(cfg, "the state cannot hold this channel", rc, "");
        return rc;
    }
    rc = nu_net_check(s->net, cfg->root, cfg->root_len, &floor, channel, cfg->now ? cfg->now : clock_now(), &s->ver, &used, s->log,
                      sizeof(s->log));
    if (rc)
    {
        if (rc == NU_E_BASE_TOO_OLD)
            say(cfg, "this system is older than the newest release needs: install the image of release %lld first", (long long)s->ver.need_base);
        else if (rc == NU_E_ROOT_SPEC || rc == NU_E_CHANNEL_SPEC || rc == NU_E_RELEASE_SPEC)
            say(cfg, "the update information was made for a newer update program: %s", nu_code_name(rc));
        else
            say(cfg, "the mirrors' metadata did not verify: %s", nu_code_name(rc));
        if (s->log[0])
            say_log(cfg, s->log);
        *exit_code = NU_CMD_FAILED;
        return rc;
    }
    s->have_ver = 1;
    if (s->ver.root_version > s->st.last_root_version)
        s->st.last_root_version = s->ver.root_version;
    rc = nu_state_raise(&s->st, channel, s->ver.channel_seq, s->ver.signed_at);
    if (rc)
    {
        *exit_code = failed(cfg, "the state cannot hold this channel", rc, "");
        return rc;
    }
    rc = save_state(s);
    if (rc)
    {
        *exit_code = failed(cfg, "the state cannot be saved", rc, "");
        return rc;
    }
    if (s->log[0] && strstr(s->log, "made again without it"))
        say_log(cfg, s->log);
    save_rootcache(s);
    say(cfg, "release %lld (channel %lld, root %lld) verified by mirror %u", (long long)s->ver.release->seq, (long long)s->ver.channel_seq,
        (long long)s->ver.root_version, (unsigned)used);
    return NU_OK;
}

/* refuses (returns NU_E_PENDING, exit FAILED) while an earlier update is unfinished: the disk is part way between two releases, so a plan, a verify or
 * a repair made now would describe that, not what an apply (which finishes or undoes the old update first) does */
static int refuse_unfinished(sess *s, int *exit_code)
{
    int unfinished = 0;
    int rc = nu_txn_unfinished(&s->env, &unfinished);

    if (rc)
    {
        *exit_code = failed(s->cfg, "the journal of the last update cannot be read", rc, rc == NU_E_JOURNAL ? NU_P_JOURNAL : "");
        return rc;
    }
    if (unfinished)
    {
        say(s->cfg, "refused: an earlier update was not finished; run: nitro-update recover (an apply does it first)");
        *exit_code = NU_CMD_FAILED;
        return NU_E_PENDING;
    }
    return NU_OK;
}

#define STALE_WHY "the record of the last update belongs to an earlier installation, or the update program was damaged or removed"
#define STALE_WAY "an apply works from the files as they are and writes a new record (nitro-update apply)"

/* A record of an earlier update that is older than the image means that the system was installed again from a newer image over it: the record and
 * the files kept for a roll-back describe the older installation, and using them would put older files into this one. Returns NU_E_RELEASE_OLDER and
 * sets exit FAILED in that case. An apply is not refused: it plans from the files on the disk and writes a new record. */
static int refuse_stale_record(sess *s, int *exit_code)
{
    int64_t seq = 0;
    int stale = 0;
    int rc = nu_txn_record_stale(&s->env, &stale);

    if (!rc && stale)
    {
        say(s->cfg, "refused: " STALE_WHY);
        say(s->cfg, STALE_WAY);
        *exit_code = NU_CMD_FAILED;
        return NU_E_STALE_RECORD;
    }
    if (!rc)
        rc = nu_txn_installed_seq(&s->env, &seq);

    if (rc)
    {
        *exit_code = failed(s->cfg, "the installed release cannot be read", rc, rc == NU_E_STORE ? NU_P_INSTALLED : "");
        return rc;
    }
    if (seq && seq < s->cfg->image_seq)
    {
        say(s->cfg, "refused: the record of the last update (release %lld) is older than this system (release %lld): it was installed again since",
            (long long)seq, (long long)s->cfg->image_seq);
        *exit_code = NU_CMD_FAILED;
        return NU_E_RELEASE_OLDER;
    }
    return NU_OK;
}

/* 1 when updates are on hold (an apply refuses with NU_E_HELD); said by check and download so that they do not offer what the apply would refuse */
static int say_hold(sess *s)
{
    int held = 0;

    if (nu_hold_get(&s->env, &held) || !held)
        return 0;
    say(s->cfg, "updates are on hold: an apply is refused until the hold is cleared (nitro-update hold off)");
    return 1;
}

static int make_plan(sess *s, int *exit_code)
{
    const char *offender = NULL;
    int rc = refuse_unfinished(s, exit_code);

    if (rc)
        return rc;
    rc = nu_txn_plan(&s->env, s->ver.release, &s->plan, &offender, &s->ol);
    if (rc)
    {
        *exit_code = failed(s->cfg, "the update cannot be planned", rc, offender);
        return rc;
    }
    s->have_plan = 1;
    say(s->cfg, "%u file(s) of %u differ from the installed ones, %u are as they should be, %u config file(s) kept as edited, %u file(s) to remove",
        (unsigned)s->plan.nchange, (unsigned)s->ver.release->nfiles, (unsigned)s->plan.nsame, (unsigned)s->plan.nkept, (unsigned)s->ol.nremove);
    if (s->plan.nabsent)
        say(s->cfg, "%u boot file(s) of the release are not installed on this system and are left out", (unsigned)s->plan.nabsent);
    for (size_t i = 0; i < s->plan.nabsent && i < 20; i++)
        say(s->cfg, "  left out: %s", s->plan.absent[i]->dest);
    if (s->plan.nleft)
    {
        char names[256] = "";

        for (size_t i = 0; nu_component_id(i) && i < 32; i++)
            if ((s->plan.left_mask & (1u << i)) && strlen(names) + strlen(nu_component_id(i)) + 3 < sizeof(names))
            {
                if (names[0])
                    strcat(names, ", ");
                strcat(names, nu_component_id(i));
            }
        say(s->cfg, "%u file(s) of components that are not installed (%s) are not added", (unsigned)s->plan.nleft, names);
    }
    for (size_t i = 0; i < s->ol.nremove && i < 20; i++)
        say(s->cfg, "  removes: %s", s->ol.remove[i]);
    if (s->ol.nleft_boot)
        say(s->cfg, "%u boot file(s) the release no longer has were changed on this system and stay, the first: %s",
            (unsigned)s->ol.nleft_boot, s->ol.left_boot);
    if (s->plan.nforeign)
        say(s->cfg, "%u boot file(s) of this system are not the release's and are left as they are: this system runs a driver or system file "
            "the release was not tested with", (unsigned)s->plan.nforeign);
    for (size_t i = 0; i < s->plan.nforeign && i < 20; i++)
        say(s->cfg, "  kept: %s", s->plan.foreign[i]->dest);
    return NU_OK;
}

static int fetch_blobs(sess *s, int *exit_code)
{
    for (size_t i = 0; i < s->plan.nchange; i++)
    {
        int rc;

        s->log[0] = 0;
        rc = nu_cache_fetch_blob(s->net, s->plan.change[i], s->fs, NU_CACHE_REL, s->log, sizeof(s->log));
        if (rc)
        {
            *exit_code = failed(s->cfg, "a file cannot be downloaded", rc, s->plan.change[i]->dest);
            if (s->log[0])
                say_log(s->cfg, s->log);
            return rc;
        }
    }
    return NU_OK;
}

static int cache_get(void *ctx, const nu_file *f, uint8_t **blob, size_t *len)
{
    return nu_cache_read_blob(f, ((sess *)ctx)->fs, NU_CACHE_REL, blob, len);
}

static int report_result(sess *s, const char *what, int rc, const nu_txn_result *res)
{
    if (rc == NU_E_PENDING || (rc == NU_OK && res->state == NU_TX_PENDING))
    {
        say(s->cfg, "%s: %u file(s) in use; the rest is finished by a later run (restart the computer; if they stay, run: nitro-update recover, then restart again)", what,
            (unsigned)res->npending);
        return NU_CMD_PENDING;
    }
    if (rc)
        return failed(s->cfg, what, rc, res->offender);
    return NU_CMD_OK;
}

int nu_cmd_need_ntfs(const nu_cmd_cfg *cfg)
{
    WCHAR sysdir[MAX_PATH];
    nu_w32fs *w = NULL;
    nu_fs *fs = NULL;
    char name[64];

    memset(sysdir, 0, sizeof(sysdir));
    if (cfg->sysdir)
        wcsncpy(sysdir, cfg->sysdir, MAX_PATH - 1);
    else if (!GetSystemWindowsDirectoryW(sysdir, MAX_PATH))
        return NU_CMD_OK;
    if (nu_fs_win32_open(sysdir, &w, &fs))
        return NU_CMD_OK;                       /* the command meets the same failure and says it */
    nu_fs_win32_fs_name(w, name, sizeof(name));
    nu_fs_win32_close(w);
    if (!_stricmp(name, "NTFS"))
        return NU_CMD_OK;
    say(cfg, "Updates need a system volume formatted with NTFS; this system uses %s.", name);
    return NU_CMD_NOT_NTFS;
}

#define BOOT_STEP       L"nitro-bootrec"     /* as boot/bootdata/hivenitroupd.inf writes it */
#define BOOT_LIST_BYTES (64u << 10)
#define BOOT_LIST_KEY   L"SYSTEM\\CurrentControlSet\\Control\\Session Manager"

#ifdef NU_TEST_HOOKS
/* the last name is in no list of a system: the gate that keeps test seams out of the programs looks for it (tooling/update/u2/nm-gate.sh) */
const WCHAR *nu_cmd_test_boot_list = L"autocheck autochk *\0nitro-bootrec\0nitro-update-test-seam\0";
const WCHAR *nu_cmd_test_boot_key;
#endif

/* list: strings one after the other, ended by an empty one */
static int list_has_step(const WCHAR *list)
{
    for (; *list; list += wcslen(list) + 1)
        if (!_wcsicmp(list, BOOT_STEP))
            return 1;
    return 0;
}

static int boot_step_state(DWORD *detail)
{
    const WCHAR *key = BOOT_LIST_KEY;
    HKEY k;
    WCHAR *list;
    DWORD type = 0, size = BOOT_LIST_BYTES;
    LONG r;
    int state;

    *detail = 0;
#ifdef NU_TEST_HOOKS
    if (nu_cmd_test_boot_list)
        return list_has_step(nu_cmd_test_boot_list) ? NU_BOOT_STEP_OK : NU_BOOT_STEP_NOT_LISTED;
    if (nu_cmd_test_boot_key)
        key = nu_cmd_test_boot_key;
#endif
    list = calloc(1, BOOT_LIST_BYTES + 2 * sizeof(WCHAR));         /* the two zeros a value may be stored without */
    if (!list)
    {
        *detail = ERROR_NOT_ENOUGH_MEMORY;
        return NU_BOOT_STEP_UNREADABLE;
    }
    r = RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_QUERY_VALUE, &k);
    if (r == ERROR_SUCCESS)
    {
        r = RegQueryValueExW(k, L"BootExecute", NULL, &type, (BYTE *)list, &size);
        RegCloseKey(k);
        if (r == ERROR_FILE_NOT_FOUND)                              /* the key is there and has no such value */
        {
            free(list);
            return NU_BOOT_STEP_NOT_LISTED;
        }
    }
    if (r != ERROR_SUCCESS)
    {
        *detail = (DWORD)r;
        state = NU_BOOT_STEP_UNREADABLE;
    }
    else if ((type == REG_MULTI_SZ || type == REG_SZ) && list_has_step(list))
        state = NU_BOOT_STEP_OK;
    else if (type == REG_MULTI_SZ)
        state = NU_BOOT_STEP_NOT_LISTED;
    else
    {
        *detail = type;
        state = NU_BOOT_STEP_WRONG_TYPE;
    }
    free(list);
    return state;
}

int nu_cmd_boot_step(char *text, size_t cap)
{
    DWORD detail;
    int state = boot_step_state(&detail);

    if (!cap)
        return state;
    text[0] = 0;
    if (state == NU_BOOT_STEP_NOT_LISTED)
        _snprintf(text, cap - 1, "upgrade or repair this system with the installation ISO of this release or a newer one: the step that replaces "
                  "files in use before the logon is not registered (BootExecute has no nitro-bootrec)");
    else if (state == NU_BOOT_STEP_WRONG_TYPE)
        _snprintf(text, cap - 1, "correct the registry value by hand, an upgrade or repair leaves it as it is: it has to be a REG_MULTI_SZ list "
                  "that names nitro-bootrec (BootExecute of the Session Manager has type %lu)", (unsigned long)detail);
    else if (state == NU_BOOT_STEP_UNREADABLE)
        _snprintf(text, cap - 1, "restart the computer and run the command again: the list of programs that run before the logon cannot be read "
                  "(BootExecute, error %lu)", (unsigned long)detail);
    text[cap - 1] = 0;
    return state;
}

static int need_boot_step(const nu_cmd_cfg *cfg)
{
    char text[NU_BOOT_STEP_TEXT];

    if (nu_cmd_boot_step(text, sizeof(text)) == NU_BOOT_STEP_OK)
        return NU_CMD_OK;
    say(cfg, "refused: %s", text);
    return NU_CMD_FAILED;
}

/* the commands that talk to a mirror refuse before anything is made (no lock, no engine directory) when the build has no root */
static int need_root(const nu_cmd_cfg *cfg)
{
    WCHAR sysdir[MAX_PATH];
    nu_w32fs *w = NULL;
    nu_fs *fs = NULL;

    if (cfg->root && cfg->root_len)
        return NU_CMD_OK;
    /* a look at the disk that changes nothing (no lock, nothing made): a persisted root file is said to be ignored, it is never a root */
    if (cfg->sysdir)
        wcsncpy(sysdir, cfg->sysdir, MAX_PATH - 1), sysdir[MAX_PATH - 1] = 0;
    else if (!GetSystemWindowsDirectoryW(sysdir, MAX_PATH))
        sysdir[0] = 0;
    if (sysdir[0] && !nu_fs_win32_open(sysdir, &w, &fs))
    {
        uint8_t h[32];
        int ex = 0;
        uint64_t sz = 0;

        if (fs->hash(fs->ctx, NU_P_ROOTCACHE, h, &ex, &sz) == NU_FS_OK && ex)
            say(cfg, "a persisted root file is present (rootchain.json) and is ignored: this build has no pinned root, and a file on the disk is never a root");
        nu_fs_win32_close(w);
    }
    say(cfg, "refused: this build has no pinned root, so there is nothing to trust a mirror with");
    return NU_CMD_FAILED;
}

/* after a plan that answered nu_txn_engine_cannot: the release's update program when it alone may be installed, else NULL */
static const nu_file *engine_offer(sess *s)
{
    const nu_file *f = NULL;

    if (nu_txn_engine_offer(&s->env, s->ver.release, s->cfg->image_seq, &f))
        return NULL;
    return f;
}

static void say_engine_offer(sess *s, int rc)
{
    if (nu_txn_engine_cannot(rc) && engine_offer(s))
        say(s->cfg, "this release has a newer update program: nitro-update apply installs that one file; then restart the computer and run the command again");
}

/* The record of the installed release is written by the first apply. A system without one is what its image put there: it is the release the mirror
 * offers when that is the image's own number and no file differs from it or is to go. */
static int image_is_release(const sess *s)
{
    return !s->record_seq && !s->plan.nchange && !s->ol.nremove && s->ver.release->seq == s->cfg->image_seq;
}

int nu_cmd_check(const nu_cmd_cfg *cfg, const char *channel)
{
    sess s;
    int ec = NU_CMD_OK, rc;

    if ((ec = nu_cmd_need_ntfs(cfg)) || (ec = need_root(cfg)) || (ec = open_session(cfg, 1, &s)))
        return ec;
    ec = NU_CMD_OK;
    rc = remote_check(&s, channel, &ec);
    if (!rc)
    {
        rc = make_plan(&s, &ec);
        say_engine_offer(&s, rc);
    }
    if (!rc)
    {
        say_hold(&s);
        if (s.ol.noop || image_is_release(&s))
            say(cfg, "this system is up to date: %lld", (long long)s.ver.release->seq);
        else if (!s.plan.nchange && !s.ol.nremove && !s.record_seq)
            say(cfg, "an update is available: %lld (no file changes: applying it only records that this system is that release)", (long long)s.ver.release->seq);
        else
            say(cfg, "an update is available: %lld", (long long)s.ver.release->seq);
    }
    close_session(&s);
    return ec;
}

int nu_cmd_download(const nu_cmd_cfg *cfg, const char *channel)
{
    sess s;
    int ec, rc;

    if ((ec = nu_cmd_need_ntfs(cfg)) || (ec = need_root(cfg)) || (ec = open_session(cfg, 1, &s)))
        return ec;
    ec = NU_CMD_OK;
    rc = remote_check(&s, channel, &ec);
    if (!rc)
    {
        rc = make_plan(&s, &ec);
        say_engine_offer(&s, rc);
    }
    if (!rc)
        rc = fetch_blobs(&s, &ec);
    if (!rc)
    {
        say_hold(&s);
        say(cfg, "%u file(s) are in the cache and verified", (unsigned)s.plan.nchange);
    }
    close_session(&s);
    return ec;
}

/* an apply finishes or undoes an earlier unfinished update before it plans, as the engine does inside nu_txn_apply (the plan then is made on the settled disk) */
static int settle(sess *s, int *exit_code)
{
    nu_txn_result r;
    int unfinished = 0, rc = nu_txn_unfinished(&s->env, &unfinished);

    if (rc)
    {
        *exit_code = failed(s->cfg, "the journal of the last update cannot be read", rc, rc == NU_E_JOURNAL ? NU_P_JOURNAL : "");
        return rc;
    }
    if (!unfinished)
        return NU_OK;
    say(s->cfg, "an earlier update was not finished: finishing or undoing it first");
    memset(&r, 0, sizeof(r));
    rc = nu_txn_recover(&s->env, &r);
    if (!rc && r.set_aside)
        say(s->cfg, "the unfinished update belongs to an earlier installation, or the update program was damaged or removed: set aside, "
            "nothing more of it is written (if the system was not installed again since, install it again)");
    if (rc || r.state == NU_TX_PENDING)
    {
        *exit_code = report_result(s, "the earlier update", rc, &r);
        if (!rc)
            rc = NU_E_PENDING;
    }
    nu_txn_result_free(&r);
    return rc;
}

/* A release that asks what this program cannot do is not installed by it. When it brings a newer update program, that one file is installed
 * alone, so that the newer program can be run on the same release. NU_CMD_ENGINE_UPDATED, or the exit code of the failure. refused: the exit code
 * of the refusal, kept when there is nothing to offer. */
static int engine_first(sess *s, int refused)
{
    const nu_file *f = engine_offer(s);
    nu_txn_blobs blobs;
    nu_txn_result res;
    int ec, rc;

    if (!f)
        return refused;
    say(s->cfg, "this program cannot install release %lld; installing only that release's newer update program, nothing else of it",
        (long long)s->ver.release->seq);
    s->log[0] = 0;
    rc = nu_cache_fetch_blob(s->net, f, s->fs, NU_CACHE_REL, s->log, sizeof(s->log));
    if (rc)
    {
        ec = failed(s->cfg, "a file cannot be downloaded", rc, f->dest);
        if (s->log[0])
            say_log(s->cfg, s->log);
        return ec;
    }
    blobs.get = cache_get;
    blobs.ctx = s;
    memset(&res, 0, sizeof(res));
    nu_sysview_refresh(s->sv);
    rc = nu_txn_apply_engine(&s->env, s->ver.release, s->cfg->image_seq, &blobs, &res);
    ec = report_result(s, "the update program", rc, &res);
    if (!rc && (res.state == NU_TX_PENDING || res.state == NU_TX_COMMITTED))
    {
        say(s->cfg, res.state == NU_TX_PENDING ? "the update engine is not updated yet: restart the computer, then run the command again"
                                               : "the update engine was updated; restart and run the command again");
        ec = NU_CMD_ENGINE_UPDATED;
    }
    nu_txn_result_free(&res);
    return ec;
}

int nu_cmd_apply(const nu_cmd_cfg *cfg, const char *channel)
{
    sess s;
    nu_txn_blobs blobs;
    nu_txn_result res;
    int ec, rc;

    if ((ec = nu_cmd_need_ntfs(cfg)) || (ec = need_root(cfg)) || (ec = need_boot_step(cfg)) || (ec = open_session(cfg, 1, &s)))
        return ec;
    ec = NU_CMD_OK;
    rc = remote_check(&s, channel, &ec);
    if (!rc)
        rc = settle(&s, &ec);
    if (!rc)
    {
        int held = 0;

        rc = nu_hold_get(&s.env, &held);
        if (!rc && held)
        {
            say(cfg, "refused: updates are on hold (nitro-update hold off clears it); nothing was fetched or changed");
            ec = NU_CMD_FAILED;
            rc = NU_E_HELD;
        }
        else if (rc)
            ec = failed(cfg, "the update", rc, "");
    }
    if (!rc)
    {
        rc = make_plan(&s, &ec);
        if (nu_txn_engine_cannot(rc))
            ec = engine_first(&s, ec);
    }
    if (!rc && s.ol.noop)
    {
        say(cfg, "nothing to do: this system is release %lld", (long long)s.ver.release->seq);
        close_session(&s);
        return NU_CMD_OK;
    }
    if (!rc)
        rc = fetch_blobs(&s, &ec);
    if (!rc)
    {
        blobs.get = cache_get;
        blobs.ctx = &s;
        memset(&res, 0, sizeof(res));
        nu_sysview_refresh(s.sv);           /* the download took time: a driver may have been loaded since the plan */
        rc = nu_txn_apply(&s.env, s.ver.release, &blobs, &res);
        ec = report_result(&s, "the update", rc, &res);
        if (!rc && res.state == NU_TX_COMMITTED)
            say(cfg, "updated to release %lld: %u file(s) changed, %u new, %u removed", (long long)s.ver.release->seq, (unsigned)res.nchanged,
                (unsigned)res.nnew, (unsigned)res.nremoved);
        nu_txn_result_free(&res);
    }
    close_session(&s);
    return ec;
}

int nu_cmd_verify(const nu_cmd_cfg *cfg)
{
    sess s;
    nu_txn_report rep;
    int ec, rc;

    if ((ec = open_session(cfg, 0, &s)))
        return ec;
    if (!s.lock)
    {
        say(cfg, "nothing is installed by the update program on this system");
        close_session(&s);
        return NU_CMD_OK;
    }
    memset(&rep, 0, sizeof(rep));
    rc = refuse_unfinished(&s, &ec);
    if (!rc)
        rc = refuse_stale_record(&s, &ec);
    if (rc)
    {
        close_session(&s);
        return ec;
    }
    rc = nu_txn_verify(&s.env, &rep);
    if (rc == NU_E_NOTHING)
    {
        say(cfg, "nothing is installed by the update program on this system");
        ec = NU_CMD_OK;
    }
    else if (rc)
        ec = failed(cfg, "verify", rc, "");
    else
    {
        {
            char kept[48] = "";

            /* the files that are counted in the total but in none of the other numbers are named here, so that the line adds up */
            if (rep.nkept)
                _snprintf(kept, sizeof(kept) - 1, ", %u not checked", (unsigned)rep.nkept);
            say(cfg, "release %lld: %u file(s), %u as recorded, %u missing, %u changed, %u config file(s) edited (allowed)%s", (long long)rep.seq,
                (unsigned)rep.nfiles, (unsigned)rep.nok, (unsigned)rep.nmissing, (unsigned)rep.nchanged, (unsigned)rep.nconfig_changed, kept);
        }
        if (rep.only_program)
            say(cfg, "only the update program is recorded (it was installed from a newer release): no other file of this system was checked");
        for (size_t i = 0; i < rep.nbad && i < 20; i++)
            say(cfg, "  differs: %s", rep.bad[i]);
        if (rep.nkept)
            say(cfg, "%u boot file(s) are not a release's and are left as they are (not checked)", (unsigned)rep.nkept);
        for (size_t i = 0; i < rep.nk && i < 20; i++)
            say(cfg, "  kept: %s", rep.kept[i]);
        ec = rep.nbad ? NU_CMD_FAILED : NU_CMD_OK;
    }
    nu_txn_report_free(&rep);
    close_session(&s);
    return ec;
}

int nu_cmd_repair(const nu_cmd_cfg *cfg, const char *channel)
{
    sess s;
    nu_txn_report rep;
    nu_txn_blobs blobs;
    nu_txn_result res;
    int ec, rc;

    if ((ec = nu_cmd_need_ntfs(cfg)) || (ec = need_root(cfg)) || (ec = need_boot_step(cfg)) || (ec = open_session(cfg, 1, &s)))
        return ec;
    ec = NU_CMD_OK;
    memset(&rep, 0, sizeof(rep));
    rc = refuse_unfinished(&s, &ec);                    /* before any request to a mirror: a refused repair fetches nothing */
    if (!rc)
        rc = refuse_stale_record(&s, &ec);
    if (!rc)
        rc = remote_check(&s, channel, &ec);
    if (!rc && s.ver.release->seq != s.st.installed_seq)
    {
        /* the mirror offers the newest release only; the files of the installed one are put back from the store, and from a mirror only when it
         * serves the same release */
        say(cfg, "refused: the mirror's release is %lld and this system is %lld; the installed release cannot be fetched again (use: nitro-update apply)",
            (long long)s.ver.release->seq, (long long)s.st.installed_seq);
        rc = NU_E_SEQ_MISMATCH;
        ec = NU_CMD_FAILED;
    }
    if (!rc)
    {
        rc = nu_txn_verify(&s.env, &rep);
        if (rc)
            ec = failed(cfg, "verify", rc, "");
    }
    if (!rc && !rep.nbad)
    {
        say(cfg, "nothing to repair");
        nu_txn_report_free(&rep);
        close_session(&s);
        return NU_CMD_OK;
    }
    for (size_t i = 0; !rc && i < rep.nbad; i++)
        for (size_t k = 0; !rc && k < s.ver.release->nfiles; k++)
            if (!_stricmp(s.ver.release->files[k].dest, rep.bad[i]))                /* the record's names are lower case, a release's may not be */
            {
                s.log[0] = 0;
                rc = nu_cache_fetch_blob(s.net, &s.ver.release->files[k], s.fs, NU_CACHE_REL, s.log, sizeof(s.log));
                if (rc)
                    ec = failed(cfg, "a file cannot be downloaded", rc, rep.bad[i]);
            }
    if (!rc)
    {
        blobs.get = cache_get;
        blobs.ctx = &s;
        memset(&res, 0, sizeof(res));
        rc = nu_txn_repair(&s.env, s.ver.release, &blobs, &res);
        ec = report_result(&s, "the repair", rc, &res);
        if (!rc && res.state == NU_TX_COMMITTED)
            say(cfg, "repaired %u file(s)", (unsigned)res.nrepaired);
        if (res.nunrepairable)
        {
            say(cfg, "%u damaged boot file(s) cannot be repaired by the update program (upgrade from the install image): %s first",
                (unsigned)res.nunrepairable, res.offender);
            ec = NU_CMD_FAILED;
        }
        nu_txn_result_free(&res);
    }
    nu_txn_report_free(&rep);
    close_session(&s);
    return ec;
}

int nu_cmd_hold(const nu_cmd_cfg *cfg, int mode)
{
    sess s;
    int ec, rc, held = 0;

    if (mode >= 0 && (ec = nu_cmd_need_ntfs(cfg)))
        return ec;
    if ((ec = open_session(cfg, mode >= 0, &s)))
        return ec;
    if (!s.lock)
    {
        say(cfg, "hold: not set (no engine directory)");
        close_session(&s);
        return NU_CMD_OK;
    }
    if (mode == 1)
        rc = nu_hold_set(&s.env);
    else if (mode == 0)
        rc = nu_hold_clear(&s.env);
    else
        rc = NU_OK;
    if (!rc)
        rc = nu_hold_get(&s.env, &held);
    if (rc)
        ec = failed(cfg, "hold", rc, "");
    else
    {
        say(cfg, "hold: %s", held ? "set (updates are refused until it is cleared)" : "not set");
        ec = NU_CMD_OK;
    }
    close_session(&s);
    return ec;
}

int nu_cmd_rollback(const nu_cmd_cfg *cfg)
{
    sess s;
    nu_txn_result res;
    int ec, rc;

    if ((ec = nu_cmd_need_ntfs(cfg)) || (ec = need_boot_step(cfg)) || (ec = open_session(cfg, 1, &s)))
        return ec;
    memset(&res, 0, sizeof(res));
    ec = NU_CMD_OK;
    /* an unfinished update first: while it waits, the record is that of the release before it and says nothing about this installation */
    if (settle(&s, &ec) || refuse_stale_record(&s, &ec))
    {
        close_session(&s);
        return ec;
    }
    rc = nu_txn_rollback(&s.env, &res);
    if (rc == NU_E_NOTHING)
    {
        say(cfg, "refused: there is nothing to roll back (no update was installed by this program, or the last one installed only the update program)");
        ec = NU_CMD_FAILED;
    }
    else
    {
        ec = report_result(&s, "the roll-back", rc, &res);
        if (rc == NU_E_STALE_RECORD)
        {
            say(cfg, STALE_WHY);
            say(cfg, STALE_WAY);
        }
    }
    if (!rc && ec == NU_CMD_OK)
        say(cfg, "rolled back: the files of the last update are back as they were");
    nu_txn_result_free(&res);
    close_session(&s);
    return ec;
}

/* 1 when this process holds the Administrators group enabled in its token (an administrator who is elevated, or the system) */
static int is_elevated_admin(void)
{
    SID_IDENTIFIER_AUTHORITY nt = { { 0, 0, 0, 0, 0, 5 } };
    PSID sid = NULL;
    BOOL member = FALSE;

    if (!AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &sid))
        return 0;
    if (!CheckTokenMembership(NULL, sid, &member))
        member = FALSE;
    FreeSid(sid);
    return member != FALSE;
}

/* the first name for the put-aside copy that is free: state.json.unreadable, then .1 to .8. 0 and out set when one is free, 1 when all nine are taken,
 * -1 when it cannot be told. */
static int aside_name(sess *s, char *out, size_t cap)
{
    for (int i = 0; i < 9; i++)
    {
        uint8_t h[32];
        int ex = 0;
        uint64_t sz = 0;

        if (i)
            snprintf(out, cap, "%s.%d", NU_P_STATE_BAD, i);
        else
            snprintf(out, cap, "%s", NU_P_STATE_BAD);
        if (s->fs->hash(s->fs->ctx, out, h, &ex, &sz) != NU_FS_OK)
            return -1;
        if (!ex)
            return 0;
    }
    return 1;
}

/* The way out of a saved state that cannot be read (every command that talks to a mirror stops on it, so that the rollback floors are never forgotten by
 * accident): an elevated administrator asks for it by name. The file is put aside, never deleted (an earlier copy is never replaced: the copies are numbered), and only when it cannot be read; a state that reads
 * is left alone. A new state is written at once with the installed release taken from the installed record, so the next check still refuses a release
 * older than the one that is installed. What is forgotten is the floor of each channel (its last sequence and signature time) and the floor of the root version (it cannot be read from the damaged file). */
int nu_cmd_forget_state(const nu_cmd_cfg *cfg)
{
    sess s;
    uint8_t *d = NULL;
    size_t n = 0;
    int ec, r, rc = NU_E_BAD_JSON;
    int64_t seq = 0;
    nu_state st;
    char aside[80];

    if ((ec = nu_cmd_need_ntfs(cfg)))
        return ec;
    if (!is_elevated_admin())
    {
        say(cfg, "refused: this needs an elevated administrator");
        return NU_CMD_FAILED;
    }
    if ((ec = open_session(cfg, 1, &s)))
        return ec;
    r = s.fs->read(s.fs->ctx, NU_P_STATE, &d, &n, STATE_MAX);
    if (r == NU_FS_NOENT)
    {
        say(cfg, "forget-state: there is no saved state; nothing was changed");
        ec = NU_CMD_OK;
    }
    else
    {
        int proof = 0;                                  /* the file is unreadable as a state: it was read whole and does not parse, or it is larger than the limit */

        if (r == NU_FS_OK)
        {
            rc = nu_state_parse(d, n, &st);
            free(d);
            proof = rc != NU_OK && rc != NU_E_NOMEM;   /* only a parse that fails on the content is proof: a lack of memory is not */
        }
        else if (r == NU_FS_ERR)
        {
            /* the read says "error" for a file that is too large and also for an I/O error, a lock held by another program, a refused access and
             * a lack of memory: only the size, asked on its own, tells the first from the others */
            uint8_t h[32];
            int ex = 0;
            uint64_t sz = 0;

            proof = s.fs->hash(s.fs->ctx, NU_P_STATE, h, &ex, &sz) == NU_FS_OK && ex && sz > STATE_MAX;
        }
        if (r == NU_FS_OK && rc == NU_OK)
        {
            say(cfg, "refused: the saved state can be read, so its rollback floors are kept; nothing was changed");
            ec = NU_CMD_FAILED;
        }
        else if (!proof)
        {
            say(cfg, "refused: the saved state could not be read, but not because it is damaged (it may be in use, or the disk may have failed): nothing was changed");
            ec = NU_CMD_FAILED;
        }
        else if ((rc = nu_txn_installed_seq(&s.env, &seq)) != NU_OK)
            ec = failed(cfg, "forget-state: the installed release cannot be read, so nothing is changed", rc, "");
        else
        {
            r = aside_name(&s, aside, sizeof(aside));
            if (r)
            {
                say(cfg, r > 0 ? "refused: nine copies of earlier unreadable states are still in the engine directory (state.json.unreadable*): remove them first; nothing was changed"
                               : "refused: the name for the copy could not be checked; nothing was changed");
                close_session(&s);
                return NU_CMD_FAILED;
            }
            r = s.fs->rename(s.fs->ctx, NU_P_STATE, aside);
            if (r == NU_FS_OK)
                r = s.fs->flush_dir(s.fs->ctx, NU_P_ENGINE);
            memset(&s.st, 0, sizeof(s.st));
            s.st.installed_seq = seq;
            if (r == NU_FS_OK && save_state(&s) != NU_OK)
                r = NU_FS_ERR;
            if (r)
                ec = failed(cfg, "forget-state", NU_E_FS, "");
            else
            {
                say(cfg, "forget-state: the unreadable state was put aside as %s in the engine directory", aside + strlen("system32/nitro/"));
                say(cfg, "warning: the floor of every channel and the floor of the root version are forgotten (the root version cannot be read from the damaged file)");
                say(cfg, "the next check accepts older metadata of a channel, and an older root of the chain, if it is validly signed and not expired; the root built into this program and the chain of roots from it are still checked");
                say(cfg, "a release older than %lld (the installed one) is still refused", (long long)seq);
                ec = NU_CMD_OK;
            }
        }
    }
    close_session(&s);
    return ec;
}
