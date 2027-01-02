/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Transaction tests of the update engine against the fake file system that loses power at every operation.
 *              Included by the apitest and by the host runner; the includer defines NUT_CHECK(cond, ...).
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nu_core.h"
#include "nu_txn.h"
#include "nu_fakefs.h"
#include "nu_trel.h"
#include "nu_watch.h"

/* ---- a machine ---- */
typedef struct world
{
    nufs    fs;
    nu_fs   iface;
    nu_txn_env env;
    char    boot[64];                /* the file this machine says is boot-critical ("" = none) */
    int     boot_unknown;            /* this machine cannot say: its driver list is unreadable */
    unsigned records;
} world;

static int w_boot(void *ctx, const char *dest)
{
    const world *w = ctx;
    if (w->boot_unknown)
        return 2;
    return w->boot[0] && !strcmp(w->boot, dest);
}

static void w_rec(void *ctx, const char *line)
{
    (void)line;
    ((world *)ctx)->records++;
}

static void w_bind(world *w)
{
    w->iface = nufs_iface(&w->fs);
    memset(&w->env, 0, sizeof(w->env));
    w->env.fs = &w->iface;
    w->env.is_boot_critical = w_boot;
    w->env.boot_ctx = w;
    w->env.on_record = w_rec;
    w->env.record_ctx = w;
}

static void w_init(world *w)
{
    memset(w, 0, sizeof(*w));
    nufs_init(&w->fs);
    w->fs.damage_block = 1;                  /* every cut also destroys the flushed bytes of the block an append started in */
    w_bind(w);
    w->iface.mkdirs(w->iface.ctx, "system32/drivers/etc");
    w->iface.mkdirs(w->iface.ctx, "bin");
    w->fs.ops = 0;
}

static void w_clone(world *d, const world *s)
{
    *d = *s;
    nufs_clone(&d->fs, &s->fs);
    w_bind(d);
}

static void w_free(world *w) { nufs_free(&w->fs); }

static int matches(const nufs *fs, const expect *e, size_t n)
{
    int good = 1;
    for (size_t i = 0; i < n; i++)
    {
        const ff_ino *f = nufs_find(fs, e[i].dest);
        if (!e[i].content)
            good &= (f == NULL);
        else
            good &= (f && !f->is_dir && f->len == strlen(e[i].content) && !memcmp(f->data, e[i].content, f->len));
    }
    return good;
}

/* machine after release 1, with the hosts file edited by its user */
static void make_s1(world *w, trel *r1)
{
    nu_txn_result res;
    nu_txn_blobs b;
    int rc;

    w_init(w);
    build_r1(r1);
    b.get = blob_get; b.ctx = r1;
    rc = nu_txn_apply(&w->env, &r1->rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.state == NU_TX_COMMITTED && res.nnew == 6, "first install of release 1: %s state %d new %u\n", nu_code_name(rc), res.state, (unsigned)res.nnew);
    nu_txn_result_free(&res);
    nufs_put(&w->fs, "system32/drivers/etc/hosts", HOSTS_USER, strlen(HOSTS_USER));
    w->fs.ops = 0;
}

static int installed_seq(world *w)
{
    int64_t s = -1;
    nu_txn_installed_seq(&w->env, &s);
    return (int)s;
}

static int any_stage_file(world *w)
{
    return nufs_any_suffix(&w->fs, NU_STAGE_SUFFIX, NULL, 0);
}

static void journal_last_kind(world *w, char *out, size_t cap);

/* store objects count */
static size_t objs_cb_n;
static int objs_cb(void *c, const char *name) { (void)c; (void)name; objs_cb_n++; return 0; }
static size_t store_objects(world *w)
{
    char dir[160];
    size_t total = 0;
    for (int i = 0; i < 256; i++)
    {
        snprintf(dir, sizeof(dir), NU_P_OBJECTS "/%02x", i);
        objs_cb_n = 0;
        w->iface.list(w->iface.ctx, dir, objs_cb, NULL);
        total += objs_cb_n;
    }
    return total;
}

/* ---- rows ---- */
static void t_basic(void)
{
    world w, s1;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    int rc;

    make_s1(&s1, &r1);
    NUT_CHECK(matches(&s1.fs, X_OLD, NX) && installed_seq(&s1) == 1, "state after release 1 and a local hosts edit\n");
    NUT_CHECK(store_objects(&s1) == 0, "a first install stores no old bytes (%u)\n", (unsigned)store_objects(&s1));

    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    w_clone(&w, &s1);
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.state == NU_TX_COMMITTED, "apply release 2: %s state %d\n", nu_code_name(rc), res.state);
    NUT_CHECK(matches(&w.fs, X_NEW, NX), "release 2 files\n");
    NUT_CHECK(res.nkept == 1 && res.kept && !strcmp(res.kept[0], "system32/drivers/etc/hosts"), "the edited hosts file is reported kept\n");
    NUT_CHECK(res.nnew == 1 && res.nremoved == 1 && res.nchanged == 5, "counts: new %u removed %u changed %u\n", (unsigned)res.nnew, (unsigned)res.nremoved, (unsigned)res.nchanged);
    NUT_CHECK(installed_seq(&w) == 2 && !any_stage_file(&w), "installed record and no staging leftovers\n");
    NUT_CHECK(store_objects(&w) == 4, "the store holds the old bytes of a, b, win.ini and old.dll only: %u objects\n", (unsigned)store_objects(&w));
    NUT_CHECK(w.records >= 6, "journal records announced: %u\n", w.records);
    nu_txn_result_free(&res);

    /* again: nothing to do */
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.noop && w.fs.mutations == 0, "second run is a no-op that writes nothing (mutations %u)\n", w.fs.mutations);
    nu_txn_result_free(&res);

    /* rollback and redo */
    rc = nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_OK && res.state == NU_TX_COMMITTED && matches(&w.fs, X_OLD, NX) && installed_seq(&w) == 1, "rollback restores release 1: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    NUT_CHECK(store_objects(&w) == 4, "after rollback the store holds the files of the undone update: %u\n", (unsigned)store_objects(&w));
    rc = nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_OK && matches(&w.fs, X_NEW, NX) && installed_seq(&w) == 2, "rolling back the rollback redoes the update: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    r2.blob_gets = 0;
    rc = nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_OK && matches(&w.fs, X_OLD, NX) && r2.blob_gets == 0, "rollback never downloads\n");
    nu_txn_result_free(&res);
    w_free(&w);

    /* nothing to roll back on a fresh install */
    w_init(&w);
    rc = nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_E_NOTHING, "rollback with no update: %s\n", nu_code_name(rc));
    w_free(&w);

    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

static void t_refusals(void)
{
    world w, s1;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    int rc, held = 0;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;

    w_clone(&w, &s1);
    rc = nu_hold_set(&w.env);
    NUT_CHECK(rc == NU_OK && nu_hold_get(&w.env, &held) == NU_OK && held, "hold set\n");
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_HELD && matches(&w.fs, X_OLD, NX) && !any_stage_file(&w), "apply refuses while held: %s\n", nu_code_name(rc));
    nu_hold_clear(&w.env);
    NUT_CHECK(nu_hold_get(&w.env, &held) == NU_OK && !held, "hold cleared\n");
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && matches(&w.fs, X_NEW, NX), "apply after hold clear\n");
    nu_txn_result_free(&res);
    w_free(&w);

    w_clone(&w, &s1);
    strcpy(w.boot, "system32/b.dll");                    /* the machine says b.dll is a boot driver */
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_BOOT_CRITICAL && matches(&w.fs, X_OLD, NX) && !any_stage_file(&w) && w.fs.mutations == 0,
              "a changed boot-start image refuses the release, nothing written: %s\n", nu_code_name(rc));
    NUT_CHECK(!strcmp(res.offender, "system32/b.dll"), "offender named: %s\n", res.offender);
    w_free(&w);

    /* a directory that other users can write in: the whole update is refused before anything is written */
    {
        static const char *const dirs[] = { "system32", "bin", "", "system32/nitro" };
        for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
        {
            w_clone(&w, &s1);
            w.fs.untrusted_dir = dirs[i];
            w.fs.mutations = 0;
            rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
            NUT_CHECK(rc == NU_E_DIR_REFUSED && w.fs.mutations == 0 && matches(&w.fs, X_OLD, NX), "directory '%s' writable by others: refused, nothing written (%s)\n", dirs[i], nu_code_name(rc));
            w_free(&w);
        }
        /* a directory that does not exist yet is judged by its nearest existing ancestor */
        w_clone(&w, &s1);
        w.fs.untrusted_dir = "bin";
        strcpy(r2.dest[4], "bin/newdir/new.dll");
        rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
        NUT_CHECK(rc == NU_E_DIR_REFUSED, "new directory below an untrusted one: %s\n", nu_code_name(rc));
        w_free(&w);
        strcpy(r2.dest[4], "bin/new.dll");
    }

    w_clone(&w, &s1);
    w.fs.free_bytes = 100;                              /* disk full */
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_NOSPACE && matches(&w.fs, X_OLD, NX) && !any_stage_file(&w), "not enough space: refused before anything is written: %s\n", nu_code_name(rc));
    w_free(&w);

    /* space runs out while staging (the file system lies about free space) */
    w_clone(&w, &s1);
    w.fs.free_bytes = ~(uint64_t)0;
    {
        nufs probe;
        (void)probe;
    }
    w.fs.free_bytes = 5000;                              /* enough for the up-front check, then it runs out */
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK || rc == NU_E_NOSPACE, "small disk: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);

    /* the volume fills up right after the plan was written (the room kept for the ending record is all that is left): the update is undone and the
     * journal ends, so that nothing stays "unfinished" */
    w_clone(&w, &s1);
    w.fs.space_lie = 1;
    w.fs.free_bytes = 2 * 4096 + 4096;                   /* the kept room, and one journal block for PLAN: no byte for a staged file */
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    {
        char kind[16];
        uint8_t *rd = NULL;
        size_t rn = 0;
        int unfinished = 1;

        journal_last_kind(&w, kind, sizeof(kind));
        NUT_CHECK(rc == NU_E_NOSPACE && !strcmp(kind, "ABORT") && matches(&w.fs, X_OLD, NX) && !any_stage_file(&w),
                  "no room for the first staged file: undone, the journal ends with ABORT (%s, last record '%s')\n", nu_code_name(rc), kind);
        NUT_CHECK(nu_txn_unfinished(&w.env, &unfinished) == NU_OK && !unfinished, "nothing is left unfinished\n");
        NUT_CHECK(w.iface.read(w.iface.ctx, NU_P_JRESERVE, &rd, &rn, 1u << 20) == NU_FS_NOENT, "the kept room is given back\n");
        free(rd);
    }
    w.fs.space_lie = 0;
    w.fs.free_bytes = ~(uint64_t)0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && matches(&w.fs, X_NEW, NX), "the same update works when the room is there: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);
    /* a volume with no room for even the kept room and PLAN: refused before the journal is touched */
    w_clone(&w, &s1);
    w.fs.space_lie = 1;
    w.fs.free_bytes = 4096;
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    {
        uint8_t *rd = NULL;
        size_t rn = 0;
        NUT_CHECK(rc == NU_E_NOSPACE && matches(&w.fs, X_OLD, NX) && !any_stage_file(&w) &&
                  w.iface.read(w.iface.ctx, NU_P_JRESERVE, &rd, &rn, 1u << 20) == NU_FS_NOENT,
                  "4 KB left: refused, no journal record, no room file left behind (%s)\n", nu_code_name(rc));
        free(rd);
    }
    w_free(&w);

    /* a boot-critical config class: refused */
    w_clone(&w, &s1);
    r2.files[2].is_config = 1;
    strcpy(w.boot, "system32/drivers/etc/hosts");
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_CONFIG_CLASS && matches(&w.fs, X_OLD, NX), "config class on a boot-start image: %s\n", nu_code_name(rc));
    w_free(&w);

    /* a blob that does not match its signed hash: the file is never installed, the update is undone */
    w_clone(&w, &s1);
    r2.gz[1][r2.gzlen[1] / 2] ^= 0x55;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_BLOB_HASH && matches(&w.fs, X_OLD, NX) && !any_stage_file(&w) && installed_seq(&w) == 1,
              "a damaged blob stops the update with nothing changed: %s\n", nu_code_name(rc));
    r2.gz[1][r2.gzlen[1] / 2] ^= 0x55;
    NUT_CHECK(!strcmp(res.offender, "system32/b.dll"), "offender: %s\n", res.offender);
    w_free(&w);

    /* a file changed between plan and backup would be a race: simulate by a changed old file noticed at backup */
    trel_free(&r2);

    /* no installed record: the first update of a system compares with nothing: an existing config file is kept */
    w_init(&w);
    nufs_put(&w.fs, "win.ini", "something else", 14);
    nufs_put(&w.fs, "system32/a.dll", "other a", 7);
    build_r2(&r2);
    b.ctx = &r2;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.nkept == 1 && nufs_find(&w.fs, "win.ini")->len == 14, "no installed record: existing config file kept (%u)\n", (unsigned)res.nkept);
    NUT_CHECK(nufs_find(&w.fs, "system32/a.dll")->len == strlen("A2" PAD), "...and a non-config file is replaced\n");
    NUT_CHECK(store_objects(&w) == 1, "...with its old bytes in the store\n");
    nu_txn_result_free(&res);
    w_free(&w);
    trel_free(&r2);
    trel_free(&r1);
    w_free(&s1);
}

/* a boot driver that is not ours (somebody else's file under a name a release has) is left alone and refuses nothing; a damaged boot file does
 * not stop the repair of the others */
static void t_kept_boot(void)
{
    static const char other[] = "VENDOR" PAD;
    world w, s1;
    trel r1, r2, r3;
    nu_txn_result res;
    nu_txn_report rep;
    nu_txn_blobs b, b3;
    const ff_ino *f;
    int rc;

    make_s1(&s1, &r1);
    build_r2(&r2);
    build_r2(&r3);
    r3.rel.seq = 3;
    nu_sha256_buf("B3" PAD, strlen("B3" PAD), r3.files[1].sha256);      /* release 3 changes the driver again; nothing of it is fetched */
    b.get = blob_get; b.ctx = &r2;
    b3.get = blob_get; b3.ctx = &r3;

    w_clone(&w, &s1);
    strcpy(w.boot, "system32/b.dll");
    nufs_put(&w.fs, "system32/b.dll", other, strlen(other));
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    f = nufs_find(&w.fs, "system32/b.dll");
    NUT_CHECK(rc == NU_OK && installed_seq(&w) == 2 && f && f->len == strlen(other) && !memcmp(f->data, other, f->len),
              "a release that changes a driver which is not ours applies and leaves it: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    f = nufs_find(&w.fs, "system32/a.dll");
    NUT_CHECK(f && !memcmp(f->data, "A2", 2), "the rest of the release is there\n");
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 0 && rep.nkept == 1 && rep.nk == 1 && !strcmp(rep.kept[0], "system32/b.dll"),
              "verify names it as kept and finds nothing damaged: bad %u kept %u\n", (unsigned)rep.nbad, (unsigned)rep.nkept);
    nu_txn_report_free(&rep);
    w.fs.mutations = 0;
    rc = nu_txn_repair(&w.env, &r2.rel, &b, &res);
    f = nufs_find(&w.fs, "system32/b.dll");
    NUT_CHECK(rc == NU_OK && res.noop && !res.nunrepairable && w.fs.mutations == 0 && f && !memcmp(f->data, other, f->len), "repair does not replace it: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    rc = nu_txn_apply(&w.env, &r3.rel, &b3, &res);
    f = nufs_find(&w.fs, "system32/b.dll");
    NUT_CHECK(rc == NU_OK && installed_seq(&w) == 3 && f && !memcmp(f->data, other, f->len), "and the next release leaves it too: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);

    /* two damaged files, one of them a driver a release put there */
    w_clone(&w, &s1);
    strcpy(w.boot, "system32/same.dll");
    nufs_put(&w.fs, "system32/same.dll", "damaged", 7);
    nufs_put(&w.fs, "system32/a.dll", "damaged", 7);
    b.ctx = &r1;
    rc = nu_txn_repair(&w.env, &r1.rel, &b, &res);
    f = nufs_find(&w.fs, "system32/a.dll");
    NUT_CHECK(rc == NU_OK && res.nrepaired == 1 && res.nunrepairable == 1 && !strcmp(res.offender, "system32/same.dll") && f && !memcmp(f->data, "A1", 2),
              "repair puts back what it can and names the driver: %s repaired %u left %u\n", nu_code_name(rc), (unsigned)res.nrepaired, (unsigned)res.nunrepairable);
    nu_txn_result_free(&res);
    w_free(&w);

    /* marked, then no list names it any more: neither repair nor the next release writes it */
    w_clone(&w, &s1);
    strcpy(w.boot, "system32/b.dll");
    nufs_put(&w.fs, "system32/b.dll", other, strlen(other));
    b.ctx = &r2;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    w.boot[0] = 0;
    w.fs.mutations = 0;
    rc = nu_txn_repair(&w.env, &r2.rel, &b, &res);
    f = nufs_find(&w.fs, "system32/b.dll");
    NUT_CHECK(rc == NU_OK && res.noop && w.fs.mutations == 0 && f && !memcmp(f->data, other, f->len), "repair leaves a marked file no list names: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    rc = nu_txn_apply(&w.env, &r3.rel, &b3, &res);
    f = nufs_find(&w.fs, "system32/b.dll");
    NUT_CHECK(rc == NU_OK && f && !memcmp(f->data, other, f->len), "so does the next release: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 0 && rep.nkept == 1, "and the record still says it was left: kept %u bad %u\n", (unsigned)rep.nkept, (unsigned)rep.nbad);
    nu_txn_report_free(&rep);

    /* a marked file that is gone is a missing file */
    w.iface.remove(w.iface.ctx, "system32/b.dll");
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 1 && rep.nmissing == 1 && rep.nkept == 0, "a kept file that is gone is reported: missing %u\n", (unsigned)rep.nmissing);
    nu_txn_report_free(&rep);
    w_free(&w);

    /* a release that drops a marked file leaves it, and says so */
    {
        trel r4;
        nu_plan plan;
        nu_txn_outlook ol;
        const char *off = NULL;

        build_r2(&r4);
        r4.rel.seq = 4;
        r4.files[1] = r4.files[--r4.rel.nfiles];                /* b.dll is gone from the release */
        w_clone(&w, &s1);
        strcpy(w.boot, "system32/b.dll");
        nufs_put(&w.fs, "system32/b.dll", other, strlen(other));
        rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
        nu_txn_result_free(&res);
        w.boot[0] = 0;
        rc = nu_txn_plan(&w.env, &r4.rel, &plan, &off, &ol);
        NUT_CHECK(rc == NU_OK && ol.nleft_boot == 1 && !strcmp(ol.left_boot, "system32/b.dll") && ol.nremove == 0,
                  "a dropped file that was left stays and is named: %s left %u remove %u\n", nu_code_name(rc), (unsigned)ol.nleft_boot, (unsigned)ol.nremove);
        nu_plan_free(&plan);
        nu_txn_outlook_free(&ol);
        w_free(&w);
        trel_free(&r4);
    }

    /* the driver list cannot be read: a repair that would have to write refuses */
    w_clone(&w, &s1);
    nufs_put(&w.fs, "system32/a.dll", "damaged", 7);
    w.boot_unknown = 1;
    b.ctx = &r1;
    w.fs.mutations = 0;
    rc = nu_txn_repair(&w.env, &r1.rel, &b, &res);
    NUT_CHECK(rc == NU_E_BOOT_LIST && w.fs.mutations == 0, "repair without the driver list refuses: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);

    trel_free(&r1); trel_free(&r2); trel_free(&r3); w_free(&s1);
}

/* files of the built-in list: the kernel variant setup installed is fine; a damaged one that a release does not change stays a failure */
static void t_builtin_damaged(void)
{
    static const char up[] = "KERNEL-UP" PAD, mp[] = "KERNEL-MP" PAD, bad[] = "BROKEN" PAD;
    world w;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_report rep;
    nu_txn_blobs b1, b2;
    int rc;

    trel_init(&r1, 1);
    trel_add(&r1, "system32/ntoskrnl.exe", up, 0);
    trel_add(&r1, "system32/ntkrnlmp.exe", mp, 0);
    trel_add(&r1, "system32/a.dll", "A1" PAD, 0);
    trel_init(&r2, 2);
    trel_add(&r2, "system32/ntoskrnl.exe", up, 0);
    trel_add(&r2, "system32/ntkrnlmp.exe", mp, 0);
    trel_add(&r2, "system32/a.dll", "A2" PAD, 0);
    b1.get = blob_get; b1.ctx = &r1;
    b2.get = blob_get; b2.ctx = &r2;

    w_init(&w);
    nufs_put(&w.fs, "system32/ntoskrnl.exe", mp, strlen(mp));       /* setup installed the other kernel under this name */
    rc = nu_txn_apply(&w.env, &r1.rel, &b1, &res);
    nu_txn_result_free(&res);
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 0 && rep.nkept == 0, "the installed kernel variant is as recorded: %s bad %u kept %u\n", nu_code_name(rc), (unsigned)rep.nbad, (unsigned)rep.nkept);
    nu_txn_report_free(&rep);
    w_free(&w);

    w_init(&w);
    nufs_put(&w.fs, "system32/ntoskrnl.exe", up, strlen(up));
    rc = nu_txn_apply(&w.env, &r1.rel, &b1, &res);
    nu_txn_result_free(&res);
    nufs_put(&w.fs, "system32/ntoskrnl.exe", bad, strlen(bad));
    rc = nu_txn_apply(&w.env, &r2.rel, &b2, &res);
    NUT_CHECK(rc == NU_OK && installed_seq(&w) == 2, "a release that does not change the damaged kernel applies: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 1 && rep.nchanged == 1 && rep.nkept == 0, "verify goes on reporting it: bad %u kept %u\n", (unsigned)rep.nbad, (unsigned)rep.nkept);
    nu_txn_report_free(&rep);
    w.fs.mutations = 0;
    rc = nu_txn_repair(&w.env, &r2.rel, &b2, &res);
    NUT_CHECK(rc == NU_OK && res.nunrepairable == 1 && !strcmp(res.offender, "system32/ntoskrnl.exe") && w.fs.mutations == 0,
              "repair says it cannot: %s left %u\n", nu_code_name(rc), (unsigned)res.nunrepairable);
    nu_txn_result_free(&res);
    w_free(&w);

    /* the same on a machine with the other kernel: the damaged copy does not stop a release that still holds that variant */
    w_init(&w);
    nufs_put(&w.fs, "system32/ntoskrnl.exe", mp, strlen(mp));
    rc = nu_txn_apply(&w.env, &r1.rel, &b1, &res);
    nu_txn_result_free(&res);
    nufs_put(&w.fs, "system32/ntoskrnl.exe", bad, strlen(bad));
    rc = nu_txn_apply(&w.env, &r2.rel, &b2, &res);
    NUT_CHECK(rc == NU_OK && installed_seq(&w) == 2, "a damaged kernel variant does not stop it either: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 1 && rep.nkept == 0, "and is reported: bad %u\n", (unsigned)rep.nbad);
    nu_txn_report_free(&rep);
    nufs_put(&w.fs, "system32/ntoskrnl.exe", mp, strlen(mp));
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 0, "putting the variant back clears it: bad %u\n", (unsigned)rep.nbad);
    nu_txn_report_free(&rep);
    nufs_put(&w.fs, "system32/a.dll", "damaged", 7);
    rc = nu_txn_repair(&w.env, &r2.rel, &b2, &res);
    NUT_CHECK(rc == NU_OK && res.nrepaired == 1 && res.nunrepairable == 0, "and repair does not count the variant that is back: %s left %u\n",
              nu_code_name(rc), (unsigned)res.nunrepairable);
    nu_txn_result_free(&res);
    nufs_put(&w.fs, "system32/ntoskrnl.exe", bad, strlen(bad));
    nu_sha256_buf("OTHER" PAD, strlen("OTHER" PAD), r2.files[1].sha256);      /* a release with another multiprocessor kernel */
    r2.rel.seq = 3;
    rc = nu_txn_apply(&w.env, &r2.rel, &b2, &res);
    NUT_CHECK(rc == NU_E_BOOT_CRITICAL, "a release that changes that variant is refused: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);
    trel_free(&r1); trel_free(&r2);
}

/* a mark stays when a release drops the file, so that a later release with that name does not write over it */
static void t_mark_dropped(void)
{
    static const char other[] = "VENDOR" PAD;
    world w, s1;
    trel r1, r2, r4, r5;
    nu_txn_result res;
    nu_txn_report rep;
    nu_txn_outlook ol;
    nu_plan plan;
    nu_txn_blobs b2, b4, b5;
    const char *off = NULL;
    const ff_ino *f;
    int rc;

    make_s1(&s1, &r1);
    build_r2(&r2);
    build_r2(&r4);
    r4.rel.seq = 4;
    r4.files[1] = r4.files[--r4.rel.nfiles];                    /* no b.dll */
    build_r2(&r5);
    r5.rel.seq = 5;
    b2.get = blob_get; b2.ctx = &r2;
    b4.get = blob_get; b4.ctx = &r4;
    b5.get = blob_get; b5.ctx = &r5;

    /* [0] marked by an apply; [1] changed by somebody after the last apply, a boot file at the time of the drop */
    for (int how = 0; how < 2; how++)
    {
        w_clone(&w, &s1);
        if (how == 0)
        {
            strcpy(w.boot, "system32/b.dll");
            nufs_put(&w.fs, "system32/b.dll", other, strlen(other));
        }
        rc = nu_txn_apply(&w.env, &r2.rel, &b2, &res);
        nu_txn_result_free(&res);
        if (how == 1)
        {
            strcpy(w.boot, "system32/b.dll");
            nufs_put(&w.fs, "system32/b.dll", other, strlen(other));
        }
        rc = nu_txn_plan(&w.env, &r4.rel, &plan, &off, &ol);
        NUT_CHECK(rc == NU_OK && ol.nleft_boot == 1, "%d: the dropped file is named: %s %u\n", how, nu_code_name(rc), (unsigned)ol.nleft_boot);
        nu_plan_free(&plan);
        nu_txn_outlook_free(&ol);
        rc = nu_txn_apply(&w.env, &r4.rel, &b4, &res);
        NUT_CHECK(rc == NU_OK && installed_seq(&w) == 4, "%d: the release without it applies: %s\n", how, nu_code_name(rc));
        nu_txn_result_free(&res);
        rc = nu_txn_verify(&w.env, &rep);
        NUT_CHECK(rc == NU_OK && rep.nbad == 0 && rep.nkept == 0, "%d: verify does not judge a file no release has: bad %u kept %u\n", how, (unsigned)rep.nbad, (unsigned)rep.nkept);
        nu_txn_report_free(&rep);
        rc = nu_txn_plan(&w.env, &r5.rel, &plan, &off, &ol);
        NUT_CHECK(rc == NU_OK && plan.nforeign == 1, "%d: the release that has the name again leaves it: %s\n", how, nu_code_name(rc));
        nu_plan_free(&plan);
        nu_txn_outlook_free(&ol);
        w.boot[0] = 0;                                          /* no list names it any more */
        rc = nu_txn_apply(&w.env, &r5.rel, &b5, &res);
        f = nufs_find(&w.fs, "system32/b.dll");
        NUT_CHECK(rc == NU_OK && installed_seq(&w) == 5 && f && f->len == strlen(other) && !memcmp(f->data, other, f->len),
                  "%d: and does not write over it: %s\n", how, nu_code_name(rc));
        nu_txn_result_free(&res);
        w_free(&w);
    }

    /* a kept file that is dropped and cannot be read: the mark is carried without reading it */
    w_clone(&w, &s1);
    strcpy(w.boot, "system32/b.dll");
    nufs_put(&w.fs, "system32/b.dll", other, strlen(other));
    rc = nu_txn_apply(&w.env, &r2.rel, &b2, &res);
    nu_txn_result_free(&res);
    w.fs.hash_fail_path = "system32/b.dll";
    rc = nu_txn_apply(&w.env, &r4.rel, &b4, &res);
    NUT_CHECK(rc == NU_OK && installed_seq(&w) == 4, "a dropped kept file that cannot be read stops nothing: %s %s\n", nu_code_name(rc), res.offender);
    nu_txn_result_free(&res);
    w.fs.hash_fail_path = NULL;
    w.boot[0] = 0;                                              /* only the mark speaks for it now */
    rc = nu_txn_plan(&w.env, &r5.rel, &plan, &off, &ol);
    NUT_CHECK(rc == NU_OK && plan.nforeign == 1, "and its mark is there: %s %u\n", nu_code_name(rc), (unsigned)plan.nforeign);
    nu_plan_free(&plan);
    nu_txn_outlook_free(&ol);
    r4.rel.seq = 6;
    rc = nu_txn_plan(&w.env, &r4.rel, &plan, &off, &ol);
    NUT_CHECK(rc == NU_OK && ol.nleft_boot == 0, "a later release without it does not name it again: %s %u\n", nu_code_name(rc), (unsigned)ol.nleft_boot);
    nu_plan_free(&plan);
    nu_txn_outlook_free(&ol);
    r4.rel.seq = 4;
    w_free(&w);

    /* a changed file that is no boot file gets no mark when a release drops it */
    w_clone(&w, &s1);
    rc = nu_txn_apply(&w.env, &r2.rel, &b2, &res);
    nu_txn_result_free(&res);
    nufs_put(&w.fs, "system32/b.dll", other, strlen(other));
    rc = nu_txn_apply(&w.env, &r4.rel, &b4, &res);
    nu_txn_result_free(&res);
    rc = nu_txn_plan(&w.env, &r5.rel, &plan, &off, &ol);
    NUT_CHECK(rc == NU_OK && plan.nforeign == 0 && plan.nchange >= 1, "an ordinary file that comes back is written: %s %u\n", nu_code_name(rc), (unsigned)plan.nforeign);
    nu_plan_free(&plan);
    nu_txn_outlook_free(&ol);
    w_free(&w);

    /* a marked file that has the recorded bytes again is an ordinary file again */
    w_clone(&w, &s1);
    strcpy(w.boot, "system32/b.dll");
    nufs_put(&w.fs, "system32/b.dll", other, strlen(other));
    rc = nu_txn_apply(&w.env, &r2.rel, &b2, &res);
    nu_txn_result_free(&res);
    w.boot[0] = 0;
    nufs_put(&w.fs, "system32/b.dll", "B2" PAD, strlen("B2" PAD));
    nu_sha256_buf("B1" PAD, strlen("B1" PAD), r5.files[1].sha256);
    rc = nu_txn_plan(&w.env, &r5.rel, &plan, &off, &ol);
    NUT_CHECK(rc == NU_OK && plan.nforeign == 0 && plan.nchange == 1, "the recorded bytes are back: it is replaced: %s foreign %u change %u\n",
              nu_code_name(rc), (unsigned)plan.nforeign, (unsigned)plan.nchange);
    nu_plan_free(&plan);
    nu_txn_outlook_free(&ol);
    w_free(&w);

    /* a file of the built-in list that was changed and that the release drops is named */
    {
        trel k1, k4;
        nu_txn_blobs kb;

        trel_init(&k1, 1);
        trel_add(&k1, "system32/ntoskrnl.exe", "KERNEL" PAD, 0);
        trel_add(&k1, "system32/a.dll", "A1" PAD, 0);
        trel_init(&k4, 4);
        trel_add(&k4, "system32/a.dll", "A2" PAD, 0);
        kb.get = blob_get; kb.ctx = &k1;
        w_init(&w);
        nufs_put(&w.fs, "system32/ntoskrnl.exe", "KERNEL" PAD, strlen("KERNEL" PAD));
        rc = nu_txn_apply(&w.env, &k1.rel, &kb, &res);
        nu_txn_result_free(&res);
        nufs_put(&w.fs, "system32/ntoskrnl.exe", other, strlen(other));
        rc = nu_txn_plan(&w.env, &k4.rel, &plan, &off, &ol);
        NUT_CHECK(rc == NU_OK && ol.nleft_boot == 1 && !strcmp(ol.left_boot, "system32/ntoskrnl.exe"), "a dropped system file that was changed is named: %s %u\n",
                  nu_code_name(rc), (unsigned)ol.nleft_boot);
        nu_plan_free(&plan);
        nu_txn_outlook_free(&ol);
        w_free(&w);
        trel_free(&k1); trel_free(&k4);
    }
    trel_free(&r1); trel_free(&r2); trel_free(&r4); trel_free(&r5); w_free(&s1);
}

/* the file as it is, with another format number; returns 0 when it has none to change */
static int other_format(world *w, const char *path)
{
    const ff_ino *f = nufs_find(&w->fs, path);
    uint8_t *d;
    size_t n, i;

    if (!f)
        return 0;
    n = f->len;
    d = malloc(n);
    memcpy(d, f->data, n);
    for (i = 0; i + 5 <= n && memcmp(d + i, "\"v\":1", 5); i++)
        ;
    if (i + 5 <= n)
        d[i + 4] = '2';
    nufs_put(&w->fs, path, d, n);
    free(d);
    return i + 5 <= n;
}

static int bytes_are(world *w, const char *path, const uint8_t *d, size_t n)
{
    const ff_ino *f = nufs_find(&w->fs, path);

    return f && f->len == n && !memcmp(f->data, d, n);
}

/* a journal or a record of another format is left alone by the step before the logon and by every operation */
static void t_other_format(void)
{
    static const char *const records[] = { NU_P_INSTALLED, NU_P_LAST, NU_P_PREV };
    static const char torn[] = "{\"k\":\"PLAN\",\"v\":2,\"something\":";
    world w, s1;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_report rep;
    nu_txn_blobs b;
    int rc, needed, unfinished;
    const ff_ino *f;
    uint8_t *jc;
    size_t jn;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;

    /* an update that waits for a restart, its journal then of format 2 */
    w_clone(&w, &s1);
    nufs_set_busy(&w.fs, "system32/b.dll", 1);
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    f = nufs_find(&w.fs, NU_P_JOURNAL);
    NUT_CHECK(rc == NU_OK && f && f->len > 20 && !memcmp(f->data, "{\"k\":\"PLAN\",\"v\":1,", 18), "the journal says its format first\n");
    NUT_CHECK(other_format(&w, NU_P_JOURNAL), "the journal has a number to change\n");
    f = nufs_find(&w.fs, NU_P_JOURNAL);
    jn = f->len;
    jc = malloc(jn);
    memcpy(jc, f->data, jn);
    nufs_reboot(&w.fs, FF_KEPT);
    w.fs.mutations = 0;
    needed = 1;
    rc = nu_txn_boot_pending(&w.env, &needed);
    NUT_CHECK(rc == NU_E_FORMAT && !needed, "before the logon it is not finished: %s %d\n", nu_code_name(rc), needed);
    rc = nu_txn_recover(&w.env, &res);
    nu_txn_result_free(&res);
    NUT_CHECK(rc == NU_E_FORMAT, "recovery leaves it: %s\n", nu_code_name(rc));
    rc = nu_txn_unfinished(&w.env, &unfinished);
    NUT_CHECK(rc == NU_E_FORMAT, "so does the question whether it is finished: %s\n", nu_code_name(rc));
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    NUT_CHECK(rc == NU_E_FORMAT && w.fs.mutations == 0 && bytes_are(&w, NU_P_JOURNAL, jc, jn), "and an apply; nothing is written: %s %u\n",
              nu_code_name(rc), (unsigned)w.fs.mutations);
    free(jc);
    /* a journal of another format whose one line is not ended is not a torn record of ours: it is not removed */
    nufs_put(&w.fs, NU_P_JOURNAL, torn, strlen(torn));
    w.fs.mutations = 0;
    rc = nu_txn_recover(&w.env, &res);
    nu_txn_result_free(&res);
    NUT_CHECK(rc == NU_E_FORMAT && w.fs.mutations == 0 && bytes_are(&w, NU_P_JOURNAL, (const uint8_t *)torn, strlen(torn)),
              "an unended line of another format stays: %s\n", nu_code_name(rc));
    w_free(&w);

    for (unsigned i = 0; i < sizeof(records) / sizeof(records[0]); i++)
    {
        w_clone(&w, &s1);
        rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_OK && other_format(&w, records[i]), "%s carries a format number\n", records[i]);
        w.fs.mutations = 0;
        rc = nu_txn_format_check(w.env.fs);
        NUT_CHECK(rc == NU_E_FORMAT, "%s: found: %s\n", records[i], nu_code_name(rc));
        rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_E_FORMAT, "%s: apply: %s\n", records[i], nu_code_name(rc));
        rc = nu_txn_rollback(&w.env, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_E_FORMAT, "%s: roll-back: %s\n", records[i], nu_code_name(rc));
        rc = nu_txn_repair(&w.env, &r2.rel, &b, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_E_FORMAT && w.fs.mutations == 0, "%s: repair, and nothing is written: %s %u\n", records[i], nu_code_name(rc), (unsigned)w.fs.mutations);
        if (i == 0)
        {
            rc = nu_txn_verify(&w.env, &rep);
            nu_txn_report_free(&rep);
            NUT_CHECK(rc == NU_E_FORMAT, "verify does not judge by it: %s\n", nu_code_name(rc));
        }
        w_free(&w);
    }
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

static int content_is(const nufs *fs, const char *path, const char *want);

/* the journal with another text in place of its format number ("" takes the whole name out), every record chained again as the engine chains them */
static int journal_with_number(world *w, const char *text)
{
    static const char own[] = "\"v\":1,";
    const ff_ino *f = nufs_find(&w->fs, NU_P_JOURNAL);
    char prev[65], hx[65], rep[64];
    uint8_t *out, h[32];
    size_t pos = 0, o = 0;

    if (!f)
        return 0;
    snprintf(rep, sizeof(rep), text[0] ? "\"v\":%s," : "", text);
    out = malloc(f->len * 2 + 256);
    memset(prev, '0', 64);
    while (pos < f->len)
    {
        const uint8_t *nl = memchr(f->data + pos, '\n', f->len - pos);
        size_t line = nl ? (size_t)(nl - (f->data + pos)) : 0, len = line, tab, n = 0;
        char *body;
        nu_sha256 c;

        while (len && f->data[pos + len - 1] == ' ')
            len--;
        if (!nl || len < 66)
            break;
        tab = len - 65;
        body = malloc(tab + sizeof(rep) + 1);
        for (size_t i = 0; i < tab; )
            if (pos == 0 && i + sizeof(own) - 1 <= tab && !memcmp(f->data + i, own, sizeof(own) - 1))
            {
                memcpy(body + n, rep, strlen(rep));
                n += strlen(rep);
                i += sizeof(own) - 1;
            }
            else
                body[n++] = (char)f->data[pos + i++];
        nu_sha256_init(&c);
        nu_sha256_update(&c, prev, 64);
        nu_sha256_update(&c, body, n);
        nu_sha256_final(&c, h);
        nu_hex(h, 32, hx);
        memcpy(out + o, body, n); o += n;
        out[o++] = '\t';
        memcpy(out + o, hx, 64); o += 64;
        memset(out + o, ' ', line - len); o += line - len;
        out[o++] = '\n';
        memcpy(prev, hx, 65);
        free(body);
        pos += line + 1;
    }
    nufs_put(&w->fs, NU_P_JOURNAL, out, o);
    free(out);
    return pos > 0;
}

/* the record with another text in place of its number */
static void record_with_number(world *w, const char *path, const char *text)
{
    const ff_ino *f = nufs_find(&w->fs, path);
    size_t n, i, m;
    char *d;

    if (!f)
    {
        d = malloc(64);
        n = (size_t)snprintf(d, 64, "{\"v\":%s}", text);
        nufs_put(&w->fs, path, d, n);
        free(d);
        return;
    }
    d = malloc(f->len + 64);
    for (i = 0; i + 5 <= f->len && memcmp(f->data + i, "\"v\":1", 5); i++)
        ;
    memcpy(d, f->data, i + 4);
    m = strlen(text);
    memcpy(d + i + 4, text, m);
    memcpy(d + i + 4 + m, f->data + i + 5, f->len - i - 5);
    nufs_put(&w->fs, path, d, f->len - 1 + m);
    free(d);
}

/* what the journal and the records may say instead of the number, and what the step before the logon then does */
static void t_format_values(void)
{
    static const struct { const char *text; int rc; } journal[] =
    {
        { "", NU_OK }, { "1", NU_OK },
        { "0", NU_E_FORMAT }, { "2", NU_E_FORMAT }, { "4294967297", NU_E_FORMAT }, { "-1", NU_E_FORMAT }, { "\"1\"", NU_E_FORMAT },
        { "\"2\"", NU_E_FORMAT }, { "null", NU_E_FORMAT }, { " 1", NU_E_FORMAT }, { " 2", NU_E_FORMAT }, { "2 ", NU_E_FORMAT },
        { "1 ", NU_E_FORMAT }, { "01", NU_E_FORMAT }, { "2.0", NU_E_FORMAT }, { "1.0", NU_E_FORMAT }, { "10", NU_E_FORMAT },
        { "12345678901234567890123", NU_E_FORMAT },
    };
    static const struct { const char *text; int rc; } record[] =
    {
        { "0", NU_E_FORMAT }, { "2", NU_E_FORMAT }, { "4294967297", NU_E_FORMAT }, { "-1", NU_E_FORMAT }, { "\"2\"", NU_E_FORMAT },
        { "null", NU_E_FORMAT }, { "01", NU_E_STORE }, { "2.0", NU_E_STORE }, { "12345678901234567890123", NU_E_STORE },
    };
    static const char *const paths[] = { NU_P_INSTALLED, NU_P_LAST, NU_P_PREV, NU_P_REPAIRED };
    static const char *const cut[] = { "{\"k\":\"PLAN\",\"v\":", "{\"k\":\"PLAN\",\"v\":1" };
    world w, s1, armed;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    int rc, needed;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    w_clone(&armed, &s1);
    nufs_set_busy(&armed.fs, "system32/b.dll", 1);
    rc = nu_txn_apply(&armed.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    nufs_reboot(&armed.fs, FF_KEPT);

    for (unsigned i = 0; i < sizeof(journal) / sizeof(journal[0]); i++)
    {
        w_clone(&w, &armed);
        NUT_CHECK(journal_with_number(&w, journal[i].text), "journal written\n");
        w.fs.mutations = 0;
        rc = nu_txn_boot_pending(&w.env, &needed);
        NUT_CHECK(rc == journal[i].rc && needed == (journal[i].rc == NU_OK), "journal number [%s]: %s needed %d\n", journal[i].text, nu_code_name(rc), needed);
        rc = nu_txn_recover(&w.env, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == journal[i].rc && (journal[i].rc == NU_OK ? content_is(&w.fs, "system32/b.dll", "B2" PAD) : w.fs.mutations == 0),
                  "journal number [%s]: recovery %s\n", journal[i].text, nu_code_name(rc));
        w_free(&w);
    }
    /* a first line that a power cut ended inside the number is ours and is dropped */
    for (unsigned i = 0; i < sizeof(cut) / sizeof(cut[0]); i++)
    {
        w_clone(&w, &s1);
        nufs_put(&w.fs, NU_P_JOURNAL, cut[i], strlen(cut[i]));
        rc = nu_txn_recover(&w.env, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_OK && !nufs_find(&w.fs, NU_P_JOURNAL), "a torn first line of ours is removed: %s\n", nu_code_name(rc));
        w_free(&w);
    }
    /* beside a waiting update: a record of another number, or one that cannot be read, and the step finishes nothing */
    for (unsigned p = 0; p < sizeof(paths) / sizeof(paths[0]); p++)
        for (unsigned i = 0; i < sizeof(record) / sizeof(record[0]); i++)
        {
            w_clone(&w, &armed);
            record_with_number(&w, paths[p], record[i].text);
            w.fs.mutations = 0;
            rc = nu_txn_boot_pending(&w.env, &needed);
            if (record[i].rc == NU_E_FORMAT)
            {
                NUT_CHECK(nu_txn_format_check(w.env.fs) == NU_E_FORMAT, "%s number [%s] is found\n", paths[p], record[i].text);
                rc = nu_txn_recover(&w.env, &res);
                nu_txn_result_free(&res);
            }
            else
                NUT_CHECK(!needed, "%s number [%s]: nothing to finish\n", paths[p], record[i].text);
            NUT_CHECK(rc == record[i].rc && w.fs.mutations == 0, "%s number [%s]: %s\n", paths[p], record[i].text, nu_code_name(rc));
            w_free(&w);
        }
    w_free(&armed);
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

static void t_busy(void)
{
    world w, s1;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    int rc;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    for (int v = 0; v < FF_NVARIANT; v++)
    {
        w_clone(&w, &s1);
        nufs_set_busy(&w.fs, "system32/b.dll", 1);          /* loaded by a running program */
        rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
        NUT_CHECK(rc == NU_OK && res.state == NU_TX_PENDING && res.npending == 1, "a file in use: update waits (%s, pending %u)\n", nu_code_name(rc), (unsigned)res.npending);
        NUT_CHECK(installed_seq(&w) == 1 && nufs_find(&w.fs, "system32/b.dll.nitro-new"), "installed record not yet changed, new bytes staged\n");
        nu_txn_result_free(&res);
        rc = nu_txn_recover(&w.env, &res);
        NUT_CHECK(rc == NU_E_PENDING, "still in use: %s\n", nu_code_name(rc));
        nufs_reboot(&w.fs, v);                           /* the next boot: nothing holds it; every kind of loss */
        rc = nu_txn_recover(&w.env, &res);
        NUT_CHECK(rc == NU_OK && res.state == NU_TX_COMMITTED && matches(&w.fs, X_NEW, NX) && installed_seq(&w) == 2 && !any_stage_file(&w),
                  "finished after the reboot (variant %d): %s\n", v, nu_code_name(rc));
        nu_txn_result_free(&res);
        w_free(&w);
    }
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

static uint64_t ns_digest(const nufs *s);

static void t_journal_damage(void)
{
    world w, s1;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    int rc;
    uint8_t *j = NULL;
    size_t jl = 0;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    w_clone(&w, &s1);
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    NUT_CHECK(rc == NU_OK, "apply\n");
    /* a torn record at the end is dropped */
    w.iface.append(w.iface.ctx, NU_P_JOURNAL, (const uint8_t *)"{\"k\":\"COMM", 10);
    w.iface.flush(w.iface.ctx, NU_P_JOURNAL);
    {
        int needed = 7;
        uint64_t d0 = ns_digest(&w.fs);
        rc = nu_txn_boot_pending(&w.env, &needed);
        NUT_CHECK(rc == NU_OK && needed == 0 && d0 == ns_digest(&w.fs), "the peek ignores a torn tail and does not repair it: %s, needed %d\n", nu_code_name(rc), needed);
    }
    /* the engine directory is judged before the journal in it is repaired: in a directory that others can write in, the torn tail stays as it is */
    {
        uint64_t d0 = ns_digest(&w.fs);
        w.fs.untrusted_dir = "system32/nitro";
        w.fs.mutations = 0;
        rc = nu_txn_recover(&w.env, &res);
        NUT_CHECK(rc == NU_E_DIR_REFUSED && w.fs.mutations == 0 && d0 == ns_digest(&w.fs), "untrusted engine directory: refused before the torn tail is repaired, nothing written (%s, %u writes)\n",
                  nu_code_name(rc), w.fs.mutations);
        nu_txn_result_free(&res);
        w.fs.untrusted_dir = NULL;
    }
    memset(&res, 0xA5, sizeof(res));                    /* a caller's result is whatever was on its stack */
    rc = nu_txn_recover(&w.env, &res);
    NUT_CHECK(rc == NU_OK && matches(&w.fs, X_NEW, NX), "torn tail record ignored: %s\n", nu_code_name(rc));
    NUT_CHECK(res.nkept == 0 && res.kept == NULL && res.npending == 0 && res.nleft == 0, "recovery fills the whole result (kept %u, pending %u, left %u)\n",
              (unsigned)res.nkept, (unsigned)res.npending, (unsigned)res.nleft);
    nu_txn_result_free(&res);
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.noop, "apply after a torn tail\n");
    nu_txn_result_free(&res);
    /* a damaged record in the middle is refused */
    w.iface.read(w.iface.ctx, NU_P_JOURNAL, &j, &jl, 1u << 20);
    j[10] ^= 1;
    w.iface.remove(w.iface.ctx, NU_P_JOURNAL);
    w.iface.write_new(w.iface.ctx, NU_P_JOURNAL, j, jl);
    w.iface.flush(w.iface.ctx, NU_P_JOURNAL);
    free(j);
    rc = nu_txn_recover(&w.env, NULL);
    NUT_CHECK(rc == NU_E_JOURNAL, "a damaged journal is refused: %s\n", nu_code_name(rc));
    {
        int needed = 7;
        uint64_t d0 = ns_digest(&w.fs);
        rc = nu_txn_boot_pending(&w.env, &needed);
        NUT_CHECK(rc == NU_E_JOURNAL && needed == 0 && d0 == ns_digest(&w.fs), "the boot-time peek refuses a damaged journal and changes nothing: %s, needed %d\n", nu_code_name(rc), needed);
    }
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_JOURNAL, "...and nothing is applied on top of it: %s\n", nu_code_name(rc));
    w_free(&w);
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

static void t_verify_repair(void)
{
    world w, s2, s1;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    nu_txn_report rep;
    int rc;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    w_clone(&s2, &s1);
    rc = nu_txn_apply(&s2.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    NUT_CHECK(rc == NU_OK, "release 2 installed\n");

    w_clone(&w, &s2);
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 0 && rep.nconfig_changed == 1 && rep.nfiles == 6, "clean system: bad %u config changed %u of %u\n", (unsigned)rep.nbad, (unsigned)rep.nconfig_changed, (unsigned)rep.nfiles);
    nu_txn_report_free(&rep);

    nufs_put(&w.fs, "system32/a.dll", "damaged", 7);
    w.iface.remove(w.iface.ctx, "bin/new.dll");
    nufs_put(&w.fs, "win.ini", "edited by the user", 18);
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 2 && rep.nchanged == 1 && rep.nmissing == 1 && rep.nconfig_changed == 2, "damage seen: bad %u changed %u missing %u config %u\n",
              (unsigned)rep.nbad, (unsigned)rep.nchanged, (unsigned)rep.nmissing, (unsigned)rep.nconfig_changed);
    nu_txn_report_free(&rep);

    r2.blob_gets = 0;
    rc = nu_txn_repair(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.nrepaired == 2, "repair: %s, %u files\n", nu_code_name(rc), (unsigned)res.nrepaired);
    nu_txn_result_free(&res);
    NUT_CHECK(nufs_find(&w.fs, "system32/a.dll")->len == strlen("A2" PAD) && nufs_find(&w.fs, "bin/new.dll"), "damaged and missing files back\n");
    NUT_CHECK(nufs_find(&w.fs, "win.ini")->len == 18, "an edited config file is left alone by repair\n");
    NUT_CHECK(r2.blob_gets <= 2, "repair used the store where it could (%u downloads)\n", r2.blob_gets);
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 0, "verify clean after repair\n");
    nu_txn_report_free(&rep);
    rc = nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_OK && installed_seq(&w) == 1, "the rollback point survived the repair: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);

    /* repair of a different release than the installed one is refused */
    w_clone(&w, &s1);
    rc = nu_txn_repair(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_SEQ_MISMATCH, "repair needs the release that is installed: %s\n", nu_code_name(rc));
    w_free(&w);

    /* the store lost the bytes: rollback refuses and changes nothing */
    w_clone(&w, &s2);
    {
        char dir[160];
        for (int i = 0; i < 256; i++)
        {
            snprintf(dir, sizeof(dir), NU_P_OBJECTS "/%02x", i);
            objs_cb_n = 0;
            w.iface.list(w.iface.ctx, dir, objs_cb, NULL);
        }
        nufs_drop_prefix(&w.fs, NU_P_OBJECTS "/");               /* remove every object */
    }
    rc = nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_E_STORE && matches(&w.fs, X_NEW, NX) && !any_stage_file(&w), "rollback without store objects: %s\n", nu_code_name(rc));
    w_free(&w);

    trel_free(&r1); trel_free(&r2); w_free(&s1); w_free(&s2);
}

/* ---- the power-cut matrix ---- */
typedef int (*op_fn)(world *w, void *arg);
static int op_apply(world *w, void *arg)
{
    trel *r = arg;
    nu_txn_blobs b;
    nu_txn_result res;
    int rc;
    b.get = blob_get; b.ctx = r;
    rc = nu_txn_apply(&w->env, &r->rel, &b, &res);
    nu_txn_result_free(&res);
    return rc;
}
static int op_rollback(world *w, void *arg)
{
    nu_txn_result res;
    int rc = nu_txn_rollback(&w->env, &res);
    (void)arg;
    nu_txn_result_free(&res);
    return rc;
}
static int op_repair(world *w, void *arg)
{
    trel *r = arg;
    nu_txn_blobs b;
    nu_txn_result res;
    int rc;
    b.get = blob_get; b.ctx = r;
    rc = nu_txn_repair(&w->env, &r->rel, &b, &res);
    nu_txn_result_free(&res);
    return rc;
}

typedef struct mx
{
    const char *name;
    const expect *a, *b;        /* the two acceptable outcomes */
    size_t n;
    int seq_a, seq_b;
    unsigned nops, runs, bad_state, bad_clean, bad_stage, bad_seq, bad_live;
    unsigned bad_boot, boot_needed, boot_not;     /* the boot-time step: wrong answer or a change by the peek, cuts where it had work / had none */
    int live;                   /* run the follow-up operation after the first recovery */
    op_fn follow; void *farg; int follow_rc_ok;
} mx;

static int recovered_ok(world *w, mx *m, const char *where, unsigned k, int v);

/* a digest of everything the live view holds (names and data): the peek must leave it as it was */
static uint64_t ns_digest(const nufs *s)
{
    uint64_t h = 1469598103934665603ull;

    for (size_t i = 0; i < s->live.n; i++)
    {
        const char *k = s->live.e[i].key;
        const ff_ino *in = s->pool[s->live.e[i].ino];

        for (; *k; k++) h = (h ^ (uint8_t)*k) * 1099511628211ull;
        h = (h ^ 0xff) * 1099511628211ull;
        for (size_t j = 0; in && j < in->len; j++) h = (h ^ in->data[j]) * 1099511628211ull;
        h = (h ^ 0xfe) * 1099511628211ull;
    }
    return h;
}

/* the kind of the last whole journal record, from the text of the journal ("" when there is none) */
static void journal_last_kind(world *w, char *out, size_t cap)
{
    uint8_t *j = NULL;
    size_t n = 0;
    const char *k = NULL, *q;
    char *z;

    out[0] = 0;
    if (w->iface.read(w->iface.ctx, NU_P_JOURNAL, &j, &n, 1u << 24))
        return;
    z = malloc(n + 1);
    memcpy(z, j, n);
    while (n && z[n - 1] != '\n')                  /* a last line without its newline is a torn append: the reader drops it */
        n--;
    z[n] = 0;
    free(j);
    for (q = z; (q = strstr(q, "\"k\":\"")) != NULL; q += 5)
        k = q + 5;
    for (size_t i = 0; k && i + 1 < cap && k[i] && k[i] != '"'; i++)
        out[i] = k[i], out[i + 1] = 0;
    free(z);
}

/* The boot-time step reads the journal first and changes nothing; it then runs recovery only when the last record belongs to a transaction whose files are
 * armed, done or being rolled back. Checked on the machine right after every cut: the peek changes nothing, says "work" exactly for those records, and
 * recovery after the boot step ends in the same kind of state as without it. */
static void boot_check(const world *p, mx *m, unsigned k, int v)
{
    world b;
    char kind[16];
    int needed = -1, rc, want, exact;
    uint64_t before, after;

    w_clone(&b, p);
    journal_last_kind(&b, kind, sizeof(kind));
    want = !strcmp(kind, "ARMED") || !strcmp(kind, "FILESDONE") || !strcmp(kind, "RBSTART");
    before = ns_digest(&b.fs);
    b.fs.mutations = 0;
    rc = nu_txn_boot_pending(&b.env, &needed);
    after = ns_digest(&b.fs);
    /* the text scan above reads a torn or zero-filled last record as the reader never does: the exact answer is checked only where the journal is whole */
    exact = v == FF_KEPT || v == FF_KEPT_NSLOST || v == FF_KEPT_EVEN;
    if (rc != NU_OK || (exact && needed != want) || before != after || b.fs.mutations)
    {
        m->bad_boot++;
        if (m->bad_boot < 4)
            printf("  %s: op %u variant %d: peek rc %s needed %d (last record '%s', expected %d), changed %d\n", m->name, k, v, nu_code_name(rc), needed, kind, want, before != after || b.fs.mutations);
    }
    else if (needed)
    {
        m->boot_needed++;
        rc = nu_txn_recover(&b.env, NULL);                  /* the boot step */
        if (rc != NU_OK && rc != NU_E_PENDING)
            m->bad_boot++;
        else
        {
            int again = -1;
            journal_last_kind(&b, kind, sizeof(kind));
            if (rc == NU_OK && strcmp(kind, "COMMIT") && strcmp(kind, "RBDONE") && strcmp(kind, "ABORT"))
                m->bad_boot++;                               /* it finished, so the journal says so */
            rc = nu_txn_boot_pending(&b.env, &again);
            if (rc != NU_OK || again != 0)
                m->bad_boot++;
            rc = nu_txn_recover(&b.env, NULL);               /* the service later: nothing more to do or the rest */
            if (rc != NU_OK || !recovered_ok(&b, m, m->name, k, v))
                m->bad_boot++;
        }
    }
    else
        m->boot_not++;
    w_free(&b);
}

static int recovered_ok(world *w, mx *m, const char *where, unsigned k, int v)
{
    int rc, which = matches(&w->fs, m->a, m->n) ? 1 : matches(&w->fs, m->b, m->n) ? 2 : 0;
    int seq = installed_seq(w);
    nu_txn_result res;

    if (!which) { m->bad_state++; if (m->bad_state < 4) printf("  %s: crash at op %u variant %d: files are neither outcome\n", where, k, v); return 0; }
    if ((which == 1 && seq != m->seq_a) || (which == 2 && seq != m->seq_b)) { m->bad_seq++; if (m->bad_seq < 4) printf("  %s: op %u variant %d: record seq %d does not fit outcome %d\n", where, k, v, seq, which); return 0; }
    if (any_stage_file(w)) { m->bad_stage++; if (m->bad_stage < 4) printf("  %s: op %u variant %d: staging file left\n", where, k, v); return 0; }
    w->fs.mutations = 0;
    rc = nu_txn_recover(&w->env, &res);
    if (rc != NU_OK || w->fs.mutations) { m->bad_clean++; if (m->bad_clean < 4) printf("  %s: op %u variant %d: second recovery rc %d changed %u\n", where, k, v, rc, w->fs.mutations); return 0; }
    return which;
}

static void run_matrix(mx *m, const world *start, op_fn op, void *arg, int quick)
{
    unsigned n_ops, n2;
    world t;
    int v1, v2;

    /* count the operations of an uninterrupted run */
    w_clone(&t, start);
    t.fs.ops = 0;
    op(&t, arg);
    n_ops = t.fs.ops;
    m->nops = n_ops;
    w_free(&t);

    for (v1 = 0; v1 < FF_NVARIANT; v1++)
        for (unsigned k = 1; k <= n_ops + 1; k++)
        {
            world a, p;
            int rc, which;

            w_clone(&a, start);
            a.fs.ops = 0;
            a.fs.crash_at = k;
            op(&a, arg);
            nufs_reboot(&a.fs, v1);
            w_clone(&p, &a);                                   /* the machine right after the cut: kept for the second level */
            boot_check(&p, m, k, v1);
            rc = nu_txn_recover(&a.env, NULL);
            m->runs++;
            if (rc != NU_OK) { m->bad_clean++; if (m->bad_clean < 4) printf("  %s: op %u variant %d: recovery returned %s\n", m->name, k, v1, nu_code_name(rc)); }
            else
            {
                which = recovered_ok(&a, m, m->name, k, v1);
                if (which && m->follow && (k % 5 == 0 || k > n_ops))
                {
                    int expect_new = (m->follow_rc_ok == 2);
                    /* the operation can be done after any cut: from an old state the update goes through, from the new one it is a no-op or an undo */
                    rc = m->follow(&a, m->farg);
                    if (rc != NU_OK || (which == 1 && expect_new && !matches(&a.fs, m->b, m->n))) { m->bad_live++; if (m->bad_live < 4) printf("  %s: op %u variant %d: follow-up %s\n", m->name, k, v1, nu_code_name(rc)); }
                }
            }
            w_free(&a);
            /* second level: power lost again while recovering */
            {
                world q;
                w_clone(&q, &p);
                q.fs.ops = 0;
                nu_txn_recover(&q.env, NULL);
                n2 = q.fs.ops;
                w_free(&q);
            }
            for (v2 = 0; v2 < FF_NVARIANT; v2++)
            {
                if (quick && (v2 != FF_LOST && v2 != FF_ZERO)) continue;
                for (unsigned k2 = 1; k2 <= n2; k2++)
                {
                    world q;
                    if (quick && (k2 % 3) != 1 && k2 != n2) continue;
                    w_clone(&q, &p);
                    q.fs.ops = 0;
                    q.fs.crash_at = k2;
                    nu_txn_recover(&q.env, NULL);
                    nufs_reboot(&q.fs, v2);
                    boot_check(&q, m, k, v2);                  /* a journal that a recovery that was cut off left behind: also RBSTART */
                    rc = nu_txn_recover(&q.env, NULL);
                    m->runs++;
                    if (rc != NU_OK) { m->bad_clean++; if (m->bad_clean < 4) printf("  %s: op %u/%u variants %d/%d: recovery returned %s\n", m->name, k, k2, v1, v2, nu_code_name(rc)); }
                    else
                        recovered_ok(&q, m, m->name, k, v1);
                    w_free(&q);
                }
            }
            w_free(&p);
        }
}

static void report_matrix(const mx *m)
{
    printf("  matrix %s: %u runs, %u operations in one uninterrupted run\n", m->name, m->runs, m->nops);
    NUT_CHECK(m->runs > 100, "%s: %u power-cut runs\n", m->name, m->runs);
    printf("  matrix %s: boot-time step had work in %u cuts, none in %u\n", m->name, m->boot_needed, m->boot_not);
    NUT_CHECK(!m->bad_boot && m->boot_needed > 0 && m->boot_not > 0, "%s: boot-time step wrong %u times (work in %u cuts, none in %u)\n", m->name, m->bad_boot, m->boot_needed, m->boot_not);
    NUT_CHECK(!m->bad_state && !m->bad_clean && !m->bad_stage && !m->bad_seq && !m->bad_live,
              "%s: %u runs, files neither outcome %u, recovery not clean %u, staging left %u, record mismatch %u, follow-up failed %u\n",
              m->name, m->runs, m->bad_state, m->bad_clean, m->bad_stage, m->bad_seq, m->bad_live);
}

static void t_matrix(int quick)
{
    world s1, s2, sd;
    trel r1, r2;
    mx m;
    static expect XF_FIXED[NX], XF_DAMAGED[NX];

    make_s1(&s1, &r1);
    build_r2(&r2);

    /* apply release 2 */
    memset(&m, 0, sizeof(m));
    m.name = "apply"; m.a = X_OLD; m.b = X_NEW; m.n = NX; m.seq_a = 1; m.seq_b = 2; m.follow = op_apply; m.farg = &r2; m.follow_rc_ok = 2;
    run_matrix(&m, &s1, op_apply, &r2, quick);
    report_matrix(&m);

    /* rollback of the update */
    w_clone(&s2, &s1);
    op_apply(&s2, &r2);
    nufs_reboot(&s2.fs, FF_KEPT);                              /* a settled machine: every change so far is on the medium */
    memset(&m, 0, sizeof(m));
    m.name = "rollback"; m.a = X_OLD; m.b = X_NEW; m.n = NX; m.seq_a = 1; m.seq_b = 2;
    run_matrix(&m, &s2, op_rollback, NULL, quick);
    report_matrix(&m);

    /* repair */
    w_clone(&sd, &s2);
    nufs_put(&sd.fs, "system32/a.dll", "damaged", 7);
    sd.iface.remove(sd.iface.ctx, "bin/new.dll");
    nufs_reboot(&sd.fs, FF_KEPT);
    for (size_t i = 0; i < NX; i++) { XF_FIXED[i] = X_NEW[i]; XF_DAMAGED[i] = X_NEW[i]; }
    XF_DAMAGED[0].content = "damaged";
    XF_DAMAGED[6].content = NULL;
    memset(&m, 0, sizeof(m));
    m.name = "repair"; m.a = XF_DAMAGED; m.b = XF_FIXED; m.n = NX; m.seq_a = 2; m.seq_b = 2;
    run_matrix(&m, &sd, op_repair, &r2, quick);
    report_matrix(&m);

    trel_free(&r1); trel_free(&r2);
    w_free(&s1); w_free(&s2); w_free(&sd);
}

/* hostile or failing disks and neighbours */
static void t_hooks(void)
{
    world s1, w, t;
    trel r1, r2;
    unsigned n_ops, found_race = 0, found_armed_loss = 0, found_corrupt = 0;
    int rc;

    make_s1(&s1, &r1);
    build_r2(&r2);
    w_clone(&t, &s1);
    t.fs.ops = 0;
    op_apply(&t, &r2);
    n_ops = t.fs.ops;
    w_free(&t);

    /* the disk stores a different byte than it was given, whichever write it is */
    for (unsigned k = 1; k <= 40; k++)
    {
        w_clone(&w, &s1);
        w.fs.corrupt_write = k;
        rc = op_apply(&w, &r2);
        if (rc == NU_E_FILE_HASH)
        {
            found_corrupt++;
            NUT_CHECK(matches(&w.fs, X_OLD, NX) && !any_stage_file(&w) && installed_seq(&w) == 1, "write %u corrupted: nothing changed\n", k);
        }
        else
            NUT_CHECK(rc == NU_OK || rc == NU_E_FS, "write %u corrupted: %s\n", k, nu_code_name(rc));
        w_free(&w);
    }
    NUT_CHECK(found_corrupt >= 10, "corrupt writes noticed by the read-back: %u\n", found_corrupt);

    /* another program replaces a file between the plan and the backup */
    for (unsigned k = 1; k <= n_ops; k++)
    {
        w_clone(&w, &s1);
        w.fs.mut_at = k;
        w.fs.mut_path = "system32/a.dll";
        w.fs.mut_data = "changed by someone else";
        rc = op_apply(&w, &r2);
        if (rc == NU_E_RACE)
        {
            found_race++;
            NUT_CHECK(!any_stage_file(&w) && installed_seq(&w) == 1 && nufs_find(&w.fs, "system32/b.dll")->len == strlen("B1" PAD), "race: refused, nothing half done\n");
        }
        w_free(&w);
    }
    NUT_CHECK(found_race >= 2, "a file changed under the engine is detected: %u points\n", found_race);

    /* after the ARMED record a staged file disappears (or is damaged): the update is undone from the store, wherever the cut was */
    for (unsigned k = 1; k <= n_ops; k++)
    {
        uint8_t *j = NULL;
        size_t jl = 0;
        w_clone(&w, &s1);
        nufs_put_sd(&w.fs, "system32/old.dll", "0a0b0c");
        nufs_put_sd(&w.fs, "system32/a.dll", "aa11");
        w.fs.crash_at = k;
        op_apply(&w, &r2);
        nufs_reboot(&w.fs, FF_KEPT);
        if (w.iface.read(w.iface.ctx, NU_P_JOURNAL, &j, &jl, 1u << 20) == NU_FS_OK)
        {
            char *z = malloc(jl + 1);
            memcpy(z, j, jl); z[jl] = 0;
            if (strstr(z, "\"ARMED\"") && !strstr(z, "\"COMMIT\"") && nufs_find(&w.fs, "bin/new.dll.nitro-new"))
            {
                /* only meaningful while some destination is already final and some is not */
                int done_a = nufs_find(&w.fs, "system32/a.dll")->len == strlen("A2" PAD);
                nufs_put(&w.fs, "bin/new.dll.nitro-new", "x", 1);
                rc = nu_txn_recover(&w.env, NULL);
                found_armed_loss++;
                NUT_CHECK(rc == NU_OK && matches(&w.fs, X_OLD, NX) && installed_seq(&w) == 1 && !any_stage_file(&w),
                          "staged file damaged after ARMED (a.dll done %d): recovery returned %s and went back to release 1\n", done_a, nu_code_name(rc));
                NUT_CHECK(!strcmp(nufs_get_sd(&w.fs, "system32/old.dll"), "0a0b0c") && !strcmp(nufs_get_sd(&w.fs, "system32/a.dll"), "aa11"),
                          "...and the files have the rights they had (a.dll done %d)\n", done_a);
            }
            free(z);
        }
        free(j);
        w_free(&w);
    }
    NUT_CHECK(found_armed_loss >= 1, "cases where a staged file was lost after ARMED: %u\n", found_armed_loss);

    /* recovery re-checks the directories: after a cut, a directory that others can write in stops it with nothing written; once trusted again it finishes */
    {
        unsigned refused = 0, finished = 0, per_dir[4] = { 0, 0, 0, 0 };
        static const char *const dirs[] = { "system32", "bin", "", "system32/nitro" };
        for (unsigned k = 1; k <= n_ops; k += 3)
            for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
            {
                w_clone(&w, &s1);
                w.fs.crash_at = k;
                op_apply(&w, &r2);
                nufs_reboot(&w.fs, FF_KEPT);
                w.fs.untrusted_dir = dirs[i];
                w.fs.mutations = 0;
                rc = nu_txn_recover(&w.env, NULL);
                if (rc == NU_E_DIR_REFUSED)
                {
                    refused++;
                    per_dir[i]++;
                    NUT_CHECK(w.fs.mutations == 0, "recovery in untrusted '%s' after cut %u: nothing written\n", dirs[i], k);
                    w.fs.untrusted_dir = NULL;
                    rc = nu_txn_recover(&w.env, NULL);
                    finished++;
                    NUT_CHECK(rc == NU_OK && !any_stage_file(&w) && (matches(&w.fs, X_OLD, NX) || matches(&w.fs, X_NEW, NX)),
                              "recovery after the directory is trusted again finishes: %s\n", nu_code_name(rc));
                }
                w_free(&w);
            }
        NUT_CHECK(refused >= 8 && finished == refused, "recovery refused in untrusted directories: %u cases\n", refused);
        for (size_t i = 0; i < 4; i++)      /* every directory on its own: the engine directory is judged first and must not hide the others */
            NUT_CHECK(per_dir[i] >= 3, "recovery refused in untrusted '%s': %u cases\n", dirs[i], per_dir[i]);
    }
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

/* ---- the fake file system itself: what survives a cut ---- */
static void t_fakefs(void)
{
    nufs s, c;
    nu_fs f;
    static const uint8_t d4[4] = { 1, 2, 3, 4 };

    nufs_init(&s);
    f = nufs_iface(&s);
    f.mkdirs(f.ctx, "d");
    f.mkdirs(f.ctx, "e");
    nufs_clone(&c, &s); nufs_reboot(&c, FF_LOST);
    NUT_CHECK(nufs_find(&c, "d") && nufs_find(&c, "e"), "fake fs: directories are durable when mkdirs returns\n");
    nufs_free(&c);

    /* a file with flushed data and no directory flush */
    f.write_new(f.ctx, "d/a", d4, 4);
    f.flush(f.ctx, "d/a");
    nufs_clone(&c, &s); nufs_reboot(&c, FF_KEPT_NSLOST);
    NUT_CHECK(!nufs_find(&c, "d/a"), "fake fs: a create is lost when the directory was not flushed\n");
    nufs_free(&c);
    nufs_clone(&c, &s); nufs_reboot(&c, FF_KEPT);
    NUT_CHECK(nufs_find(&c, "d/a") && nufs_find(&c, "d/a")->len == 4, "fake fs: ... and kept by the variant that keeps everything\n");
    nufs_free(&c);
    f.flush_dir(f.ctx, "d");
    nufs_clone(&c, &s); nufs_reboot(&c, FF_LOST);
    NUT_CHECK(nufs_find(&c, "d/a") && nufs_find(&c, "d/a")->len == 4, "fake fs: flush_dir makes the create durable, flush the data\n");
    nufs_free(&c);

    /* entry durable, data never flushed: empty after the cut */
    f.write_new(f.ctx, "d/n", d4, 4);
    f.flush_dir(f.ctx, "d");
    nufs_clone(&c, &s); nufs_reboot(&c, FF_LOST);
    NUT_CHECK(nufs_find(&c, "d/n") && nufs_find(&c, "d/n")->len == 0, "fake fs: a durable name without flushed data is empty after the cut\n");
    nufs_free(&c);
    f.remove(f.ctx, "d/n");
    f.flush_dir(f.ctx, "d");

    /* a rename that is not flushed */
    f.rename(f.ctx, "d/a", "d/b");
    NUT_CHECK(nufs_npending(&s) == 1, "fake fs: one unflushed operation (%u)\n", (unsigned)nufs_npending(&s));
    nufs_clone(&c, &s); nufs_reboot(&c, FF_LOST);
    NUT_CHECK(nufs_find(&c, "d/a") && !nufs_find(&c, "d/b"), "fake fs: an unflushed rename is lost\n");
    nufs_free(&c);
    nufs_clone(&c, &s); nufs_reboot(&c, FF_LOST_NSKEPT);
    NUT_CHECK(!nufs_find(&c, "d/a") && nufs_find(&c, "d/b"), "fake fs: ... or kept\n");
    nufs_free(&c);
    f.flush_dir(f.ctx, "e");                             /* another directory: does not help */
    NUT_CHECK(nufs_npending(&s) == 1, "fake fs: flushing another directory flushes nothing here\n");

    /* independent loss and reordering: three creates, then a rename; each kept or lost on its own */
    f.write_new(f.ctx, "d/x", d4, 4);
    f.write_new(f.ctx, "d/y", d4, 4);
    f.write_new(f.ctx, "d/z", d4, 4);
    nufs_clone(&c, &s); nufs_reboot(&c, FF_TORN);        /* keeps the 1st and 3rd unflushed operation: the rename and the create of y */
    NUT_CHECK(nufs_find(&c, "d/b") && !nufs_find(&c, "d/x") && nufs_find(&c, "d/y") && !nufs_find(&c, "d/z"), "fake fs: operations survive independently (1st and 3rd)\n");
    nufs_free(&c);
    nufs_clone(&c, &s); nufs_reboot(&c, FF_ZERO);        /* keeps the 2nd and 4th: the creates of x and z survive, the rename before them does not */
    NUT_CHECK(nufs_find(&c, "d/a") && !nufs_find(&c, "d/b") && nufs_find(&c, "d/x") && !nufs_find(&c, "d/y") && nufs_find(&c, "d/z"),
              "fake fs: a later operation survives an earlier one that was lost\n");
    nufs_free(&c);
    nufs_free(&s);
}

/* ---- rows outside the matrix ---- */
static const char USER_EDIT[] = "edited by another program";

static int content_is(const nufs *fs, const char *dest, const char *content)
{
    const ff_ino *f = nufs_find(fs, dest);
    if (!content) return f == NULL;
    return f && !f->is_dir && f->len == strlen(content) && !memcmp(f->data, content, f->len);
}

/* the disk fits the installed record, except for the one file another program changed */
static int disk_fits_record(world *w, const char *edited)
{
    int seq = installed_seq(w);
    const expect *e = seq == 2 ? X_NEW : seq == 1 ? X_OLD : NULL;
    nu_txn_report rep;
    int good = 1;

    if (!e) return 0;
    for (size_t i = 0; i < NX; i++)
    {
        int g = content_is(&w->fs, e[i].dest, e[i].content);
        if (!g && edited && !strcmp(e[i].dest, edited)) g = content_is(&w->fs, edited, USER_EDIT);
        good &= g;
    }
    if (nu_txn_verify(&w->env, &rep) != NU_OK) return 0;
    if (rep.nbad > 1 || (rep.nbad == 1 && (!edited || strcmp(rep.bad[0], edited)))) good = 0;
    nu_txn_report_free(&rep);
    return good;
}

static int journal_has(world *w, const char *kind, const char *notkind)
{
    uint8_t *buf = NULL;
    size_t len = 0;
    char *z;
    int r;
    if (w->iface.read(w->iface.ctx, NU_P_JOURNAL, &buf, &len, NU_TXN_MAX_META)) return 0;
    z = malloc(len + 1);
    memcpy(z, buf, len); z[len] = 0; free(buf);
    r = strstr(z, kind) != NULL && (!notkind || !strstr(z, notkind));
    free(z);
    return r;
}

/* a program changes one updated file between the power cut and recovery, at every cut point of an apply */
static void t_changed_after_cut(int quick)
{
    static const char *const edited[] = { "system32/a.dll", "bin/new.dll", "system32/old.dll", "win.ini" };
    static const int variants[] = { FF_KEPT, FF_LOST_NSKEPT, FF_KEPT_NSLOST, FF_TORN };
    world s1, t;
    trel r1, r2;
    unsigned n_ops, runs = 0, bad = 0, in_meta = 0, left = 0, forward_seen = 0;

    make_s1(&s1, &r1);
    build_r2(&r2);
    w_clone(&t, &s1);
    t.fs.ops = 0;
    op_apply(&t, &r2);
    n_ops = t.fs.ops;
    w_free(&t);

    for (size_t e = 0; e < sizeof(edited) / sizeof(edited[0]); e++)
        for (size_t vi = 0; vi < sizeof(variants) / sizeof(variants[0]); vi++)
            for (unsigned k = 1; k <= n_ops; k++)
            {
                world w;
                nu_txn_result res;
                int rc, meta_window;

                if (quick && (k % 2) && vi > 1) continue;
                w_clone(&w, &s1);
                w.fs.ops = 0;
                w.fs.crash_at = k;
                op_apply(&w, &r2);
                nufs_reboot(&w.fs, variants[vi]);
                meta_window = journal_has(&w, "FILESDONE", "COMMIT");
                nufs_put(&w.fs, edited[e], USER_EDIT, strlen(USER_EDIT));
                memset(&res, 0, sizeof(res));
                rc = nu_txn_recover(&w.env, &res);
                runs++;
                if (rc != NU_OK || any_stage_file(&w) || !disk_fits_record(&w, edited[e]) ||
                    (installed_seq(&w) == 2 && !strcmp(edited[e], "system32/old.dll") && !content_is(&w.fs, edited[e], USER_EDIT)))   /* a removal never deletes a file that is not what the plan saw */
                {
                    if (++bad < 4) printf("  changed-after-cut: %s, cut %u, variant %d: rc %s, record %d does not fit the disk\n", edited[e], k, variants[vi], nu_code_name(rc), installed_seq(&w));
                }
                else
                {
                    in_meta += meta_window;
                    left += res.nleft ? 1 : 0;
                    forward_seen += installed_seq(&w) == 2;
                    w.fs.mutations = 0;
                    rc = nu_txn_recover(&w.env, NULL);
                    if (rc != NU_OK || w.fs.mutations) bad++;
                }
                w_free(&w);
            }
    NUT_CHECK(bad == 0, "a file changed between a power cut and recovery: %u of %u runs leave a record that does not fit the disk\n", bad, runs);
    NUT_CHECK(in_meta >= 8, "...and the cut falls between FILESDONE and COMMIT in %u runs\n", in_meta);
    NUT_CHECK(left >= 4 && forward_seen >= 8, "...the change is left alone in %u runs, the update finished in %u\n", left, forward_seen);
    printf("  changed-after-cut: %u runs, %u in the bookkeeping window, %u left a changed file alone\n", runs, in_meta, left);
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

/* files in use: a later change to an already renamed file does not undo the update (every kind of loss at the reboot) */
static void t_pending_then_changed(void)
{
    world w, s1;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    int rc;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    for (int v = 0; v < FF_NVARIANT; v++)
    {
        w_clone(&w, &s1);
        nufs_set_busy(&w.fs, "system32/b.dll", 1);
        rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
        NUT_CHECK(rc == NU_OK && res.state == NU_TX_PENDING && installed_seq(&w) == 1, "b.dll in use: pending, record not changed: %s\n", nu_code_name(rc));
        nu_txn_result_free(&res);
        NUT_CHECK(content_is(&w.fs, "system32/a.dll", "A2" PAD), "a.dll is already the new one\n");
        nufs_reboot(&w.fs, v);                           /* the next boot: nothing holds b.dll */
        nufs_put(&w.fs, "system32/a.dll", USER_EDIT, strlen(USER_EDIT));     /* a program writes to the file the update already replaced */
        memset(&res, 0, sizeof(res));
        rc = nu_txn_recover(&w.env, &res);
        NUT_CHECK(rc == NU_OK && res.state == NU_TX_COMMITTED && installed_seq(&w) == 2 && !any_stage_file(&w), "recovery finishes the update (variant %d): %s state %d\n", v, nu_code_name(rc), res.state);
        NUT_CHECK(content_is(&w.fs, "system32/b.dll", "B2" PAD) && disk_fits_record(&w, "system32/a.dll"), "record and disk agree (variant %d)\n", v);
        if (v == FF_KEPT)
            NUT_CHECK(res.nleft == 1 && content_is(&w.fs, "system32/a.dll", USER_EDIT), "the changed file is left alone and counted\n");
        w_free(&w);
    }
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

/* a file in use in one directory, files already renamed in others; it is freed in the same boot and recovery finishes; then the power goes at every
 * point and the machine comes back with every kind of loss: the record and the disk must agree */
static void t_pending_freed_same_boot(void)
{
    world s1, p;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    unsigned runs = 0, bad = 0;
    int rc;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    w_clone(&p, &s1);
    nufs_set_busy(&p.fs, "win.ini", 1);                  /* the system directory; the renamed files are in system32 and bin */
    rc = nu_txn_apply(&p.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.state == NU_TX_PENDING && nufs_find(&p.fs, "win.ini.nitro-new") && content_is(&p.fs, "system32/a.dll", "A2" PAD), "pending with files already renamed elsewhere (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    nufs_set_busy(&p.fs, "win.ini", 0);                  /* freed in the same boot */
    {
        world q;
        unsigned n2;
        w_clone(&q, &p);
        q.fs.ops = 0;
        nu_txn_recover(&q.env, NULL);
        n2 = q.fs.ops;
        w_free(&q);
        for (unsigned k2 = 1; k2 <= n2 + 1; k2++)
            for (int v = 0; v < FF_NVARIANT; v++)
            {
                w_clone(&q, &p);
                q.fs.ops = 0;
                q.fs.crash_at = k2;
                nu_txn_recover(&q.env, NULL);
                nufs_reboot(&q.fs, v);
                rc = nu_txn_recover(&q.env, NULL);
                runs++;
                if (rc != NU_OK || !matches(&q.fs, X_NEW, NX) || installed_seq(&q) != 2 || any_stage_file(&q))
                    if (++bad < 4) printf("  pending-freed: cut %u variant %d: rc %s seq %d\n", k2, v, nu_code_name(rc), installed_seq(&q));
                w_free(&q);
            }
    }
    NUT_CHECK(bad == 0 && runs > 50, "freed in the same boot, then a cut with lost metadata at every point: %u runs, %u wrong\n", runs, bad);
    w_free(&p);
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

/* a damaged staged file after ARMED sends recovery into the rollback: with a cut and a lost-metadata reboot at every point of that rollback too */
static void t_rollback_cuts(int quick)
{
    static const char *const staged[] = { "system32/a.dll", "system32/b.dll", "win.ini", "bin/new.dll" };
    world s1, t;
    trel r1, r2;
    unsigned n_ops, runs = 0, bad = 0, damaged = 0, nv = quick ? 4 : FF_NVARIANT;

    make_s1(&s1, &r1);
    build_r2(&r2);
    w_clone(&t, &s1);
    t.fs.ops = 0;
    op_apply(&t, &r2);
    n_ops = t.fs.ops;
    w_free(&t);

    for (unsigned v1 = 0; v1 < nv; v1++)
        for (unsigned k = 1; k <= n_ops; k++)
        {
            world p;
            char sp[96];
            int found = 0;

            w_clone(&p, &s1);
            p.fs.ops = 0;
            p.fs.crash_at = k;
            op_apply(&p, &r2);
            nufs_reboot(&p.fs, v1);
            if (!journal_has(&p, "\"ARMED\"", "\"FILESDONE\""))
            {
                w_free(&p);
                continue;
            }
            for (size_t i = 0; i < sizeof(staged) / sizeof(staged[0]) && !found; i++)
            {
                snprintf(sp, sizeof(sp), "%s" NU_STAGE_SUFFIX, staged[i]);
                if (nufs_find(&p.fs, sp)) { nufs_put(&p.fs, sp, "x", 1); found = 1; }
            }
            if (!found)
            {
                w_free(&p);
                continue;
            }
            damaged++;
            {
                unsigned n2;
                world q;
                w_clone(&q, &p);
                q.fs.ops = 0;
                nu_txn_recover(&q.env, NULL);
                n2 = q.fs.ops;
                w_free(&q);
                for (unsigned v2 = 0; v2 < nv; v2++)
                    for (unsigned k2 = 1; k2 <= n2 + 1; k2++)
                    {
                        int rc;
                        if (quick && (k2 % 3) != 1 && k2 != n2) continue;
                        w_clone(&q, &p);
                        q.fs.ops = 0;
                        q.fs.crash_at = k2;
                        nu_txn_recover(&q.env, NULL);
                        nufs_reboot(&q.fs, (int)v2);
                        rc = nu_txn_recover(&q.env, NULL);
                        runs++;
                        if (rc != NU_OK || !matches(&q.fs, X_OLD, NX) || installed_seq(&q) != 1 || any_stage_file(&q))
                        {
                            if (++bad < 4) printf("  rollback-cuts: cut %u variant %u, then cut %u variant %u: rc %s seq %d\n", k, v1, k2, v2, nu_code_name(rc), installed_seq(&q));
                        }
                        w_free(&q);
                    }
            }
            w_free(&p);
        }
    NUT_CHECK(bad == 0 && damaged >= 6, "rollback after a damaged staged file, cut again at every point: %u runs from %u starting points, %u wrong\n", runs, damaged, bad);
    printf("  rollback-cuts: %u runs from %u starting points\n", runs, damaged);
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

static void put_text(world *w, const char *path, const char *text) { nufs_put(&w->fs, path, text, strlen(text)); }

static void t_engine_rules(void)
{
    world w, s1, s2;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_report rep;
    nu_txn_blobs b;
    int rc;
    size_t objs;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    w_clone(&s2, &s1);
    nu_txn_apply(&s2.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    nufs_reboot(&s2.fs, FF_KEPT);

    /* a missing directory flush is a refusal, not an assumption */
    w_clone(&w, &s1);
    w.iface.flush_dir = NULL;
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_FS && matches(&w.fs, X_OLD, NX) && !any_stage_file(&w) && installed_seq(&w) == 1, "no flush_dir: refused before any file changes: %s\n", nu_code_name(rc));
    w_free(&w);

    /* a damaged manifest in the store never blocks anything */
    objs = store_objects(&s2);
    NUT_CHECK(objs == 4, "store has %u objects\n", (unsigned)objs);
    w_clone(&w, &s2);
    put_text(&w, NU_P_LAST, "{ not json");
    memset(&res, 0, sizeof(res));
    rc = nu_txn_recover(&w.env, &res);
    NUT_CHECK(rc == NU_OK && res.gc_skipped && store_objects(&w) == objs, "damaged last.json: recovery succeeds, nothing is deleted, the result says so: %s skipped %d objects %u\n", nu_code_name(rc), res.gc_skipped, (unsigned)store_objects(&w));
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.noop, "damaged last.json: apply still works: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    rc = nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_E_STORE, "...and rollback refuses on its own account: %s\n", nu_code_name(rc));
    w_free(&w);
    w_clone(&w, &s2);
    put_text(&w, NU_P_REPAIRED, "[1,2,3]");
    memset(&res, 0, sizeof(res));
    rc = nu_txn_recover(&w.env, &res);
    NUT_CHECK(rc == NU_OK && res.gc_skipped && store_objects(&w) == objs, "damaged repaired.json: recovery succeeds, nothing is deleted: %s\n", nu_code_name(rc));
    w_free(&w);

    /* an installed record with a key that is not a destination */
    {
        static const char *const keys[] = { "../evil.dll", "system32/nitro/journal", "c:/x.dll", "/abs.dll", "a//b.dll", "system32/x.nitro-new" };
        char rec[400];
        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        {
            w_clone(&w, &s1);
            snprintf(rec, sizeof(rec), "{\"v\":1,\"seq\":1,\"os\":\"t\",\"files\":{\"%s\":{\"h\":\"%064x\",\"c\":\"u\"}}}", keys[i], 0);
            put_text(&w, NU_P_INSTALLED, rec);
            rc = nu_txn_verify(&w.env, &rep);
            NUT_CHECK(rc == NU_E_STORE, "record key '%s': verify refuses (%s)\n", keys[i], nu_code_name(rc));
            rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
            NUT_CHECK(rc == NU_E_STORE && matches(&w.fs, X_OLD, NX), "record key '%s': apply refuses, nothing changes (%s)\n", keys[i], nu_code_name(rc));
            w_free(&w);
        }
    }

    /* the free space must be known */
    w_clone(&w, &s1);
    w.fs.free_space_error = 1;
    w_bind(&w);
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_NOSPACE && matches(&w.fs, X_OLD, NX) && w.fs.mutations == 0 && !strcmp(res.offender, "(free space unknown)"), "free_space fails: refused, says why (%s '%s')\n", nu_code_name(rc), res.offender);
    w_free(&w);
    w_clone(&w, &s1);
    w.fs.no_free_space = 1;
    w_bind(&w);
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_NOSPACE && w.fs.mutations == 0, "no free_space method: refused (%s)\n", nu_code_name(rc));
    w_free(&w);

    /* the block size of the medium must be known and not larger than the journal padding */
    {
        static const unsigned bad[] = { 8192, 65536, 3000, 4097 };
        static const unsigned good[] = { 512, 1024, 2048, 4096 };
        for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        {
            w_clone(&w, &s1);
            w.fs.block_bytes = bad[i];
            w_bind(&w);
            w.fs.mutations = 0;
            rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
            NUT_CHECK(rc == NU_E_FS && w.fs.mutations == 0 && matches(&w.fs, X_OLD, NX) && strstr(res.offender, "block size"), "block size %u: refused, says why (%s '%s')\n", bad[i], nu_code_name(rc), res.offender);
            w_free(&w);
        }
        for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++)
        {
            w_clone(&w, &s1);
            w.fs.block_bytes = good[i];
            w_bind(&w);
            rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
            NUT_CHECK(rc == NU_OK && matches(&w.fs, X_NEW, NX), "block size %u: applies (%s)\n", good[i], nu_code_name(rc));
            nu_txn_result_free(&res);
            w_free(&w);
        }
        w_clone(&w, &s1);
        w.fs.block_size_error = 1;
        w_bind(&w);
        w.fs.mutations = 0;
        rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
        NUT_CHECK(rc == NU_E_FS && w.fs.mutations == 0 && matches(&w.fs, X_OLD, NX), "block_size fails: refused (%s)\n", nu_code_name(rc));
        w_free(&w);
        w_clone(&w, &s1);
        w.fs.no_block_size = 1;
        w_bind(&w);
        w.fs.mutations = 0;
        rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
        NUT_CHECK(rc == NU_E_FS && w.fs.mutations == 0, "no block_size method: refused (%s)\n", nu_code_name(rc));
        w_free(&w);
    }

    /* sizes: a file above the cap, and sizes that would wrap the sum */
    {
        static const uint64_t big[] = { (uint64_t)NU_TXN_MAX_FILE + 1, (uint64_t)1 << 62, ~(uint64_t)0 };
        for (size_t i = 0; i < sizeof(big) / sizeof(big[0]); i++)
        {
            uint64_t keep0 = r2.files[0].size, keep1 = r2.files[1].size;
            w_clone(&w, &s1);
            r2.files[0].size = big[i];
            r2.files[1].size = big[i];
            w.fs.mutations = 0;
            rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
            NUT_CHECK(rc == NU_E_FILE_SIZE && w.fs.mutations == 0 && matches(&w.fs, X_OLD, NX), "size %llu: refused before anything is written (%s)\n", (unsigned long long)big[i], nu_code_name(rc));
            r2.files[0].size = keep0; r2.files[1].size = keep1;
            w_free(&w);
        }
    }

    /* a plan that could not be read back */
    {
        enum { NBIG = 40000 };
        trel *big = calloc(1, sizeof(*big));
        nu_release rel;
        nu_file *fl = calloc(NBIG, sizeof(nu_file));
        char *names = malloc((size_t)NBIG * 400);
        (void)big;
        memset(&rel, 0, sizeof(rel));
        rel.seq = 9; rel.os_version = "t"; rel.files = fl; rel.nfiles = NBIG;
        for (size_t i = 0; i < NBIG; i++)
        {
            char *d = names + i * 400;
            int n = snprintf(d, 400, "bin/%08zu", i);
            memset(d + n, 'x', 380);
            d[n + 380] = 0;
            fl[i].dest = d;
            fl[i].size = 1;
            strcpy(fl[i].attrs, "A");
        }
        w_clone(&w, &s1);
        w.fs.mutations = 0;
        rc = nu_txn_apply(&w.env, &rel, &b, &res);
        NUT_CHECK(rc == NU_E_TOO_BIG && w.fs.mutations == 0 && matches(&w.fs, X_OLD, NX), "a plan larger than the read cap is refused before anything is written (%s '%s')\n", nu_code_name(rc), res.offender);
        w_free(&w);
        /* just under the cap for the manifest files but over it for the journal record (which carries a few more bytes and must leave room for the rest) */
        rel.nfiles = 34447;
        w_clone(&w, &s1);
        w.fs.mutations = 0;
        rc = nu_txn_apply(&w.env, &rel, &b, &res);
        NUT_CHECK(rc == NU_E_TOO_BIG && w.fs.mutations == 0 && matches(&w.fs, X_OLD, NX), "a plan that fits as a manifest but not as a journal record is refused too (%s '%s')\n", nu_code_name(rc), res.offender);
        w_free(&w);
        free(fl); free(names); free(big);
    }

    /* a volume without access control (FAT): every directory untrusted */
    w_clone(&w, &s1);
    w.fs.untrusted_all = 1;
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_DIR_REFUSED && w.fs.mutations == 0 && matches(&w.fs, X_OLD, NX), "no access control on the volume: apply refused, nothing written (%s)\n", nu_code_name(rc));
    w_free(&w);

    trel_free(&r1); trel_free(&r2); w_free(&s1); w_free(&s2);
}

/* the engine's methods are required, the system directory is the last directory asked, the journal is block aligned, only own bookkeeping is renamed */
static void t_engine_checks(void)
{
    world w, s1;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    int rc;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;

    /* no answer about who can write is a refusal, before anything is written */
    w_clone(&w, &s1);
    w.iface.dir_trusted = NULL;
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_FS && w.fs.mutations == 0 && matches(&w.fs, X_OLD, NX), "no dir_trusted method: refused, nothing written (%s)\n", nu_code_name(rc));
    w_free(&w);
    w_clone(&w, &s1);
    w.iface.flush_dir = NULL;
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_FS && w.fs.mutations == 0, "no flush_dir method: refused before the journal is touched (%s)\n", nu_code_name(rc));
    w_free(&w);

    /* a machine where even the system directory answers "not found": refused, and the walk ends */
    memset(&w, 0, sizeof(w));
    nufs_init(&w.fs);
    w.fs.root_missing = 1;
    w_bind(&w);
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_DIR_REFUSED && w.fs.mutations == 0, "the system directory not found: refused (%s)\n", nu_code_name(rc));
    w_free(&w);

    /* the journal: every record ends on a 4 KiB boundary, and the size is bounded */
    w_clone(&w, &s1);
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    {
        uint8_t *j = NULL;
        size_t jl = 0, nl = 0, aligned = 1, pos = 0;
        NUT_CHECK(rc == NU_OK && w.iface.read(w.iface.ctx, NU_P_JOURNAL, &j, &jl, NU_TXN_MAX_META) == NU_FS_OK, "journal read\n");
        for (size_t i = 0; i < jl; i++)
            if (j[i] == '\n') { nl++; if ((i + 1) % 4096) aligned = 0; pos = i + 1; }
        NUT_CHECK(jl && jl % 4096 == 0 && pos == jl && aligned && nl == 6, "journal records end on 4 KiB boundaries (%u bytes, %u records)\n", (unsigned)jl, (unsigned)nl);
        NUT_CHECK(jl <= 9 * 4096, "an update with a small plan has a journal of at most nine blocks (%u)\n", (unsigned)jl);
        free(j);
    }
    w_free(&w);

    /* only the bookkeeping files of this kind of transaction are renamed: a stale staged repair record is never put in place */
    {
        world t;
        unsigned n_ops, found = 0, bad = 0;
        w_clone(&t, &s1);
        t.fs.ops = 0;
        op_apply(&t, &r2);
        n_ops = t.fs.ops;
        w_free(&t);
        for (unsigned k = 1; k <= n_ops; k++)
        {
            w_clone(&w, &s1);
            w.fs.ops = 0;
            w.fs.crash_at = k;
            op_apply(&w, &r2);
            nufs_reboot(&w.fs, FF_KEPT);
            if (journal_has(&w, "FILESDONE", "COMMIT"))
            {
                found++;
                nufs_put(&w.fs, NU_P_REPAIRED NU_STAGE_SUFFIX, "{\"stale\":1}", 11);
                rc = nu_txn_recover(&w.env, NULL);
                if (rc != NU_OK || nufs_find(&w.fs, NU_P_REPAIRED) || installed_seq(&w) != 2 || !matches(&w.fs, X_NEW, NX)) bad++;
            }
            w_free(&w);
        }
        NUT_CHECK(found >= 1 && bad == 0, "a stale staged repair record is not renamed in by an apply: %u starting points, %u wrong\n", found, bad);
    }

    /* the file system: a cut that loses an append also destroys the flushed bytes of the block it started in */
    {
        nufs s, c;
        nu_fs f;
        uint8_t blk[100];
        memset(blk, 'A', sizeof(blk));
        nufs_init(&s);
        s.damage_block = 1;
        f = nufs_iface(&s);
        f.append(f.ctx, "j", blk, 100);
        f.flush(f.ctx, "j");
        f.flush_dir(f.ctx, "");
        f.append(f.ctx, "j", blk, 100);
        nufs_clone(&c, &s); nufs_reboot(&c, FF_LOST);
        NUT_CHECK(nufs_find(&c, "j") && nufs_find(&c, "j")->len == 100 && nufs_find(&c, "j")->data[0] == 0 && nufs_find(&c, "j")->data[99] == 0, "fake fs: the flushed bytes of the block are destroyed by a lost append\n");
        nufs_free(&c);
        nufs_clone(&c, &s); nufs_reboot(&c, FF_KEPT);
        NUT_CHECK(nufs_find(&c, "j")->len == 200 && nufs_find(&c, "j")->data[0] == 'A', "fake fs: ...and not when the append survives\n");
        nufs_free(&c);
        nufs_free(&s);
    }
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

/* a directory flush that fails, at every one of them, then the machine is recovered and loses power with every kind of loss */
static void t_flush_failures(void)
{
    world s1, w, c;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    unsigned total, runs = 0, bad = 0;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    w_clone(&w, &s1);
    w.fs.ndirflush = 0;
    op_apply(&w, &r2);
    total = w.fs.ndirflush;
    w_free(&w);
    for (unsigned n = 1; n <= total; n++)
    {
        w_clone(&w, &s1);
        w.fs.ndirflush = 0;
        w.fs.flushdir_fail_at = n;
        nu_txn_apply(&w.env, &r2.rel, &b, &res);
        nu_txn_result_free(&res);
        w.fs.flushdir_fail_at = 0;
        nu_txn_recover(&w.env, NULL);                    /* the next run of the engine (no power loss yet) ... */
        for (int v = 0; v < FF_NVARIANT; v++)
        {
            int rc, seq, good;
            w_clone(&c, &w);
            nufs_reboot(&c.fs, v);                       /* ... and then the power goes, with every kind of loss */
            rc = nu_txn_recover(&c.env, NULL);
            seq = installed_seq(&c);
            good = rc == NU_OK && !any_stage_file(&c) && ((seq == 1 && matches(&c.fs, X_OLD, NX)) || (seq == 2 && matches(&c.fs, X_NEW, NX)));
            runs++;
            if (!good && ++bad < 4) printf("  flush-failures: flush %u failed, variant %d: rc %d seq %d\n", n, v, rc, seq);
            w_free(&c);
        }
        w_free(&w);
    }
    NUT_CHECK(total >= 10 && bad == 0, "a failing directory flush (each of %u), then recovery and every kind of loss: %u runs, %u wrong\n", total, runs, bad);
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

/* A journal that ends in RBSTART: recovery found an armed update it could not carry forward (a staged file is gone) and was cut off while rolling it back.
 * The boot-time step must finish the roll-back: the peek says so, and the files end as release 1. */
static void t_boot_rbstart(void)
{
    world s1, base, w;
    trel r1, r2;
    nu_txn_blobs b;
    nu_txn_result res;
    char kind[16], found[200];
    unsigned n_ops, found_rb = 0, finished = 0;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    w_clone(&w, &s1); w.fs.ops = 0;
    nu_txn_apply(&w.env, &r2.rel, &b, &res); nu_txn_result_free(&res);
    n_ops = w.fs.ops;
    w_free(&w);
    for (unsigned k = 1; k <= n_ops + 1; k++)       /* the cut right after the ARMED record */
    {
        w_clone(&base, &s1); base.fs.ops = 0; base.fs.crash_at = k;
        nu_txn_apply(&base.env, &r2.rel, &b, &res); nu_txn_result_free(&res);
        nufs_reboot(&base.fs, FF_KEPT);
        journal_last_kind(&base, kind, sizeof(kind));
        if (strcmp(kind, "ARMED") || !nufs_any_suffix(&base.fs, NU_STAGE_SUFFIX, found, sizeof(found)))
        {
            w_free(&base);
            continue;
        }
        base.iface.remove(base.iface.ctx, found);       /* a staged file that is gone: the update cannot go forward */
        w_clone(&w, &base); w.fs.ops = 0;
        nu_txn_recover(&w.env, NULL);
        {
            unsigned n2 = w.fs.ops;
            w_free(&w);
            for (unsigned k2 = 1; k2 <= n2 + 1; k2++)
            {
                int needed = -1, rc;
                world q;

                w_clone(&q, &base); q.fs.ops = 0; q.fs.crash_at = k2;
                nu_txn_recover(&q.env, NULL);
                nufs_reboot(&q.fs, FF_KEPT);
                journal_last_kind(&q, kind, sizeof(kind));
                if (strcmp(kind, "RBSTART"))
                {
                    w_free(&q);
                    continue;
                }
                found_rb++;
                rc = nu_txn_boot_pending(&q.env, &needed);
                NUT_CHECK(rc == NU_OK && needed == 1, "a journal that ends in RBSTART is work for the boot-time step (%s, needed %d)\n", nu_code_name(rc), needed);
                rc = nu_txn_recover(&q.env, NULL);
                journal_last_kind(&q, kind, sizeof(kind));
                if (rc == NU_OK && !strcmp(kind, "RBDONE") && matches(&q.fs, X_OLD, NX) && installed_seq(&q) == 1)
                    finished++;
                w_free(&q);
            }
        }
        w_free(&base);
        break;
    }
    NUT_CHECK(found_rb > 0, "a cut inside the roll-back of an armed update exists (%u)\n", found_rb);
    NUT_CHECK(found_rb == finished, "the roll-back is finished after every such cut (%u of %u)\n", finished, found_rb);
    w_free(&s1);
    trel_free(&r1); trel_free(&r2);
}

/* the rights of a replaced file stay with it, a removed file gets them back by a rollback, a file that is not there before keeps the rights of a new one,
 * and a file whose rights cannot be read stops the plan with nothing written */
static void t_rights(void)
{
    world w, s1;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    int rc;
    static const char RA[] = "aa11", RB[] = "bb22", RO[] = "0a0b0c";

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    nufs_put_sd(&s1.fs, "system32/a.dll", RA);
    nufs_put_sd(&s1.fs, "system32/b.dll", RB);
    nufs_put_sd(&s1.fs, "system32/old.dll", RO);
    w_clone(&w, &s1);
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.state == NU_TX_COMMITTED, "apply with files that have rights of their own: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    NUT_CHECK(!strcmp(nufs_get_sd(&w.fs, "system32/a.dll"), RA) && !strcmp(nufs_get_sd(&w.fs, "system32/b.dll"), RB), "a replaced file has the rights of the one it replaced\n");
    NUT_CHECK(!strcmp(nufs_get_sd(&w.fs, "bin/new.dll"), "d0"), "a file that is new has the rights of a new file\n");
    NUT_CHECK(nufs_get_sd(&w.fs, "system32/old.dll") == NULL, "the removed file is gone\n");
    rc = nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_OK && matches(&w.fs, X_OLD, NX), "rollback: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    NUT_CHECK(nufs_get_sd(&w.fs, "system32/old.dll") && !strcmp(nufs_get_sd(&w.fs, "system32/old.dll"), RO), "the file the update removed comes back with the rights it had\n");
    NUT_CHECK(!strcmp(nufs_get_sd(&w.fs, "system32/a.dll"), RA), "...and a replaced one keeps its own\n");
    rc = nu_txn_rollback(&w.env, &res);                 /* redo: the removal again, then back again */
    NUT_CHECK(rc == NU_OK && matches(&w.fs, X_NEW, NX), "redo: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    rc = nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_OK && nufs_get_sd(&w.fs, "system32/old.dll") && !strcmp(nufs_get_sd(&w.fs, "system32/old.dll"), RO), "and again: still the rights it had\n");
    nu_txn_result_free(&res);
    w_free(&w);

    /* a file whose rights cannot be read: nothing is replaced, nothing is written, no fallback to the rights of the staged file */
    for (size_t k = 0; k < 3; k++)
    {
        static const char *const bad[] = { "system32/a.dll", "system32/b.dll", "system32/old.dll" };

        w_clone(&w, &s1);
        w.fs.sd_fail_path = bad[k];
        w.fs.mutations = 0;
        rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
        NUT_CHECK(rc == NU_E_FS && w.fs.mutations == 0 && matches(&w.fs, X_OLD, NX) && installed_seq(&w) == 1,
                  "rights of %s unreadable: stopped, nothing written (%s, %u writes)\n", bad[k], nu_code_name(rc), w.fs.mutations);
        nu_txn_result_free(&res);
        w_free(&w);
    }
    /* a rollback is cut after it removed a file, then one of its staged files is damaged: it is undone, which makes the file again with the rights it had.
     * Release 3 makes a new file first in its list, so that the rollback removes it before it puts the next file back. */
    {
        unsigned cases = 0, nops;
        world t, s2;
        trel r3;
        nu_txn_blobs b3;

        trel_init(&r3, 3);
        trel_add(&r3, "bin/first.dll", "F3" PAD, 0);
        trel_add(&r3, "system32/a.dll", "A3" PAD, 0);
        b3.get = blob_get; b3.ctx = &r3;
        w_clone(&s2, &s1);
        rc = nu_txn_apply(&s2.env, &r3.rel, &b3, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_OK, "release 3 for the rollback cuts: %s\n", nu_code_name(rc));
        nufs_put_sd(&s2.fs, "bin/first.dll", "cc33");
        s2.fs.ops = 0;
        w_clone(&t, &s2);
        t.fs.ops = 0;
        nu_txn_rollback(&t.env, &res);
        nu_txn_result_free(&res);
        nops = t.fs.ops;
        w_free(&t);
        for (unsigned k = 1; k <= nops; k++)
        {
            int needed = 0;

            w_clone(&w, &s2);
            w.fs.crash_at = k;
            nu_txn_rollback(&w.env, &res);
            nu_txn_result_free(&res);
            nufs_reboot(&w.fs, FF_KEPT);
            if (nu_txn_boot_pending(&w.env, &needed) == NU_OK && needed && !nufs_find(&w.fs, "bin/first.dll") && nufs_find(&w.fs, "system32/a.dll.nitro-new"))
            {
                nufs_put(&w.fs, "system32/a.dll.nitro-new", "x", 1);
                if (cases < 3)
                {
                    /* the undo itself is stopped at each of its operations: the file that comes back is never there with the rights of a new file,
                     * and the recovery after that gives it the rights it had */
                    unsigned n2;
                    world u;

                    w_clone(&u, &w);
                    u.fs.ops = 0;
                    nu_txn_recover(&u.env, NULL);
                    n2 = u.fs.ops;
                    w_free(&u);
                    for (unsigned j = 1; j <= n2; j++)
                    {
                        const char *sd2;

                        w_clone(&u, &w);
                        u.fs.ops = 0;
                        u.fs.crash_at = j;
                        nu_txn_recover(&u.env, NULL);
                        nufs_reboot(&u.fs, FF_KEPT);
                        sd2 = nufs_get_sd(&u.fs, "bin/first.dll");
                        NUT_CHECK(!nufs_find(&u.fs, "bin/first.dll") || !strcmp(sd2, "cc33"), "undo cut %u at its operation %u: the file is not there or has its rights (%s)\n", k, j, sd2 ? sd2 : "gone");
                        rc = nu_txn_recover(&u.env, NULL);
                        sd2 = nufs_get_sd(&u.fs, "bin/first.dll");
                        NUT_CHECK(rc == NU_OK && nufs_find(&u.fs, "bin/first.dll") && sd2 && !strcmp(sd2, "cc33"), "undo cut %u at its operation %u, then finished: the file has its rights (%s)\n", k, j, nu_code_name(rc));
                        w_free(&u);
                    }
                }
                rc = nu_txn_recover(&w.env, NULL);
                cases++;
                NUT_CHECK(rc == NU_OK && nufs_find(&w.fs, "bin/first.dll") && nufs_get_sd(&w.fs, "bin/first.dll") && !strcmp(nufs_get_sd(&w.fs, "bin/first.dll"), "cc33"),
                          "the rollback undone after it removed a file (cut %u): the file is back with its rights (%s)\n", k, nu_code_name(rc));
            }
            w_free(&w);
        }
        NUT_CHECK(cases >= 1, "cases where the rollback had removed a file and a staged file was lost: %u\n", cases);
        trel_free(&r3);
        w_free(&s2);
    }
    /* a stop at any point of a rollback or of its redo, with the file the update removed made again: at no moment is it there with the rights of a new
     * file (before the recovery that follows and after it), and the recovery gives it the rights it had */
    for (int pass = 0; pass < 2; pass++)
    {
        unsigned nops, seen = 0;
        world t, s3;

        w_clone(&s3, &s1);
        rc = nu_txn_apply(&s3.env, &r2.rel, &b, &res);
        nu_txn_result_free(&res);
        if (pass)
        {
            rc = rc ? rc : nu_txn_rollback(&s3.env, &res);      /* the state that the redo starts from: rolled back */
            nu_txn_result_free(&res);
        }
        NUT_CHECK(rc == NU_OK, "state for the rollback sweep (%d): %s\n", pass, nu_code_name(rc));
        s3.fs.ops = 0;
        w_clone(&t, &s3);
        nu_txn_rollback(&t.env, &res);
        nu_txn_result_free(&res);
        nops = t.fs.ops;
        w_free(&t);
        for (unsigned k = 1; k <= nops; k++)
        {
            const char *sd;

            w_clone(&w, &s3);
            w.fs.crash_at = k;
            nu_txn_rollback(&w.env, &res);
            nu_txn_result_free(&res);
            nufs_reboot(&w.fs, FF_KEPT);
            sd = nufs_get_sd(&w.fs, "system32/old.dll");
            NUT_CHECK(!sd || !strcmp(sd, RO) || (pass == 1 && !strcmp(sd, "d0") && !nufs_find(&w.fs, "system32/old.dll")), "rollback sweep %d cut %u: the file is not there or has its rights, never a new file's (%s)\n", pass, k, sd ? sd : "gone");
            if (sd)
                seen++;
            rc = nu_txn_recover(&w.env, NULL);
            sd = nufs_get_sd(&w.fs, "system32/old.dll");
            NUT_CHECK(rc == NU_OK, "rollback sweep %d cut %u: recovery %s\n", pass, k, nu_code_name(rc));
            NUT_CHECK(!sd || !strcmp(sd, RO), "rollback sweep %d cut %u: after recovery the file has the rights it had (%s)\n", pass, k, sd ? sd : "gone");
            w_free(&w);
        }
        NUT_CHECK(pass || seen >= 1, "rollback sweep: the file was seen made again in %u cuts\n", seen);
        w_free(&s3);
    }
    /* no way to read or give rights: refused before anything is written */
    w_clone(&w, &s1);
    w.iface.rename_sd = NULL;
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_FS && w.fs.mutations == 0, "no rename_sd method: refused (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);
    w_clone(&w, &s1);
    w.iface.get_sd = NULL;
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_FS && w.fs.mutations == 0, "no get_sd method: refused (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);
    w_clone(&w, &s1);
    w.iface.set_sd = NULL;
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_E_FS && w.fs.mutations == 0, "no set_sd method: refused (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

/* ---- records that parse and are hostile: the rules of a plan are applied again to what is read back ---- */

/* the journal j with the first occurrence of from in its first record (the plan) changed to to, every record sealed again (what a program that can
 * compute the chain would write). from "" changes nothing. */
static uint8_t *forge_journal(const uint8_t *j, size_t jl, const char *from, const char *to, size_t *outl, int *changed)
{
    char prev[65], hx[65];
    uint8_t *o = malloc(jl + strlen(to) + 4096 + 16);
    size_t len = 0, pos = 0;
    int first = 1;

    memset(prev, '0', 64); prev[64] = 0;
    *changed = 0;
    while (pos < jl)
    {
        const uint8_t *nl = memchr(j + pos, '\n', jl - pos);
        size_t ll, bl, tab = 0;
        char *body;
        nu_sha256 c;
        uint8_t h[32];
        size_t used, pad;

        if (!nl) break;
        ll = (size_t)(nl - (j + pos));
        while (ll && j[pos + ll - 1] == ' ') ll--;
        for (size_t i = ll; i > 0; i--) if (j[pos + i - 1] == '\t') { tab = i - 1; break; }
        bl = tab;
        body = malloc(bl + strlen(to) + 8);
        memcpy(body, j + pos, bl); body[bl] = 0;
        if (first && from[0])
        {
            char *at = strstr(body, from);
            if (at)
            {
                size_t fl = strlen(from), tl = strlen(to);
                memmove(at + tl, at + fl, strlen(at + fl) + 1);
                memcpy(at, to, tl);
                bl = strlen(body);
                *changed = 1;
            }
        }
        first = 0;
        nu_sha256_init(&c); nu_sha256_update(&c, prev, 64); nu_sha256_update(&c, body, bl); nu_sha256_final(&c, h);
        nu_hex(h, 32, hx);
        memcpy(o + len, body, bl); len += bl;
        o[len++] = '\t';
        memcpy(o + len, hx, 64); len += 64;
        used = (len + 1) % 4096; pad = used ? 4096 - used : 0;
        memset(o + len, ' ', pad); len += pad;
        o[len++] = '\n';
        memcpy(prev, hx, 65);
        free(body);
        pos = (size_t)(nl - j) + 1;
    }
    *outl = len;
    return o;
}

static void t_hostile_records(void)
{
    world s1, armed, w;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    int found = 0, rc;
    static const struct { const char *name, *from, *to, *from2, *to2; } v[] =
    {
        { "a file of the built-in boot-critical list", "\"d\":\"bin/new.dll\"", "\"d\":\"system32/smss.exe\"" },
        { "a directory no release may change", "\"d\":\"bin/new.dll\"", "\"d\":\"nodir/sub/new.dll\"" },
        { "the same file twice", "\"d\":\"bin/new.dll\"", "\"d\":\"system32/a.dll\"" },
        { "the same file twice in another case", "\"d\":\"bin/new.dll\"", "\"d\":\"SYSTEM32/A.DLL\"" },
        { "a config entry for a program", "\"d\":\"bin/new.dll\",\"o\":\"\",\"n\":", "\"d\":\"bin/new.dll\",\"c\":\"c\",\"o\":\"\",\"n\":" },
        { "a file that is a program marked config", "\"c\":\"u\"", "\"c\":\"c\"" },
        { "rights for a state the entry does not have", "\"d\":\"bin/new.dll\"", "\"so\":\"aa11\",\"d\":\"bin/new.dll\"" },
        { "rights the backend would not give", "\"so\":\"aa11\"", "\"so\":\"bb99\"" },
        { "a config file removed by an update", "\"d\":\"system32/old.dll\"", "\"d\":\"system32/drivers/etc/services\"", "\"n\":\"\",\"c\":\"u\"", "\"n\":\"\",\"c\":\"c\"" },
    };
    char nostate_from[96];

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    nufs_put_sd(&s1.fs, "system32/a.dll", "aa11");
    /* a journal that ends in ARMED: the boot step would act on it */
    for (unsigned k = 1; k <= 200 && !found; k++)
    {
        int needed = 0;

        w_clone(&armed, &s1);
        armed.fs.crash_at = k;
        op_apply(&armed, &r2);
        nufs_reboot(&armed.fs, FF_KEPT);
        if (nu_txn_boot_pending(&armed.env, &needed) == NU_OK && needed && nufs_find(&armed.fs, "bin/new.dll.nitro-new"))
            found = 1;
        else
            w_free(&armed);
    }
    NUT_CHECK(found, "a cut with a journal that ends in ARMED was found\n");
    if (found)
    {
        uint8_t *j = NULL, *f;
        size_t jl = 0, fl = 0;
        int changed;

        armed.iface.read(armed.iface.ctx, NU_P_JOURNAL, &j, &jl, 1u << 20);
        /* the forging itself: sealing without a change gives a journal that recovers, so every refusal below is the rule's */
        w_clone(&w, &armed);
        f = forge_journal(j, jl, "", "", &fl, &changed);
        w.iface.remove(w.iface.ctx, NU_P_JOURNAL);
        w.iface.write_new(w.iface.ctx, NU_P_JOURNAL, f, fl);
        w.iface.flush(w.iface.ctx, NU_P_JOURNAL);
        free(f);
        rc = nu_txn_recover(&w.env, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_OK, "control: the same journal sealed again recovers (%s)\n", nu_code_name(rc));
        w_free(&w);
        for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++)
        {
            w_clone(&w, &armed);
            w.fs.bad_sd = !strcmp(v[i].name, "rights the backend would not give") ? "bb99" : NULL;
            f = forge_journal(j, jl, v[i].from, v[i].to, &fl, &changed);
            if (changed && v[i].from2)
            {
                size_t fl1 = fl;
                uint8_t *f2 = forge_journal(f, fl1, v[i].from2, v[i].to2, &fl, &changed);

                free(f);
                f = f2;
            }
            NUT_CHECK(changed, "hostile journal (%s): the text to change was found\n", v[i].name);
            w.iface.remove(w.iface.ctx, NU_P_JOURNAL);
            w.iface.write_new(w.iface.ctx, NU_P_JOURNAL, f, fl);
            w.iface.flush(w.iface.ctx, NU_P_JOURNAL);
            free(f);
            w.fs.mutations = 0;
            rc = nu_txn_recover(&w.env, &res);
            nu_txn_result_free(&res);
            NUT_CHECK(rc == NU_E_JOURNAL && w.fs.mutations == 0, "hostile journal (%s): refused, nothing written (%s, %u writes)\n", v[i].name, nu_code_name(rc), w.fs.mutations);
            w_free(&w);
        }
        /* an entry that has neither an old nor a new state, and no rights either (the hash of the new file is taken from the journal itself) */
        {
            char *jt = malloc(jl + 1);
            char *at;

            memcpy(jt, j, jl); jt[jl] = 0;
            at = strstr(jt, "\"d\":\"bin/new.dll\",\"o\":\"\",\"n\":\"");
            NUT_CHECK(at != NULL, "the new-file entry is in the journal\n");
            if (at)
            {
                at += strlen("\"d\":\"bin/new.dll\",\"o\":\"\",\"n\":\"");
                sprintf(nostate_from, "\"n\":\"%.64s\"", at);
                w_clone(&w, &armed);
                f = forge_journal(j, jl, nostate_from, "\"n\":\"\"", &fl, &changed);
                NUT_CHECK(changed, "hostile journal (an entry with neither state): the text to change was found\n");
                w.iface.remove(w.iface.ctx, NU_P_JOURNAL);
                w.iface.write_new(w.iface.ctx, NU_P_JOURNAL, f, fl);
                w.iface.flush(w.iface.ctx, NU_P_JOURNAL);
                free(f);
                w.fs.mutations = 0;
                rc = nu_txn_recover(&w.env, &res);
                nu_txn_result_free(&res);
                NUT_CHECK(rc == NU_E_JOURNAL && w.fs.mutations == 0, "hostile journal (an entry with neither state): refused, nothing written (%s, %u writes)\n", nu_code_name(rc), w.fs.mutations);
                w_free(&w);
            }
            free(jt);
        }
        free(j);
        w_free(&armed);
    }
    /* the record of the last update (last.json) is read back by a rollback with the same rules */
    {
        static const struct { const char *name, *from, *to; } lv[] =
        {
            { "a file of the built-in boot-critical list", "\"d\":\"bin/new.dll\"", "\"d\":\"system32/smss.exe\"" },
            { "a directory no release may change", "\"d\":\"bin/new.dll\"", "\"d\":\"nodir/sub/new.dll\"" },
            { "the same file twice", "\"d\":\"bin/new.dll\"", "\"d\":\"system32/a.dll\"" },
            { "rights for a state the entry does not have", "\"d\":\"bin/new.dll\"", "\"so\":\"aa11\",\"d\":\"bin/new.dll\"" },
        };

        for (size_t i = 0; i < sizeof(lv) / sizeof(lv[0]); i++)
        {
            uint8_t *lj = NULL;
            size_t ll = 0;
            char *t;
            char *at;

            w_clone(&w, &s1);
            rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
            nu_txn_result_free(&res);
            NUT_CHECK(rc == NU_OK, "update for the record rows (%s)\n", nu_code_name(rc));
            w.iface.read(w.iface.ctx, NU_P_LAST, &lj, &ll, 1u << 20);
            t = malloc(ll + 256);
            memcpy(t, lj, ll); t[ll] = 0;
            free(lj);
            at = strstr(t, lv[i].from);
            NUT_CHECK(at != NULL, "record (%s): the text to change was found\n", lv[i].name);
            if (at)
            {
                size_t fl2 = strlen(lv[i].from), tl2 = strlen(lv[i].to);
                memmove(at + tl2, at + fl2, strlen(at + fl2) + 1);
                memcpy(at, lv[i].to, tl2);
                w.iface.remove(w.iface.ctx, NU_P_LAST);
                w.iface.write_new(w.iface.ctx, NU_P_LAST, (const uint8_t *)t, strlen(t));
                w.iface.flush(w.iface.ctx, NU_P_LAST);
                w.fs.mutations = 0;
                rc = nu_txn_rollback(&w.env, &res);
                nu_txn_result_free(&res);
                NUT_CHECK(rc == NU_E_STORE && w.fs.mutations == 0 && matches(&w.fs, X_NEW, NX), "hostile record (%s): the rollback is refused, nothing written (%s, %u writes)\n", lv[i].name, nu_code_name(rc), w.fs.mutations);
            }
            free(t);
            w_free(&w);
        }
    }
    /* the record of the last update names rights the backend would not give: the rollback is refused */
    {
        uint8_t *lj = NULL;
        size_t ll = 0;

        w_clone(&w, &s1);
        rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
        nu_txn_result_free(&res);
        w.iface.read(w.iface.ctx, NU_P_LAST, &lj, &ll, 1u << 20);
        {
            char *lt = malloc(ll + 1);

            memcpy(lt, lj, ll); lt[ll] = 0;
            NUT_CHECK(rc == NU_OK && lj && strstr(lt, "aa11"), "the record of the update carries the rights text (%s)\n", nu_code_name(rc));
            free(lt);
        }
        free(lj);
        w.fs.bad_sd = "aa11";
        w.fs.mutations = 0;
        rc = nu_txn_rollback(&w.env, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_E_STORE && w.fs.mutations == 0 && matches(&w.fs, X_NEW, NX), "rollback with rights the backend would not give: refused, nothing written (%s, %u writes)\n", nu_code_name(rc), w.fs.mutations);
        w_free(&w);
    }
    /* a release that would make a plan the read-back rules refuse is refused when the plan is made, before the journal is touched */
    {
        static const struct { const char *name, *dest, *content; int cfg; } rr[] =
        {
            { "a name twice in another case", "SYSTEM32/A.DLL", "A3" PAD, 0 },
            { "a file of the built-in boot-critical list", "system32/smss.exe", "X3" PAD, 0 },
            { "a file in a directory no release may change", "nodir/sub/x.dll", "X3" PAD, 0 },
        };

        for (size_t i = 0; i < sizeof(rr) / sizeof(rr[0]); i++)
        {
            trel r3;

            build_r2(&r3);
            trel_add(&r3, rr[i].dest, rr[i].content, rr[i].cfg);
            b.get = blob_get; b.ctx = &r3;
            w_clone(&w, &s1);
            if (nu_dest_is_boot_critical_builtin(rr[i].dest))   /* refused when it is installed with other bytes (an absent one is left out) */
                nufs_put(&w.fs, rr[i].dest, "installed", 9);
            w.fs.mutations = 0;
            rc = nu_txn_apply(&w.env, &r3.rel, &b, &res);
            nu_txn_result_free(&res);
            NUT_CHECK(rc != NU_OK && matches(&w.fs, X_OLD, NX) && !any_stage_file(&w), "release with %s: refused, files untouched (%s)\n", rr[i].name, nu_code_name(rc));
            w_free(&w);
            trel_free(&r3);
        }
        b.ctx = &r2;
        /* a release that drops a config file: the update is not made as a removal of a config file */
        {
            trel r3;

            trel_init(&r3, 2);
            trel_add(&r3, "system32/a.dll", "A2" PAD, 0);
            trel_add(&r3, "system32/b.dll", "B2" PAD, 0);
            trel_add(&r3, "system32/same.dll", "S1" PAD, 0);
            b.ctx = &r3;
            w_clone(&w, &s1);
            rc = nu_txn_apply(&w.env, &r3.rel, &b, &res);
            nu_txn_result_free(&res);
            NUT_CHECK(rc != NU_OK || (nufs_find(&w.fs, "win.ini") != NULL), "a release without win.ini does not delete the config file (%s)\n", nu_code_name(rc));
            w_free(&w);
            trel_free(&r3);
            b.ctx = &r2;
        }
    }
    /* rights of an existing file that the backend would not give back: the update is refused before anything is changed */
    w_clone(&w, &s1);
    w.fs.bad_sd = "aa11";
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    NUT_CHECK(rc != NU_OK && matches(&w.fs, X_OLD, NX), "an existing file whose rights text is not valid: apply refused, files untouched (%s)\n", nu_code_name(rc));
    w_free(&w);
    /* a repair whose release names a file in a directory no release may change (the installed record, written by the test, has it with the same
     * seq and hash): refused by the rules of the plan, nothing written */
    {
        trel r3;
        char ij[4096];
        size_t o;

        build_r1(&r3);
        trel_add(&r3, "nodir/sub/x.dll", "X3" PAD, 0);
        o = (size_t)sprintf(ij, "{\"v\":1,\"seq\":1,\"os\":\"\",\"files\":{");
        for (size_t i = 0; i < r3.rel.nfiles; i++)
        {
            const nu_file *f = &r3.rel.files[i];
            char hx[65];

            nu_hex(f->sha256, 32, hx);
            o += (size_t)sprintf(ij + o, "%s\"%s\":{\"h\":\"%s\",\"c\":\"%s\"}", i ? "," : "", f->dest, hx, f->is_config ? "c" : "u");
        }
        o += (size_t)sprintf(ij + o, "}}");
        w_clone(&w, &s1);
        nufs_put(&w.fs, NU_P_INSTALLED, ij, o);
        b.ctx = &r3;
        w.fs.mutations = 0;
        rc = nu_txn_repair(&w.env, &r3.rel, &b, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_E_BAD_DEST && w.fs.mutations == 0 && matches(&w.fs, X_OLD, NX), "repair of a file in a refused directory: refused by the plan rules, nothing written (%s, %u writes)\n", nu_code_name(rc), w.fs.mutations);
        w_free(&w);
        trel_free(&r3);
        b.ctx = &r2;
    }
    /* an installed record with two keys that differ only in case, both unchanged on disk: both would become removals of one file */
    {
        static const char gone[] = "G1" PAD;
        uint8_t gh[32], *cur = NULL;
        size_t cl = 0;
        char hx[65], *txt, *at;

        nu_sha256_buf(gone, sizeof(gone) - 1, gh);
        nu_hex(gh, 32, hx);
        w_clone(&w, &s1);
        w.iface.read(w.iface.ctx, NU_P_INSTALLED, &cur, &cl, 1u << 20);
        txt = malloc(cl + 512);
        memcpy(txt, cur, cl); txt[cl] = 0;
        free(cur);
        at = strstr(txt, "\"files\":{");
        NUT_CHECK(at != NULL, "the installed record has a files object\n");
        if (at)
        {
            char ins[320], *out;

            at += strlen("\"files\":{");
            sprintf(ins, "\"system32/gone.dll\":{\"h\":\"%s\",\"c\":\"u\"},\"SYSTEM32/GONE.DLL\":{\"h\":\"%s\",\"c\":\"u\"},", hx, hx);
            out = malloc(cl + 512);
            memcpy(out, txt, (size_t)(at - txt));
            strcpy(out + (at - txt), ins);
            strcat(out, at);
            nufs_put(&w.fs, NU_P_INSTALLED, out, strlen(out));
            nufs_put(&w.fs, "system32/gone.dll", gone, sizeof(gone) - 1);
            free(out);
            w.fs.mutations = 0;
            rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
            nu_txn_result_free(&res);
            NUT_CHECK(rc == NU_E_BAD_DEST && w.fs.mutations == 0 && matches(&w.fs, X_OLD, NX), "an installed record with two keys that differ in case: the apply is refused, nothing written (%s, %u writes)\n", nu_code_name(rc), w.fs.mutations);
        }
        free(txt);
        w_free(&w);
    }
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

/* what an administrator can do with a journal that the engine refuses to read: move it aside and apply the same release again. The plan is made from the hashes of
 * the files that are on the disk, so what a cut left half done is finished. A cut at every point of an apply, the journal moved aside before anything else
 * runs. (What the record of the last update, last.json, says afterwards is not checked here.) */
static void t_stuck_journal(void)
{
    world s1, w;
    trel r1, r2;
    nu_txn_blobs b;
    nu_txn_result res;
    unsigned n_ops, done = 0, mixed = 0, finished = 0, staged_left = 0, wrong_seq = 0, cuts;
    int rc;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    w_clone(&w, &s1);
    w.fs.ops = 0;
    rc = op_apply(&w, &r2);
    n_ops = w.fs.ops;
    NUT_CHECK(rc == NU_OK && n_ops > 20, "an apply without a cut takes %u operations\n", n_ops);
    w_free(&w);
    for (cuts = 1; cuts <= n_ops; cuts++)
    {
        w_clone(&w, &s1);
        w.fs.crash_at = cuts;
        op_apply(&w, &r2);
        nufs_reboot(&w.fs, FF_KEPT);
        if (!matches(&w.fs, X_OLD, NX) && !matches(&w.fs, X_NEW, NX))
            mixed++;
        w.iface.remove(w.iface.ctx, NU_P_JOURNAL);
        w.iface.remove(w.iface.ctx, NU_P_JOURNALOLD);
        rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
        nu_txn_result_free(&res);
        done++;
        if (rc == NU_OK && matches(&w.fs, X_NEW, NX))
            finished++;
        if (installed_seq(&w) != 2)
            wrong_seq++;
        if (any_stage_file(&w))
            staged_left++;
        w_free(&w);
    }
    printf("  stuck journal: %u cuts, %u left a mix of old and new files, %u finished by an apply of the same release, %u with staged files left, %u with a wrong installed seq\n",
           done, mixed, finished, staged_left, wrong_seq);
    NUT_CHECK(done == n_ops && finished == done && wrong_seq == 0 && staged_left == 0, "with the journal moved aside, an apply of the same release finishes every cut (%u of %u, wrong seq %u, staged files left %u)\n", finished, done, wrong_seq, staged_left);
    NUT_CHECK(mixed > 0, "some of the cuts really left a mix of old and new files (%u)\n", mixed);
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

/* What check and download say an apply will do must be what the apply does: for several systems (config files unedited, edited, with no record, files
 * missing or changed) the plan nu_txn_plan makes is compared with what an apply of the same release then really changes on the disk, file by file, and
 * with the config files it reports as kept. The commands of the update program plan with nu_txn_plan only. */
static int same_file(const nufs *a, const nufs *b, const char *dest)
{
    const ff_ino *x = nufs_find(a, dest), *y = nufs_find(b, dest);

    if (!x || !y)
        return !x && !y;
    return x->len == y->len && !memcmp(x->data, y->data, x->len);
}

static void plan_vs_apply(const char *what, world *w, trel *rel)
{
    world before;
    nu_plan plan;
    nu_txn_outlook ol;
    nu_txn_result res;
    nu_txn_blobs b;
    const char *off = NULL;
    size_t differ = 0, matched = 0, kept_ok = 0;
    int rc, rcp;

    w_clone(&before, w);
    rcp = nu_txn_plan(&w->env, &rel->rel, &plan, &off, &ol);
    b.get = blob_get; b.ctx = rel;
    rc = nu_txn_apply(&w->env, &rel->rel, &b, &res);
    NUT_CHECK(rcp == NU_OK && rc == NU_OK, "%s: plan and apply both succeed (%s, %s)\n", what, nu_code_name(rcp), nu_code_name(rc));
    if (rcp == NU_OK && rc == NU_OK)
    {
        for (size_t i = 0; i < rel->n; i++)
        {
            const nu_file *f = &rel->files[i];
            int changed = !same_file(&before.fs, &w->fs, f->dest), planned = 0;

            for (size_t k = 0; k < plan.nchange; k++)
                if (!strcmp(plan.change[k]->dest, f->dest))
                    planned = 1;
            differ += changed;
            matched += changed == planned;
        }
        for (size_t k = 0; k < plan.nkept; k++)
            for (size_t j = 0; j < res.nkept; j++)
                if (!strcmp(plan.kept[k]->dest, res.kept[j]))
                    kept_ok++;
        NUT_CHECK(matched == rel->n, "%s: the files the plan lists are exactly the files the apply changes (%u of %u agree, %u changed)\n", what, (unsigned)matched, (unsigned)rel->n, (unsigned)differ);
        NUT_CHECK(plan.nkept == res.nkept && kept_ok == plan.nkept, "%s: the config files kept are the same (plan %u, apply %u)\n", what, (unsigned)plan.nkept, (unsigned)res.nkept);
        NUT_CHECK(plan.nchange + ol.nremove == res.nchanged && ol.nremove == res.nremoved, "%s: the number of files changed is the plan's plus the removals the plan lists (%u + %u, apply says %u changed, %u removed)\n", what, (unsigned)plan.nchange, (unsigned)ol.nremove, (unsigned)res.nchanged, (unsigned)res.nremoved);
        for (size_t k = 0; k < ol.nremove; k++)
            NUT_CHECK(!nufs_find(&w->fs, ol.remove[k]), "%s: the removal %s the plan lists is gone after the apply\n", what, ol.remove[k]);
    }
    if (rcp == NU_OK)
    {
        nu_plan_free(&plan);
        nu_txn_outlook_free(&ol);
    }
    nu_txn_result_free(&res);
    w_free(&before);
}

/* A release made from the whole media against an installation that has the SMP kernel under the name ntoskrnl.exe and no other boot files. */
static void t_setup_layout(void)
{
    world w;
    trel r, newer;
    nu_txn_result res;
    nu_txn_report rep;
    nu_txn_blobs b;
    int rc;

    trel_init(&r, 1);
    trel_add(&r, "system32/a.dll", "A1" PAD, 0);
    trel_add(&r, "system32/ntoskrnl.exe", "UP kernel" PAD, 0);
    trel_add(&r, "system32/ntkrnlmp.exe", "MP kernel" PAD, 0);
    trel_add(&r, "system32/halmp.dll", "MP hal" PAD, 0);
    b.get = blob_get; b.ctx = &r;
    w_init(&w);
    nufs_put(&w.fs, "system32/a.dll", "A1" PAD, strlen("A1" PAD));
    nufs_put(&w.fs, "system32/ntoskrnl.exe", "MP kernel" PAD, strlen("MP kernel" PAD));
    rc = nu_txn_apply(&w.env, &r.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.state == NU_TX_COMMITTED && !res.nchanged, "the release of this installation is recorded, no file changes: %s %u\n", nu_code_name(rc), (unsigned)res.nchanged);
    NUT_CHECK(!nufs_find(&w.fs, "system32/ntkrnlmp.exe") && !nufs_find(&w.fs, "system32/halmp.dll"), "no boot file was added\n");
    nu_txn_result_free(&res);
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && !rep.nbad && rep.nfiles == 2, "verify: the two installed files are as recorded (%s, %u bad of %u)\n", nu_code_name(rc), (unsigned)rep.nbad, (unsigned)rep.nfiles);
    nu_txn_report_free(&rep);
    nufs_put(&w.fs, "system32/a.dll", "damaged", 7);
    rc = nu_txn_repair(&w.env, &r.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.nrepaired == 1, "repair puts back the damaged file and leaves the kernel alone: %s %u\n", nu_code_name(rc), (unsigned)res.nrepaired);
    nu_txn_result_free(&res);

    /* a newer release with another kernel is refused and writes nothing */
    trel_init(&newer, 2);
    trel_add(&newer, "system32/a.dll", "A2" PAD, 0);
    trel_add(&newer, "system32/ntoskrnl.exe", "UP kernel 2" PAD, 0);
    trel_add(&newer, "system32/ntkrnlmp.exe", "MP kernel 2" PAD, 0);
    b.ctx = &newer;
    w.fs.mutations = 0;
    rc = nu_txn_apply(&w.env, &newer.rel, &b, &res);
    NUT_CHECK(rc == NU_E_BOOT_CRITICAL && w.fs.mutations == 0, "a release with a changed kernel is refused: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);
    trel_free(&r); trel_free(&newer);

    /* a release that no longer lists the update program does not take it away */
    trel_init(&r, 1);
    trel_add(&r, "system32/a.dll", "A1" PAD, 0);
    trel_add(&r, "system32/nitro-update.exe", "engine" PAD, 0);
    trel_add(&r, "system32/old.dll", "O1" PAD, 0);
    trel_init(&newer, 2);
    trel_add(&newer, "system32/a.dll", "A2" PAD, 0);
    b.get = blob_get; b.ctx = &r;
    w_init(&w);
    rc = nu_txn_apply(&w.env, &r.rel, &b, &res);
    nu_txn_result_free(&res);
    b.ctx = &newer;
    rc = rc ? rc : nu_txn_apply(&w.env, &newer.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && nufs_find(&w.fs, "system32/nitro-update.exe") && !nufs_find(&w.fs, "system32/old.dll"),
              "the unlisted file is removed, the update program stays (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);
    trel_free(&r); trel_free(&newer);
}

/* a system installed again over the engine's directory: the unfinished update and the record of the old installation must not touch it */
static void t_other_installation(void)
{
    world w;
    trel r1, r2, r3;
    nu_txn_result res;
    nu_txn_report rep;
    nu_txn_blobs b;
    int rc, stale = 0, needed = 0, again;

    trel_init(&r1, 1);
    trel_add(&r1, "system32/nitro-update.exe", "engine 1" PAD, 0);
    trel_add(&r1, "system32/a.dll", "A1" PAD, 0);
    trel_add(&r1, "system32/b.dll", "B1" PAD, 0);
    trel_init(&r2, 2);
    trel_add(&r2, "system32/nitro-update.exe", "engine 2" PAD, 0);
    trel_add(&r2, "system32/a.dll", "A2" PAD, 0);
    trel_add(&r2, "system32/b.dll", "B2" PAD, 0);
    for (again = 0; again < 2; again++)
    {
        w_init(&w);
        nufs_put(&w.fs, "system32/nitro-update.exe", "engine 1" PAD, strlen("engine 1" PAD));
        nufs_put(&w.fs, "system32/a.dll", "A1" PAD, strlen("A1" PAD));
        nufs_put(&w.fs, "system32/b.dll", "B1" PAD, strlen("B1" PAD));
        b.get = blob_get; b.ctx = &r1;
        rc = nu_txn_apply(&w.env, &r1.rel, &b, &res);
        nu_txn_result_free(&res);
        b.ctx = &r2;
        nufs_set_busy(&w.fs, "system32/b.dll", 1);
        rc = rc ? rc : nu_txn_apply(&w.env, &r2.rel, &b, &res);
        NUT_CHECK(rc == NU_OK && res.state == NU_TX_PENDING && !nu_txn_boot_pending(&w.env, &needed) && needed, "an update waits for a file in use (%s)\n", nu_code_name(rc));
        nu_txn_result_free(&res);
        nufs_set_busy(&w.fs, "system32/b.dll", 0);
        if (again)                                      /* installed again, from a later image */
        {
            nufs_put(&w.fs, "system32/nitro-update.exe", "engine 3" PAD, strlen("engine 3" PAD));
            nufs_put(&w.fs, "system32/a.dll", "A3" PAD, strlen("A3" PAD));
            nufs_put(&w.fs, "system32/b.dll", "B1" PAD, strlen("B1" PAD));
        }
        rc = nu_txn_recover(&w.env, &res);
        if (!again)
            NUT_CHECK(rc == NU_OK && !res.set_aside && content_is(&w.fs, "system32/b.dll", "B2" PAD), "the same installation: the update is finished (%s)\n", nu_code_name(rc));
        else
            NUT_CHECK(rc == NU_OK && res.set_aside && content_is(&w.fs, "system32/a.dll", "A3" PAD) && content_is(&w.fs, "system32/b.dll", "B1" PAD)
                      && content_is(&w.fs, "system32/nitro-update.exe", "engine 3" PAD) && !any_stage_file(&w),
                      "installed again: the unfinished update is set aside, the system stays as installed (%s)\n", nu_code_name(rc));
        nu_txn_result_free(&res);
        w_free(&w);
    }

    /* a finished update, then the system is installed again with the same or an older release number */
    w_init(&w);
    nufs_put(&w.fs, "system32/nitro-update.exe", "engine 1" PAD, strlen("engine 1" PAD));
    nufs_put(&w.fs, "system32/a.dll", "A1" PAD, strlen("A1" PAD));
    nufs_put(&w.fs, "system32/b.dll", "B1" PAD, strlen("B1" PAD));
    b.ctx = &r1;
    rc = nu_txn_apply(&w.env, &r1.rel, &b, &res);
    nu_txn_result_free(&res);
    b.ctx = &r2;
    rc = rc ? rc : nu_txn_apply(&w.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    NUT_CHECK(rc == NU_OK && !nu_txn_record_stale(&w.env, &stale) && !stale && installed_seq(&w) == 2, "after an update the record is this installation's (%s)\n", nu_code_name(rc));
    nufs_put(&w.fs, "system32/nitro-update.exe", "engine 3" PAD, strlen("engine 3" PAD));
    nufs_put(&w.fs, "system32/a.dll", "A3" PAD, strlen("A3" PAD));
    w.fs.mutations = 0;
    rc = nu_txn_record_stale(&w.env, &stale);
    NUT_CHECK(rc == NU_OK && stale && installed_seq(&w) == 0, "installed again: the record counts as none (%s)\n", nu_code_name(rc));
    rc = nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_E_STALE_RECORD && content_is(&w.fs, "system32/a.dll", "A3" PAD), "roll-back does not bring files of the earlier installation: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_E_STALE_RECORD && w.fs.mutations == 0, "verify does not judge by that record: %s\n", nu_code_name(rc));
    nu_txn_report_free(&rep);
    trel_init(&r3, 4);
    trel_add(&r3, "system32/nitro-update.exe", "engine 4" PAD, 0);
    trel_add(&r3, "system32/a.dll", "A4" PAD, 0);
    b.ctx = &r3;
    rc = nu_txn_apply(&w.env, &r3.rel, &b, &res);
    nu_txn_result_free(&res);
    NUT_CHECK(rc == NU_OK && installed_seq(&w) == 4 && content_is(&w.fs, "system32/b.dll", "B2" PAD), "an update plans from the files, not from that record: nothing is removed by it (%s)\n", nu_code_name(rc));
    rc = nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_OK && content_is(&w.fs, "system32/a.dll", "A3" PAD) && installed_seq(&w) == 0, "its roll-back returns to the installed system without a record (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);
    trel_free(&r1); trel_free(&r2); trel_free(&r3);
}

#define PROG "system32/nitro-update.exe"

static void mark_put(world *w, const char *path, const char *text)
{
    nufs_put(&w->fs, path, text, strlen(text));
}

/* a system as installed from an image of release n: no record, no engine directory */
static void mark_image(world *w, const char *n)
{
    char t[160];
    snprintf(t, sizeof(t), "engine %s" PAD, n);
    mark_put(w, PROG, t);
    snprintf(t, sizeof(t), "A%s" PAD, n);
    mark_put(w, "system32/a.dll", t);
    snprintf(t, sizeof(t), "B%s" PAD, n);
    mark_put(w, "system32/b.dll", t);
}

static int mark_image_is(world *w, const char *n)
{
    char e[160], a[160], b[160];
    snprintf(e, sizeof(e), "engine %s" PAD, n);
    snprintf(a, sizeof(a), "A%s" PAD, n);
    snprintf(b, sizeof(b), "B%s" PAD, n);
    return content_is(&w->fs, PROG, e) && content_is(&w->fs, "system32/a.dll", a) && content_is(&w->fs, "system32/b.dll", b);
}

static int mark_apply(world *w, trel *r, int *state)
{
    nu_txn_blobs b;
    nu_txn_result res;
    int rc;

    b.get = blob_get; b.ctx = r;
    rc = nu_txn_apply(&w->env, &r->rel, &b, &res);
    if (state) *state = res.state;
    nu_txn_result_free(&res);
    return rc;
}

static int mark_rollback(world *w)
{
    nu_txn_result res;
    int rc = nu_txn_rollback(&w->env, &res);
    nu_txn_result_free(&res);
    return rc;
}

/* an update of an image of release 1 that waits for b.dll */
static void mark_pending(world *w, trel *r)
{
    int state = 0, rc;
    w_init(w);
    mark_image(w, "1");
    nufs_set_busy(&w->fs, "system32/b.dll", 1);
    rc = mark_apply(w, r, &state);
    NUT_CHECK(rc == NU_OK && state == NU_TX_PENDING, "an update that waits for a file in use (%s)\n", nu_code_name(rc));
    nufs_set_busy(&w->fs, "system32/b.dll", 0);
}

/* a journal of the first update of an image of release 1 that ends in `want` */
static int mark_cut_at(world *out, trel *r, const char *want, int break_forward)
{
    for (unsigned k = 1; k < 2000; k++)
    {
        world w;
        char kind[16], found[200];

        w_init(&w);
        mark_image(&w, "1");
        w.fs.ops = 0;
        w.fs.crash_at = k;
        mark_apply(&w, r, NULL);
        nufs_reboot(&w.fs, FF_KEPT);
        journal_last_kind(&w, kind, sizeof(kind));
        if (!break_forward && !strcmp(kind, want))
        {
            *out = w;
            w_bind(out);
            return 1;
        }
        if (break_forward && !strcmp(kind, "ARMED") && nufs_any_suffix(&w.fs, NU_STAGE_SUFFIX, found, sizeof(found)))
        {
            w.iface.remove(w.iface.ctx, found);             /* it cannot go forward: recovery takes it back */
            for (unsigned k2 = 1; k2 < 200; k2++)
            {
                world q;
                w_clone(&q, &w);
                q.fs.ops = 0;
                q.fs.crash_at = k2;
                nu_txn_recover(&q.env, NULL);
                nufs_reboot(&q.fs, FF_KEPT);
                journal_last_kind(&q, kind, sizeof(kind));
                if (!strcmp(kind, want))
                {
                    w_free(&w);
                    *out = q;
                    w_bind(out);
                    return 1;
                }
                w_free(&q);
            }
        }
        w_free(&w);
    }
    return 0;
}

static void t_installation_mark(void)
{
    world w;
    trel r2, rn, ru;
    nu_txn_result res;
    nu_txn_report rep;
    nu_txn_blobs b;
    int rc, rc2, state, stale, open_now;

    trel_init(&r2, 2);                                      /* release 2 */
    trel_add(&r2, PROG, "engine 2" PAD, 0);
    trel_add(&r2, "system32/a.dll", "A2" PAD, 0);
    trel_add(&r2, "system32/b.dll", "B2" PAD, 0);
    trel_init(&rn, 2);                                      /* ... without the update program */
    trel_add(&rn, "system32/a.dll", "A2" PAD, 0);
    trel_add(&rn, "system32/b.dll", "B2" PAD, 0);
    trel_init(&ru, 2);                                      /* ... naming it in another case */
    trel_add(&ru, "System32/Nitro-Update.exe", "engine 2" PAD, 0);
    trel_add(&ru, "system32/a.dll", "A2" PAD, 0);
    trel_add(&ru, "system32/b.dll", "B2" PAD, 0);

    /* rollback, then installed again from a newer image: the roll-back manifest is of the earlier installation */
    w_init(&w);
    mark_image(&w, "1");
    rc = mark_apply(&w, &r2, NULL);
    rc2 = mark_rollback(&w);
    NUT_CHECK(rc == NU_OK && rc2 == NU_OK && mark_image_is(&w, "1"), "update and roll-back of a fresh system (%s %s)\n", nu_code_name(rc), nu_code_name(rc2));
    rc = mark_rollback(&w);
    NUT_CHECK(rc == NU_OK && mark_image_is(&w, "2"), "the same installation: a second roll-back redoes the update (%s)\n", nu_code_name(rc));
    rc = mark_rollback(&w);
    mark_image(&w, "3");
    w.fs.mutations = 0;
    rc2 = mark_rollback(&w);
    NUT_CHECK(rc == NU_OK && rc2 == NU_E_STALE_RECORD && w.fs.mutations == 0 && mark_image_is(&w, "3"),
              "roll-back after a roll-back and a new installation is refused (%s)\n", nu_code_name(rc2));
    w_free(&w);

    /* the first update stopped between the last two records: the new manifest, no installed record */
    w_init(&w);
    mark_image(&w, "1");
    rc = mark_apply(&w, &r2, NULL);
    w.iface.remove(w.iface.ctx, NU_P_INSTALLED);
    mark_image(&w, "3");
    w.fs.mutations = 0;
    rc2 = mark_rollback(&w);
    NUT_CHECK(rc == NU_OK && rc2 == NU_E_STALE_RECORD && w.fs.mutations == 0 && mark_image_is(&w, "3"),
              "a manifest without an installed record is judged by itself (%s)\n", nu_code_name(rc2));
    w_free(&w);

    /* a cut at every step of the first update, then a new installation: nothing of the old one is ever written */
    {
        unsigned n_ops, bad = 0;

        w_init(&w);
        mark_image(&w, "1");
        w.fs.ops = 0;
        mark_apply(&w, &r2, NULL);
        n_ops = w.fs.ops;
        w_free(&w);
        for (unsigned k = 1; k <= n_ops; k++)
            for (int v = 0; v < FF_NVARIANT; v++)
            {
                w_init(&w);
                mark_image(&w, "1");
                nufs_reboot(&w.fs, FF_KEPT);
                w.fs.ops = 0;
                w.fs.crash_at = k;
                mark_apply(&w, &r2, NULL);
                nufs_reboot(&w.fs, v);
                mark_image(&w, "3");
                nu_txn_recover(&w.env, NULL);
                mark_rollback(&w);
                if (!mark_image_is(&w, "3") && ++bad < 4)
                    printf("  mark: cut %u variant %d changed the new installation\n", k, v);
                w_free(&w);
            }
        NUT_CHECK(n_ops > 10 && !bad, "a cut update, a new installation, recovery and roll-back: %u of %u runs changed it\n", bad, n_ops * FF_NVARIANT);
    }

    /* a cut at every step of a roll-back, then a new installation: the same */
    {
        unsigned n_ops, bad = 0;

        w_init(&w);
        mark_image(&w, "1");
        mark_apply(&w, &r2, NULL);
        nufs_reboot(&w.fs, FF_KEPT);
        w.fs.ops = 0;
        mark_rollback(&w);
        n_ops = w.fs.ops;
        w_free(&w);
        for (unsigned k = 1; k <= n_ops; k++)
            for (int v = 0; v < FF_NVARIANT; v++)
            {
                w_init(&w);
                mark_image(&w, "1");
                mark_apply(&w, &r2, NULL);
                nufs_reboot(&w.fs, FF_KEPT);
                w.fs.ops = 0;
                w.fs.crash_at = k;
                mark_rollback(&w);
                nufs_reboot(&w.fs, v);
                mark_image(&w, "3");
                nu_txn_recover(&w.env, NULL);
                mark_rollback(&w);
                if (!mark_image_is(&w, "3") && ++bad < 4)
                    printf("  mark: roll-back cut %u variant %d changed the new installation\n", k, v);
                w_free(&w);
            }
        NUT_CHECK(n_ops > 10 && !bad, "a cut roll-back, a new installation, recovery and roll-back: %u of %u runs changed it\n", bad, n_ops * FF_NVARIANT);
    }

    /* the program named in another case by the release: the same installation */
    mark_pending(&w, &ru);
    rc = nu_txn_recover(&w.env, &res);
    NUT_CHECK(rc == NU_OK && !res.set_aside && mark_image_is(&w, "2"), "the program is found in the manifest without regard to case (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    stale = 1;
    nu_txn_record_stale(&w.env, &stale);
    rc = mark_rollback(&w);
    NUT_CHECK(!stale && rc == NU_OK && mark_image_is(&w, "1"), "... and record and roll-back hold (%s)\n", nu_code_name(rc));
    w_free(&w);

    /* a release without the program */
    w_init(&w);
    mark_image(&w, "1");
    rc = mark_apply(&w, &rn, NULL);
    rc2 = mark_rollback(&w);
    NUT_CHECK(rc == NU_OK && rc2 == NU_OK && mark_image_is(&w, "1"), "a release without the update program is rolled back (%s %s)\n", nu_code_name(rc), nu_code_name(rc2));
    w_free(&w);
    mark_pending(&w, &rn);
    mark_image(&w, "3");
    rc = nu_txn_recover(&w.env, &res);
    NUT_CHECK(rc == NU_OK && res.set_aside && mark_image_is(&w, "3") && !any_stage_file(&w), "... its unfinished update is set aside under another program (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);

    /* the program cannot be read: nothing is decided and nothing written */
    mark_pending(&w, &r2);
    w.fs.hash_fail_path = PROG;
    w.fs.mutations = 0;
    rc = nu_txn_recover(&w.env, &res);
    nu_txn_result_free(&res);
    open_now = 0;
    nu_txn_unfinished(&w.env, &open_now);
    NUT_CHECK(rc != NU_OK && open_now && w.fs.mutations == 0, "journal: the program cannot be read, recovery stops with the update open (%s)\n", nu_code_name(rc));
    w.fs.hash_fail_path = NULL;
    rc = nu_txn_recover(&w.env, &res);
    NUT_CHECK(rc == NU_OK && !res.set_aside && mark_image_is(&w, "2"), "... and finishes when it can be read (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w.fs.hash_fail_path = PROG;
    w.fs.mutations = 0;
    rc = nu_txn_record_stale(&w.env, &stale);
    rc2 = mark_rollback(&w);
    NUT_CHECK(rc != NU_OK && rc2 != NU_OK && nu_txn_verify(&w.env, &rep) != NU_OK && w.fs.mutations == 0,
              "record: the program cannot be read, roll-back and verify stop (%s %s)\n", nu_code_name(rc), nu_code_name(rc2));
    nu_txn_report_free(&rep);
    w.fs.hash_fail_path = NULL;

    /* the program removed after an update */
    w.iface.remove(w.iface.ctx, PROG);
    w.fs.mutations = 0;
    stale = 0;
    rc = nu_txn_record_stale(&w.env, &stale);
    b.get = blob_get; b.ctx = &r2;
    rc2 = nu_txn_repair(&w.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    NUT_CHECK(rc == NU_OK && stale && rc2 == NU_E_STALE_RECORD && mark_rollback(&w) == NU_E_STALE_RECORD && w.fs.mutations == 0,
              "no update program: the record and the roll-back manifest count as not this installation's (%s)\n", nu_code_name(rc2));
    w_free(&w);

    /* repair with a record of an earlier installation */
    w_init(&w);
    mark_image(&w, "1");
    rc = mark_apply(&w, &r2, NULL);
    mark_image(&w, "3");
    w.fs.mutations = 0;
    rc2 = nu_txn_repair(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && rc2 == NU_E_STALE_RECORD && w.fs.mutations == 0 && mark_image_is(&w, "3"), "repair does not write files of the earlier installation (%s)\n", nu_code_name(rc2));
    nu_txn_result_free(&res);
    w_free(&w);

    /* the program removed while an update waits: between the two renames when the release has it, another installation when not */
    mark_pending(&w, &r2);
    w.iface.remove(w.iface.ctx, PROG);
    rc = nu_txn_recover(&w.env, &res);
    NUT_CHECK(rc == NU_OK && !res.set_aside && mark_image_is(&w, "1") && !any_stage_file(&w), "removed after it was replaced, the release has it: the update is taken back whole (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);
    mark_pending(&w, &rn);
    w.iface.remove(w.iface.ctx, PROG);
    rc = nu_txn_recover(&w.env, &res);
    NUT_CHECK(rc == NU_OK && res.set_aside && content_is(&w.fs, "system32/b.dll", "B1" PAD), "removed, the release does not have it: set aside (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    w_free(&w);

    /* no program when the update was planned: that is a mark too */
    w_init(&w);
    mark_image(&w, "1");
    w.iface.remove(w.iface.ctx, PROG);
    nufs_set_busy(&w.fs, "system32/b.dll", 1);
    rc = mark_apply(&w, &rn, &state);
    nufs_set_busy(&w.fs, "system32/b.dll", 0);
    mark_image(&w, "3");
    rc2 = nu_txn_recover(&w.env, &res);
    NUT_CHECK(rc == NU_OK && state == NU_TX_PENDING && rc2 == NU_OK && res.set_aside && mark_image_is(&w, "3"), "planned without a program, then one appears: set aside (%s)\n", nu_code_name(rc2));
    nu_txn_result_free(&res);
    w_free(&w);
    w_init(&w);
    mark_image(&w, "1");
    w.iface.remove(w.iface.ctx, PROG);
    rc = mark_apply(&w, &rn, NULL);
    nu_txn_record_stale(&w.env, &stale);
    rc2 = stale;
    mark_put(&w, PROG, "engine 3" PAD);
    nu_txn_record_stale(&w.env, &stale);
    NUT_CHECK(rc == NU_OK && !rc2 && stale, "a record made without a program is stale once there is one (%s)\n", nu_code_name(rc));
    w_free(&w);

    /* another program over a journal that waits only for its records, and over one that was being taken back */
    for (int rb = 0; rb < 2; rb++)
    {
        const char *kind = rb ? "RBSTART" : "FILESDONE";
        int got = mark_cut_at(&w, &r2, kind, rb);
        const ff_ino *f;
        char a_before[160] = "", b_before[160] = "";

        NUT_CHECK(got, "a journal that ends in %s\n", kind);
        if (!got)
            continue;
        mark_put(&w, PROG, "engine 3" PAD);
        if ((f = nufs_find(&w.fs, "system32/a.dll")) != NULL && f->len < sizeof(a_before)) memcpy(a_before, f->data, f->len);
        if ((f = nufs_find(&w.fs, "system32/b.dll")) != NULL && f->len < sizeof(b_before)) memcpy(b_before, f->data, f->len);
        rc = nu_txn_recover(&w.env, &res);
        open_now = 1;
        nu_txn_unfinished(&w.env, &open_now);
        NUT_CHECK(rc == NU_OK && res.set_aside && !open_now && !any_stage_file(&w) && content_is(&w.fs, "system32/a.dll", a_before)
                  && content_is(&w.fs, "system32/b.dll", b_before) && content_is(&w.fs, PROG, "engine 3" PAD), "%s is set aside (%s)\n", kind, nu_code_name(rc));
        nu_txn_result_free(&res);
        w_free(&w);
    }
    trel_free(&r2); trel_free(&rn); trel_free(&ru);
}

static void t_plan_is_apply(void)
{
    world s1, w;
    trel r1, r2;

    /* release 1 installed by the engine: it has the record. hosts and win.ini as release 1 put them (unedited) */
    make_s1(&s1, &r1);
    build_r2(&r2);
    w_clone(&w, &s1);
    nufs_put(&w.fs, "system32/drivers/etc/hosts", "127.0.0.1 localhost\n", 20);
    plan_vs_apply("config files unedited (the record matches)", &w, &r2);
    NUT_CHECK(nufs_find(&w.fs, "system32/drivers/etc/hosts")->len == strlen("127.0.0.1 localhost\n# release 2\n") && nufs_find(&w.fs, "win.ini")->len == strlen("W2" PAD), "...and both config files are the new release's\n");
    w_free(&w);
    /* hosts edited by the user (make_s1 leaves it so), win.ini not */
    w_clone(&w, &s1);
    plan_vs_apply("hosts edited, win.ini unedited", &w, &r2);
    NUT_CHECK(nufs_find(&w.fs, "system32/drivers/etc/hosts")->len == strlen(HOSTS_USER) && nufs_find(&w.fs, "win.ini")->len == strlen("W2" PAD), "...the edited one stays, the other is the new release's\n");
    w_free(&w);
    /* both edited, a program file damaged and one missing */
    w_clone(&w, &s1);
    nufs_put(&w.fs, "win.ini", "edited win.ini", 14);
    nufs_put(&w.fs, "system32/a.dll", "damaged", 7);
    w.iface.remove(w.iface.ctx, "system32/b.dll");
    plan_vs_apply("both config files edited, one program file damaged, one missing", &w, &r2);
    w_free(&w);
    /* no record at all: a system that setup installed */
    w_init(&w);
    nufs_put(&w.fs, "win.ini", "something else", 14);
    nufs_put(&w.fs, "system32/drivers/etc/hosts", "127.0.0.1 localhost\n", 20);
    nufs_put(&w.fs, "system32/a.dll", "other a", 7);
    plan_vs_apply("no record: existing config files stay, program files are replaced", &w, &r2);
    w_free(&w);
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

/* What the commands print (the plan and the outlook of nu_txn_plan) and what the apply then does, for the whole outcome: the removals, the refusals, whether
 * the record is written. want_noop: the apply must change and write nothing. */
static void outlook_vs_apply(const char *what, world *w, trel *rel, size_t want_remove, int want_noop, int want_rc)
{
    nu_plan plan;
    nu_txn_outlook ol;
    nu_txn_result res;
    nu_txn_blobs b;
    const char *off = NULL;
    int rc, rcp;

    rcp = nu_txn_plan(&w->env, &rel->rel, &plan, &off, &ol);
    b.get = blob_get; b.ctx = rel;
    rc = nu_txn_apply(&w->env, &rel->rel, &b, &res);
    NUT_CHECK(rcp == rc && rc == want_rc, "%s: plan and apply give the same answer (%s, %s, expected %s)\n", what, nu_code_name(rcp), nu_code_name(rc), nu_code_name(want_rc));
    if (rcp != NU_OK && rc == rcp)
        NUT_CHECK(off && !strcmp(off, res.offender), "%s: both name the same file (%s, %s)\n", what, off ? off : "-", res.offender);
    if (rcp == NU_OK && rc == NU_OK)
    {
        NUT_CHECK(ol.nremove == want_remove && res.nremoved == want_remove, "%s: removals: plan %u, apply %u, expected %u\n", what, (unsigned)ol.nremove, (unsigned)res.nremoved, (unsigned)want_remove);
        NUT_CHECK(ol.noop == want_noop && res.noop == want_noop, "%s: nothing to do: plan %d, apply %d, expected %d\n", what, ol.noop, res.noop, want_noop);
        NUT_CHECK(installed_seq(w) == rel->rel.seq, "%s: the record is at release %d afterwards (%d)\n", what, (int)rel->rel.seq, installed_seq(w));
        NUT_CHECK(!any_stage_file(w), "%s: no staged file left\n", what);
    }
    if (rcp == NU_OK)
    {
        nu_plan_free(&plan);
        nu_txn_outlook_free(&ol);
    }
    nu_txn_result_free(&res);
}

static void build_r_drop(trel *r)
{
    trel_init(r, 2);
    trel_add(r, "system32/a.dll", "A1" PAD, 0);
    trel_add(r, "system32/b.dll", "B1" PAD, 0);
    trel_add(r, "system32/drivers/etc/hosts", "127.0.0.1 localhost\n", 1);
    trel_add(r, "win.ini", "W1" PAD, 1);
    trel_add(r, "system32/same.dll", "S1" PAD, 0);
}

static void t_outlook(void)
{
    world s1, w;
    trel r1, r2, rd;
    nu_txn_result res;
    nu_txn_blobs b;
    int unf = -1, rc;

    make_s1(&s1, &r1);
    build_r2(&r2);
    build_r_drop(&rd);
    /* a release whose only change is that it drops a recorded file: applied and recorded, not "nothing to do" */
    w_clone(&w, &s1);
    outlook_vs_apply("release that only drops old.dll", &w, &rd, 1, 0, NU_OK);
    NUT_CHECK(!nufs_find(&w.fs, "system32/old.dll") && nufs_find(&w.fs, "system32/a.dll"), "...old.dll is gone, the rest stays\n");
    w_free(&w);
    /* the same release when the dropped file was changed by its user: not ours to remove, but the record still moves */
    w_clone(&w, &s1);
    nufs_put(&w.fs, "system32/old.dll", "user edit", 9);
    outlook_vs_apply("release that drops old.dll, which the user changed", &w, &rd, 0, 0, NU_OK);
    NUT_CHECK(nufs_find(&w.fs, "system32/old.dll") != NULL, "...the changed file stays\n");
    w_free(&w);
    /* removal and change together */
    w_clone(&w, &s1);
    outlook_vs_apply("release that drops one file and changes others", &w, &r2, 1, 0, NU_OK);
    w_free(&w);
    /* the removal of a boot-critical file refuses the release, the plan says so too */
    w_clone(&w, &s1);
    strcpy(w.boot, "system32/old.dll");
    outlook_vs_apply("release that drops a boot-critical file", &w, &r2, 0, 0, NU_E_BOOT_CRITICAL);
    NUT_CHECK(matches(&w.fs, X_OLD, NX) && installed_seq(&w) == 1, "...nothing changed\n");
    w_free(&w);
    /* a release equal to the disk, with no record: the record is written */
    w_clone(&w, &s1);
    w.iface.remove(w.iface.ctx, "system32/nitro/installed.json");
    NUT_CHECK(installed_seq(&w) == 0, "(the record was taken away)\n");
    outlook_vs_apply("release equal to the disk, no record", &w, &r1, 0, 0, NU_OK);
    w_free(&w);
    /* a release equal to the disk with the record at that release: nothing to do, nothing written */
    w_clone(&w, &s1);
    outlook_vs_apply("release equal to the disk, record at it", &w, &r1, 0, 1, NU_OK);
    w_free(&w);
    /* an unfinished update is seen without touching anything */
    w_clone(&w, &s1);
    rc = nu_txn_unfinished(&w.env, &unf);
    NUT_CHECK(rc == NU_OK && unf == 0, "a finished journal is not unfinished (%s, %d)\n", nu_code_name(rc), unf);
    b.get = blob_get; b.ctx = &r2;
    nufs_set_busy(&w.fs, "system32/b.dll", 1);
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    unf = -1;
    rc = nu_txn_unfinished(&w.env, &unf);
    NUT_CHECK(rc == NU_OK && unf == 1, "an update waiting for files in use is unfinished (%s, %d)\n", nu_code_name(rc), unf);
    nufs_set_busy(&w.fs, "system32/b.dll", 0);
    rc = nu_txn_recover(&w.env, &res);
    nu_txn_result_free(&res);
    rc = nu_txn_unfinished(&w.env, &unf);
    NUT_CHECK(rc == NU_OK && unf == 0, "after the recovery it is finished (%s, %d)\n", nu_code_name(rc), unf);
    w_free(&w);
    trel_free(&r1); trel_free(&r2); trel_free(&rd); w_free(&s1);
}

/* the persisted root chain: the text it is kept in, and the source that asks it only for what the mirror does not have */
typedef struct rcbase { int has2; } rcbase;

static int rc_base_fetch(void *ctx, const char *rel, size_t maxlen, uint8_t **data, size_t *len)
{
    rcbase *b = ctx;

    (void)maxlen;
    if (!strcmp(rel, "channels/test.json"))
    {
        *data = malloc(3); memcpy(*data, "abc", 3); *len = 3;
        return NU_OK;
    }
    if (b->has2 && !strcmp(rel, "root/2.root.json"))
    {
        *data = malloc(5); memcpy(*data, "fresh", 5); *len = 5;
        return NU_OK;
    }
    return NU_E_MISSING;
}

static void t_rootcache(void)
{
    nu_rootcache c, d, e;
    uint8_t *txt = NULL, *got = NULL;
    size_t tl = 0, gl = 0;
    rcbase base = { 0 };
    nu_source src;
    nu_chainsrc cs;
    int rc;
    static const char *const bad[] = {
        "{\"v\":2,\"files\":[]}",
        "{\"v\":1}",
        "{\"v\":1,\"files\":[{\"p\":\"root/2.root.json\",\"h\":\"6\"}]}",
        "{\"v\":1,\"files\":[{\"p\":\"root/2.root.json\",\"h\":\"6G\"}]}",
        "{\"v\":1,\"files\":[{\"p\":\"root/../x\",\"h\":\"61\"}]}",
        "{\"v\":1,\"files\":[{\"p\":\"channels/test.json\",\"h\":\"61\"}]}",
        "{\"v\":1,\"files\":[{\"p\":\"root/0.root.json\",\"h\":\"61\"}]}",
        "{\"v\":1,\"files\":[{\"p\":\"root/2.root.json.sig.sig\",\"h\":\"61\"}]}",
        "not json",
        "",
    };

    memset(&c, 0, sizeof(c));
    memset(&d, 0, sizeof(d));
    memset(&e, 0, sizeof(e));
    {
        static const char good[] = "{\"v\":1,\"files\":[{\"p\":\"root/2.root.json\",\"h\":\"6f6c64\"},{\"p\":\"root/2.root.json.sig\",\"h\":\"7369\"}]}";
        rc = nu_rootcache_parse((const uint8_t *)good, sizeof(good) - 1, &c);
    }
    NUT_CHECK(rc == NU_OK && c.n == 2 && c.len[0] == 3 && !memcmp(c.data[0], "old", 3), "the persisted root chain reads back: %s\n", nu_code_name(rc));
    rc = nu_rootcache_format(&c, &txt, &tl);
    NUT_CHECK(rc == NU_OK && nu_rootcache_parse(txt, tl, &d) == NU_OK && nu_rootcache_equal(&c, &d), "it formats and reads back equal\n");
    free(txt);
    nu_rootcache_free(&d);
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    {
        memset(&d, 0, sizeof(d));
        rc = nu_rootcache_parse((const uint8_t *)bad[i], strlen(bad[i]), &d);
        NUT_CHECK(rc != NU_OK && d.n == 0, "a file that is not a root chain is refused (%u): %s\n", (unsigned)i, nu_code_name(rc));
        nu_rootcache_free(&d);
    }

    src.fetch = rc_base_fetch;
    src.ctx = &base;
    nu_chainsrc_init(&cs, &src, &c);
    rc = cs.pub.fetch(cs.pub.ctx, "root/2.root.json", 1000, &got, &gl);
    NUT_CHECK(rc == NU_OK && gl == 3 && !memcmp(got, "old", 3) && cs.used, "the mirror has no root/2: the persisted one answers\n");
    free(got);
    rc = cs.pub.fetch(cs.pub.ctx, "root/3.root.json", 1000, &got, &gl);
    NUT_CHECK(rc == NU_E_MISSING, "what neither has stays missing: %s\n", nu_code_name(rc));
    rc = cs.pub.fetch(cs.pub.ctx, "channels/test.json", 1000, &got, &gl);
    NUT_CHECK(rc == NU_OK && cs.rec.n == 1, "the channel is not recorded as part of the chain\n");
    free(got);
    rc = cs.pub.fetch(cs.pub.ctx, "root/2.root.json", 2, &got, &gl);
    NUT_CHECK(rc != NU_OK || gl <= 2, "the size limit holds for the persisted file too: %s\n", nu_code_name(rc));
    if (rc == NU_OK) free(got);
    nu_chainsrc_free(&cs);

    base.has2 = 1;
    nu_chainsrc_init(&cs, &src, &c);
    rc = cs.pub.fetch(cs.pub.ctx, "root/2.root.json", 1000, &got, &gl);
    NUT_CHECK(rc == NU_OK && gl == 5 && !memcmp(got, "fresh", 5) && !cs.used, "the mirror has root/2: the mirror answers, the persisted file is not asked\n");
    free(got);
    NUT_CHECK(cs.rec.n == 1 && !strcmp(cs.rec.path[0], "root/2.root.json") && !nu_rootcache_equal(&cs.rec, &c), "what the mirror served is recorded\n");
    nu_chainsrc_free(&cs);
    nu_chainsrc_init(&cs, &src, NULL);
    base.has2 = 0;
    rc = cs.pub.fetch(cs.pub.ctx, "root/2.root.json", 1000, &got, &gl);
    NUT_CHECK(rc == NU_E_MISSING && !cs.used, "without a persisted chain a missing root stays missing\n");
    nu_chainsrc_free(&cs);
    nu_rootcache_free(&c);
}

/* ---- components left out at installation ---- */
static int w_left(void *ctx, const char *dest)
{
    return !strcmp(ctx, dest);                      /* the one file this machine has left out */
}

static void t_left_out(void)
{
    static char a_dll[] = "system32/a.dll", new_dll[] = "bin/new.dll";
    world w, s1;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    nu_txn_report rep;
    int rc;

    make_s1(&s1, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;

    w_clone(&w, &s1);
    w.env.is_left_out = w_left; w.env.left_ctx = new_dll;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && !nufs_find(&w.fs, new_dll), "apply does not add a left-out file: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 0 && rep.nmissing == 0, "a left-out file is not missing: bad %u\n", (unsigned)rep.nbad);
    nu_txn_report_free(&rep);
    rc = nu_txn_repair(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.noop && !nufs_find(&w.fs, new_dll), "repair does not add it: %s, %u\n", nu_code_name(rc), (unsigned)res.nrepaired);
    nu_txn_result_free(&res);
    w.env.is_left_out = NULL;                       /* the component is installed again */
    rc = nu_txn_repair(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && res.nrepaired == 1 && nufs_find(&w.fs, new_dll), "repair adds it once the component is installed: %s, %u\n", nu_code_name(rc), (unsigned)res.nrepaired);
    nu_txn_result_free(&res);
    w.env.is_left_out = w_left;                     /* taken out again, as featmgr does it */
    w.iface.remove(w.iface.ctx, new_dll);
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 0, "a component removed later is not missing\n");
    nu_txn_report_free(&rep);
    w_free(&w);

    w_clone(&w, &s1);
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    nu_txn_result_free(&res);
    w.env.is_left_out = w_left; w.env.left_ctx = a_dll;
    w.iface.remove(w.iface.ctx, a_dll);             /* its component is removed after the update */
    rc = rc ? rc : nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_OK && installed_seq(&w) == 1 && !nufs_find(&w.fs, a_dll), "a roll-back does not bring a removed component's file back: %s\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    NUT_CHECK(nufs_find(&w.fs, "system32/b.dll") && !memcmp(nufs_find(&w.fs, "system32/b.dll")->data, "B1", 2), "...the other files are rolled back\n");
    rc = nu_txn_verify(&w.env, &rep);
    NUT_CHECK(rc == NU_OK && rep.nbad == 0, "...and nothing is missing: bad %u\n", (unsigned)rep.nbad);
    nu_txn_report_free(&rep);
    w_free(&w);

    w_clone(&w, &s1);
    w.env.is_left_out = w_left; w.env.left_ctx = a_dll;
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && nufs_find(&w.fs, a_dll) && !memcmp(nufs_find(&w.fs, a_dll)->data, "A2", 2), "a file that is there is updated whatever the record says\n");
    nu_txn_result_free(&res);
    w_free(&w);
    trel_free(&r1); trel_free(&r2); w_free(&s1);
}

/* ---- the update program alone, from a release the plan refuses as boot-critical ---- */
#define EF_K   "system32/ntoskrnl.exe"
#define EF_P   "system32/nitro-update.exe"
#define EF_A   "system32/a.dll"

/* release seq: kernel version k, update program version p, a.dll version a */
static void ef_rel(trel *r, int seq, int k, int p, int a)
{
    char kc[96], pc[96], ac[96];

    snprintf(kc, sizeof(kc), "KERNEL%d" PAD, k);
    snprintf(pc, sizeof(pc), "ENGINE%d" PAD, p);
    snprintf(ac, sizeof(ac), "A%d" PAD, a);
    trel_init(r, seq);
    trel_add(r, EF_K, kc, 0);
    trel_add(r, EF_A, ac, 0);
    trel_add(r, EF_P, pc, 0);
}

static void ef_put(world *w, const trel *r)
{
    for (size_t i = 0; i < r->n; i++)
        nufs_put(&w->fs, r->files[i].dest, r->plain[i], strlen(r->plain[i]));
}

/* the machine has exactly these versions */
static int ef_is(world *w, int k, int p, int a)
{
    char kc[96], pc[96], ac[96];

    snprintf(kc, sizeof(kc), "KERNEL%d" PAD, k);
    snprintf(pc, sizeof(pc), "ENGINE%d" PAD, p);
    snprintf(ac, sizeof(ac), "A%d" PAD, a);
    return content_is(&w->fs, EF_K, kc) && content_is(&w->fs, EF_P, pc) && content_is(&w->fs, EF_A, ac);
}

/* installed as setup does it (release 1), then release 1 applied so that there is a record, or not */
static void ef_machine(world *w, trel *r1, int record)
{
    nu_txn_result res;
    nu_txn_blobs b;
    int rc;

    w_init(w);
    ef_put(w, r1);
    if (record)
    {
        b.get = blob_get; b.ctx = r1;
        rc = nu_txn_apply(&w->env, &r1->rel, &b, &res);
        NUT_CHECK(rc == NU_OK && installed_seq(w) == 1, "release 1 recorded: %s\n", nu_code_name(rc));
        nu_txn_result_free(&res);
    }
    w->fs.ops = 0;
}

static int ef_apply(world *w, trel *r, int *state)
{
    nu_txn_result res;
    nu_txn_blobs b;
    int rc;

    b.get = blob_get; b.ctx = r;
    rc = nu_txn_apply(&w->env, &r->rel, &b, &res);
    if (state) *state = res.state;
    nu_txn_result_free(&res);
    return rc;
}

static int ef_engine(world *w, trel *r, int64_t image_seq, int *state)
{
    nu_txn_result res;
    nu_txn_blobs b;
    int rc;

    b.get = blob_get; b.ctx = r;
    rc = nu_txn_apply_engine(&w->env, &r->rel, image_seq, &b, &res);
    if (state) *state = res.state;
    nu_txn_result_free(&res);
    return rc;
}

static int ef_offered(world *w, trel *r, int64_t image_seq)
{
    const nu_file *f = NULL;
    int rc = nu_txn_engine_offer(&w->env, &r->rel, image_seq, &f);
    return !rc && f;
}

static int ef_record_clean(world *w)
{
    nu_txn_report rep;
    int stale = 1, good;

    good = !nu_txn_record_stale(&w->env, &stale) && !stale;
    if (nu_txn_verify(&w->env, &rep))
        return 0;
    good = good && !rep.nbad;
    nu_txn_report_free(&rep);
    return good;
}

static void t_engine_first(void)
{
    trel r1, r2, r3, r2n, r4, rx;
    world w, s;
    nu_txn_result res;
    int rc, state, record;

    ef_rel(&r1, 1, 1, 1, 1);
    ef_rel(&r2, 2, 2, 2, 2);            /* changes the kernel */
    ef_rel(&r3, 3, 3, 3, 3);            /* changes the kernel */
    ef_rel(&r2n, 2, 1, 2, 4);           /* an ordinary release */
    ef_rel(&r4, 4, 1, 4, 5);            /* an ordinary release after 3 */

    for (record = 0; record < 2; record++)
    {
        ef_machine(&s, &r1, record);
        rc = ef_apply(&s, &r3, NULL);
        NUT_CHECK(rc == NU_E_BOOT_CRITICAL && ef_is(&s, 1, 1, 1), "release 3 is refused whole (record %d): %s\n", record, nu_code_name(rc));
        NUT_CHECK(ef_offered(&s, &r3, 1), "its update program is offered (record %d)\n", record);
        w_clone(&w, &s);
        rc = ef_engine(&w, &r3, 1, &state);
        NUT_CHECK(rc == NU_OK && state == NU_TX_COMMITTED && ef_is(&w, 1, 3, 1) && !any_stage_file(&w),
                  "only the update program is installed (record %d): %s state %d\n", record, nu_code_name(rc), state);
        NUT_CHECK(installed_seq(&w) == 1 && ef_record_clean(&w), "the installed release stays 1 and the record is not stale (%d)\n", installed_seq(&w));
        {
            nu_txn_report rep;

            rc = nu_txn_verify(&w.env, &rep);
            NUT_CHECK(rc == NU_OK && rep.only_program == !record, "verify knows whether only the program is recorded (%d): %d\n", record, rep.only_program);
            if (!rc)
                nu_txn_report_free(&rep);
        }
        NUT_CHECK(!ef_offered(&w, &r3, 1) && ef_engine(&w, &r3, 1, NULL) == NU_E_NOTHING, "not offered twice\n");
        NUT_CHECK(ef_apply(&w, &r3, NULL) == NU_E_BOOT_CRITICAL && ef_is(&w, 1, 3, 1), "release 3 stays refused\n");
        rc = nu_txn_rollback(&w.env, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_E_NOTHING && ef_is(&w, 1, 3, 1), "a roll-back does not bring the older program back: %s\n", nu_code_name(rc));

        /* nothing older than release 3 replaces its program */
        NUT_CHECK(!ef_offered(&w, &r2, 1), "release 2 offers no older program\n");
        rc = ef_apply(&w, &r2n, &state);
        NUT_CHECK(rc == NU_OK && state == NU_TX_COMMITTED && ef_is(&w, 1, 3, 4) && installed_seq(&w) == 2 && ef_record_clean(&w),
                  "an ordinary release 2 installs its files and leaves the newer program: %s\n", nu_code_name(rc));
        NUT_CHECK(!ef_offered(&w, &r2, 1), "still remembered after that install\n");
        nufs_put(&w.fs, EF_A, "damaged", 7);
        {
            nu_txn_blobs b;
            b.get = blob_get; b.ctx = &r2n;
            rc = nu_txn_repair(&w.env, &r2n.rel, &b, &res);
            nu_txn_result_free(&res);
        }
        NUT_CHECK(rc == NU_OK && ef_is(&w, 1, 3, 4) && ef_record_clean(&w), "a repair of release 2 leaves the newer program: %s\n", nu_code_name(rc));
        rc = ef_apply(&w, &r4, NULL);
        NUT_CHECK(rc == NU_OK && ef_is(&w, 1, 4, 5) && installed_seq(&w) == 4 && ef_record_clean(&w), "release 4 installs its program: %s\n", nu_code_name(rc));
        rc = nu_txn_rollback(&w.env, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_OK && ef_is(&w, 1, 3, 4) && installed_seq(&w) == 2 && ef_record_clean(&w), "and can be rolled back: %s\n", nu_code_name(rc));
        rc = nu_txn_rollback(&w.env, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_OK && ef_is(&w, 1, 4, 5) && installed_seq(&w) == 4, "and done again: %s\n", nu_code_name(rc));
        w_free(&w);

        /* what gets no offer; nothing is written */
        w_clone(&w, &s);
        w.fs.mutations = 0;
        NUT_CHECK(!ef_offered(&w, &r3, 3) && !ef_offered(&w, &r3, 4), "an image of release 3 or newer takes nothing from release 3\n");
        NUT_CHECK(!ef_offered(&w, &r2n, 1), "a release that can be installed is not split\n");
        r3.rel.requires_reinstall = 1;
        NUT_CHECK(!ef_offered(&w, &r3, 1) && ef_engine(&w, &r3, 1, NULL) == NU_E_NOTHING, "a release that needs a new image\n");
        r3.rel.requires_reinstall = 0;
        r3.files[2].boot_critical = 1;
        NUT_CHECK(!ef_offered(&w, &r3, 1), "a release that calls its program boot-critical\n");
        r3.files[2].boot_critical = 0;
        ef_rel(&rx, 3, 3, 1, 3);
        NUT_CHECK(!ef_offered(&w, &rx, 1), "a release with the same program\n");
        trel_free(&rx);
        strcpy(w.boot, EF_P);
        NUT_CHECK(!ef_offered(&w, &r3, 1), "a machine that needs the program to start\n");
        w.boot[0] = 0;
        w.boot_unknown = 1;
        NUT_CHECK(!ef_offered(&w, &r3, 1) && ef_engine(&w, &r3, 1, NULL) == NU_E_BOOT_LIST, "a machine whose boot list cannot be read\n");
        w.boot_unknown = 0;
        /* a directory this engine may not change: offered, with and without a boot file beside it, in either order; another kind of refusal in the
         * same release still stops it */
        for (int shape = 0; shape < 3; shape++)
        {
            world d;

            trel_init(&rx, 3);
            if (shape == 0)
                trel_add(&rx, "nosuchdir/x.dll", "X" PAD, 0);
            if (shape < 2)
                trel_add(&rx, EF_K, "KERNEL3" PAD, 0);
            trel_add(&rx, EF_P, "ENGINE3" PAD, 0);
            if (shape > 0)
                trel_add(&rx, "nosuchdir/x.dll", "X" PAD, 0);
            trel_add(&rx, EF_A, "A3" PAD, 0);
            w.boot_unknown = 1;
            NUT_CHECK(!ef_offered(&w, &rx, 1) && ef_engine(&w, &rx, 1, NULL) == NU_E_BOOT_LIST, "refused directory and no boot list (%d)\n", shape);
            w.boot_unknown = 0;
            strcpy(w.boot, EF_A);
            rx.files[rx.n - 1].is_config = 1;
            rc = ef_engine(&w, &rx, 1, NULL);
            NUT_CHECK(rc == NU_E_CONFIG_CLASS, "refused directory and a config file the machine boots with (%d): %s\n", shape, nu_code_name(rc));
            rx.files[rx.n - 1].is_config = 0;
            w.boot[0] = 0;
            w_clone(&d, &w);
            rc = ef_apply(&d, &rx, NULL);
            NUT_CHECK(rc == NU_E_DIR_REFUSED && d.fs.mutations == 0, "an apply refuses the directory (%d): %s\n", shape, nu_code_name(rc));
            rc = ef_engine(&d, &rx, 1, &state);
            NUT_CHECK(rc == NU_OK && state == NU_TX_COMMITTED && ef_is(&d, 1, 3, 1) && !nufs_find(&d.fs, "nosuchdir/x.dll") && ef_record_clean(&d),
                      "and its update program is taken, nothing else (%d): %s\n", shape, nu_code_name(rc));
            w_free(&d);
            trel_free(&rx);
        }
        r3.files[1].is_config = 1;
        strcpy(w.boot, EF_A);
        rc = ef_engine(&w, &r3, 1, NULL);
        NUT_CHECK(rc == NU_E_CONFIG_CLASS, "a config file that the machine boots with: %s\n", nu_code_name(rc));
        r3.files[1].is_config = 0;
        w.boot[0] = 0;
        NUT_CHECK(w.fs.mutations == 0 && ef_is(&w, 1, 1, 1), "none of this wrote anything (%u)\n", w.fs.mutations);
        w.fs.hash_fail_path = EF_A;
        rc = ef_engine(&w, &r3, 1, NULL);
        NUT_CHECK(rc == NU_E_MISSING && !ef_offered(&w, &r3, 1) && w.fs.mutations == 0, "a file of the release that cannot be read: %s\n", nu_code_name(rc));
        w.fs.hash_fail_path = NULL;
        w.fs.untrusted_all = 1;
        rc = ef_engine(&w, &r3, 1, NULL);
        NUT_CHECK(rc == NU_E_DIR_REFUSED && ef_is(&w, 1, 1, 1) && w.fs.mutations == 0, "a volume without access control: %s\n", nu_code_name(rc));
        w.fs.untrusted_all = 0;
        NUT_CHECK(!nu_hold_set(&w.env) && ef_engine(&w, &r3, 1, NULL) == NU_E_HELD && ef_is(&w, 1, 1, 1), "updates on hold\n");
        w_free(&w);

        /* the program runs while it is replaced: the step before the logon finishes it */
        w_clone(&w, &s);
        nufs_set_busy(&w.fs, EF_P, 1);
        rc = ef_engine(&w, &r3, 1, &state);
        NUT_CHECK(rc == NU_OK && state == NU_TX_PENDING && ef_is(&w, 1, 1, 1), "waits for the restart: %s state %d\n", nu_code_name(rc), state);
        {
            int needed = 0, unfinished = 0;
            NUT_CHECK(!nu_txn_unfinished(&w.env, &unfinished) && unfinished && !nu_txn_boot_pending(&w.env, &needed) && needed,
                      "it is an unfinished update with work for the boot step\n");
        }
        nufs_reboot(&w.fs, FF_KEPT);
        rc = nu_txn_recover(&w.env, &res);
        nu_txn_result_free(&res);
        NUT_CHECK(rc == NU_OK && ef_is(&w, 1, 3, 1) && installed_seq(&w) == 1 && ef_record_clean(&w), "finished after the restart: %s\n", nu_code_name(rc));
        w_free(&w);

        /* power cut at every operation, the program free or in use */
        for (int busy = 0; busy < 2; busy++)
        {
            unsigned nops, bad = 0, runs = 0, nold = 0, nnew = 0;

            w_clone(&w, &s);
            nufs_set_busy(&w.fs, EF_P, busy);
            w.fs.ops = 0;
            ef_engine(&w, &r3, 1, NULL);
            nops = w.fs.ops;
            w_free(&w);
            for (unsigned k = 1; k <= nops; k++)
                for (int v = 0; v < FF_NVARIANT; v++)
                {
                    int needed = 0, old, good;

                    w_clone(&w, &s);
                    nufs_set_busy(&w.fs, EF_P, busy);
                    w.fs.ops = 0;
                    w.fs.crash_at = k;
                    ef_engine(&w, &r3, 1, NULL);
                    nufs_reboot(&w.fs, v);
                    rc = nu_txn_boot_pending(&w.env, &needed);
                    if (!rc)
                    {
                        rc = nu_txn_recover(&w.env, &res);
                        nu_txn_result_free(&res);
                    }
                    old = ef_is(&w, 1, 1, 1);
                    good = !rc && (old || ef_is(&w, 1, 3, 1)) && !any_stage_file(&w) && installed_seq(&w) == (record ? 1 : old ? 0 : 1);
                    if (good && (record || !old))
                        good = ef_record_clean(&w);
                    if (good && old)                      /* and the next run does it */
                        good = ef_engine(&w, &r3, 1, NULL) == NU_OK && ef_is(&w, 1, 3, 1) && ef_record_clean(&w);
                    if (good)
                        good = !ef_offered(&w, &r2, 1);
                    old ? nold++ : nnew++;
                    bad += !good;
                    runs++;
                    w_free(&w);
                }
            NUT_CHECK(!bad && nold && nnew, "power cuts (record %d busy %d): %u of %u runs wrong; %u ended with the old program, %u with the new\n",
                      record, busy, bad, runs, nold, nnew);
        }
        w_free(&s);
    }

    /* newer means above all three numbers, the image's, the installed release's and the one the program on the disk came from: each alone stops it */
    {
        trel o4, n3, n4, n5, up;

        ef_rel(&o4, 4, 1, 4, 5);            /* an ordinary release 4 */
        ef_rel(&n3, 3, 3, 9, 3);            /* each changes the kernel and has a program of its own */
        ef_rel(&n4, 4, 3, 9, 3);
        ef_rel(&n5, 5, 5, 9, 5);
        ef_machine(&w, &r1, 1);
        rc = ef_apply(&w, &o4, NULL);
        NUT_CHECK(rc == NU_OK && installed_seq(&w) == 4, "release 4 installed: %s\n", nu_code_name(rc));
        NUT_CHECK(!ef_offered(&w, &n3, 1) && !ef_offered(&w, &n4, 1), "the installed number: nothing up to release 4 offers a program\n");
        NUT_CHECK(ef_offered(&w, &n5, 4) && !ef_offered(&w, &n5, 5), "the image number: release 5 above image 4, not above image 5\n");
        w_free(&w);

        ef_machine(&w, &r1, 1);
        rc = ef_engine(&w, &r3, 1, NULL);
        NUT_CHECK(rc == NU_OK && installed_seq(&w) == 1, "the program of release 3 taken: %s\n", nu_code_name(rc));
        NUT_CHECK(!ef_offered(&w, &n3, 1) && ef_offered(&w, &n4, 1), "the program's number: release 3 offers no other program, release 4 does\n");

        /* a release that spells the program's path in another case leaves the newer program all the same */
        trel_init(&up, 2);
        trel_add(&up, EF_K, "KERNEL1" PAD, 0);
        trel_add(&up, EF_A, "A4" PAD, 0);
        trel_add(&up, "System32/Nitro-Update.EXE", "ENGINE2" PAD, 0);
        rc = ef_apply(&w, &up, NULL);
        NUT_CHECK(rc == NU_OK && installed_seq(&w) == 2 && ef_is(&w, 1, 3, 4) && ef_record_clean(&w), "another spelling: %s\n", nu_code_name(rc));
        trel_free(&up); trel_free(&o4); trel_free(&n3); trel_free(&n4); trel_free(&n5); w_free(&w);
    }

    /* a release that lists registry operations: refused whole by an apply and a repair, its update program taken */
    {
        trel q;

        ef_rel(&q, 3, 1, 3, 3);
        q.rel.nregops = 1;
        ef_machine(&w, &r1, 1);
        w.fs.mutations = 0;
        rc = ef_apply(&w, &q, NULL);
        NUT_CHECK(rc == NU_E_REGISTRY_OPS && w.fs.mutations == 0 && ef_is(&w, 1, 1, 1), "an apply refuses it: %s\n", nu_code_name(rc));
        r1.rel.nregops = 1;
        {
            nu_txn_blobs b;
            b.get = blob_get; b.ctx = &r1;
            rc = nu_txn_repair(&w.env, &r1.rel, &b, &res);
            nu_txn_result_free(&res);
        }
        r1.rel.nregops = 0;
        NUT_CHECK(rc == NU_E_REGISTRY_OPS && w.fs.mutations == 0, "a repair refuses one too: %s\n", nu_code_name(rc));
        rc = ef_engine(&w, &q, 1, &state);
        NUT_CHECK(rc == NU_OK && state == NU_TX_COMMITTED && ef_is(&w, 1, 3, 1) && installed_seq(&w) == 1 && ef_record_clean(&w),
                  "its update program is taken alone: %s\n", nu_code_name(rc));
        trel_free(&q); w_free(&w);
    }

    /* a file the release no longer has and the machine boots with is a boot-critical refusal too */
    {
        trel o1;

        ef_rel(&o1, 1, 1, 1, 1);
        trel_add(&o1, "system32/drivers/old.sys", "OLD" PAD, 0);
        ef_machine(&w, &o1, 1);
        strcpy(w.boot, "system32/drivers/old.sys");
        ef_rel(&rx, 3, 1, 3, 3);
        rc = ef_apply(&w, &rx, NULL);
        NUT_CHECK(rc == NU_E_BOOT_CRITICAL, "a release that removes a boot file is refused: %s\n", nu_code_name(rc));
        rc = ef_engine(&w, &rx, 1, &state);
        NUT_CHECK(rc == NU_OK && state == NU_TX_COMMITTED && ef_is(&w, 1, 3, 1) && nufs_find(&w.fs, "system32/drivers/old.sys") && ef_record_clean(&w),
                  "and its update program is taken: %s\n", nu_code_name(rc));
        trel_free(&rx); trel_free(&o1); w_free(&w);
    }
    trel_free(&r1); trel_free(&r2); trel_free(&r3); trel_free(&r2n); trel_free(&r4);
}

/* the time bound of the step before the logon, with this loop as its clock */
static unsigned watch_ends(unsigned every, unsigned until, int *how)
{
    nu_watch w = { 0 };
    unsigned long progress = 0;
    unsigned t;
    int v = NU_WATCH_GO;

    for (t = 1; t <= 100000 && v == NU_WATCH_GO; t++)
    {
        if (every && t <= until && t % every == 0)
            progress++;                             /* something got done in this second */
        v = nu_watch_second(&w, progress);
    }
    *how = v;
    return w.elapsed;
}

static void t_watch(void)
{
    nu_watch w = { 0 };
    unsigned t;
    int how;

    t = watch_ends(0, 0, &how);
    NUT_CHECK(how == NU_WATCH_STALLED && t == NU_WATCH_STALL_SECONDS, "nothing moves: ended for that after the stall time (%d, %u s)\n", how, t);
    t = watch_ends(NU_WATCH_STALL_SECONDS - 1, NU_WATCH_TOTAL_SECONDS / 2, &how);
    NUT_CHECK(how == NU_WATCH_STALLED && t > NU_WATCH_TOTAL_SECONDS / 2 && t <= NU_WATCH_TOTAL_SECONDS / 2 + NU_WATCH_STALL_SECONDS,
              "slow steady progress goes on, and is ended the stall time after it stops (%d, %u s)\n", how, t);
    t = watch_ends(NU_WATCH_STALL_SECONDS - 1, 100000, &how);
    NUT_CHECK(how == NU_WATCH_OVER && t == NU_WATCH_TOTAL_SECONDS, "progress that never ends: ended at the total (%d, %u s)\n", how, t);
    t = watch_ends(1, 100000, &how);
    NUT_CHECK(how == NU_WATCH_OVER && t == NU_WATCH_TOTAL_SECONDS, "fast progress too (%d, %u s)\n", how, t);
    /* the count may wrap: any change is progress */
    w.last = (unsigned long)-1;
    w.idle = NU_WATCH_STALL_SECONDS - 1;
    how = nu_watch_second(&w, 0);
    NUT_CHECK(how == NU_WATCH_GO && w.idle == 0, "a count that wrapped is a change (%d, idle %u)\n", how, w.idle);
}

/* a large file written to a slow disk, one second of the clock per 5 MiB that reaches it: flushed in steps, or all at the end */
static int flush_survives(size_t len, size_t step)
{
    nu_watch w = { 0 };
    nu_progress p = { 0, 0 };
    size_t done = 0, dirty = 0, per_second = 5u << 20;
    int v = NU_WATCH_GO;

    while (done < len && v == NU_WATCH_GO)
    {
        size_t before = done;
        done += 1u << 20;
        dirty += 1u << 20;
        nu_progress_bytes(&p, 1u << 20);                    /* the write into the cache takes no time */
        if (step ? nu_flush_due(before, done, len) || done >= len : done >= len)
        {
            size_t s;
            for (s = 0; s < (dirty + per_second - 1) / per_second && v == NU_WATCH_GO; s++)
                v = nu_watch_second(&w, p.count);           /* inside one flush: nothing moves */
            nu_progress_step(&p);
            dirty = 0;
        }
    }
    return v == NU_WATCH_GO;
}

static void t_progress(void)
{
    NUT_CHECK(flush_survives(512u << 20, NU_FLUSH_STEP), "the largest file at 5 MB/s, flushed in steps, is not ended\n");
    NUT_CHECK(!flush_survives(256u << 20, 0), "the same disk with one flush at the end: 256 MiB is ended\n");
    NUT_CHECK(nu_flush_due(NU_FLUSH_STEP - 1, NU_FLUSH_STEP, NU_FLUSH_STEP + 1) && !nu_flush_due(0, 1u << 20, 512u << 20) &&
              !nu_flush_due(NU_FLUSH_STEP - 1, NU_FLUSH_STEP, NU_FLUSH_STEP), "a flush falls due at each step boundary, never at the end\n");
}

/* the record of attempts that never finished, on the fake file system */
static void boot_record_put(world *w, const char *text, size_t n)
{
    w->iface.remove(w->iface.ctx, NU_BOOT_RECORD);
    w->iface.write_new(w->iface.ctx, NU_BOOT_RECORD, (const uint8_t *)text, n);
}

static void t_boot_attempts(void)
{
    static const char *const garbage[] = { "", "x", "started ", "started 3", "started 9999 0123456789abcdef\n", "started -1 0123456789abcdef\n",
                                           "started 3 short\n", "finished rc=0 ms=5\n", "started 99999999999999999999 x\n" };
    world w;
    uint8_t *d = NULL;
    size_t n = 0, i;
    char big[200];

    w_init(&w);
    w.iface.mkdirs(w.iface.ctx, NU_P_ENGINE);
    w.iface.write_new(w.iface.ctx, NU_P_JOURNAL, (const uint8_t *)"{\"k\":\"PLAN\",\"a\":1}\nmore", 22);
    NUT_CHECK(NU_BOOT_ATTEMPTS == 3, "three attempts are the limit\n");
    for (i = 1; i <= 3; i++)
    {
        NUT_CHECK(nu_boot_attempt(&w.iface) == 0, "attempt %u of one transaction runs\n", (unsigned)i);
        NUT_CHECK(w.iface.read(w.iface.ctx, NU_BOOT_RECORD, &d, &n, 160) == NU_FS_OK && nu_boot_record_count(d, n, NULL) == i, "and is recorded\n");
        free(d);
        d = NULL;
    }
    NUT_CHECK(nu_boot_attempt(&w.iface) == 1 && nu_boot_attempt(&w.iface) == 1, "after that it is left alone, boot after boot\n");
    w.iface.remove(w.iface.ctx, NU_P_JOURNAL);
    w.iface.write_new(w.iface.ctx, NU_P_JOURNAL, (const uint8_t *)"{\"k\":\"PLAN\",\"a\":2}\n", 20);
    NUT_CHECK(nu_boot_attempt(&w.iface) == 0, "another transaction starts afresh\n");
    nu_boot_settled(&w.iface);
    NUT_CHECK(w.iface.read(w.iface.ctx, NU_BOOT_RECORD, &d, &n, 160) == NU_FS_NOENT, "no work left: the record of attempts goes\n");
    boot_record_put(&w, "finished rc=0 ms=5\n", 19);
    nu_boot_settled(&w.iface);
    NUT_CHECK(w.iface.read(w.iface.ctx, NU_BOOT_RECORD, &d, &n, 160) == NU_FS_OK, "a result stays\n");
    free(d);
    for (i = 0; i < sizeof(garbage) / sizeof(garbage[0]); i++)
    {
        boot_record_put(&w, garbage[i], strlen(garbage[i]));
        NUT_CHECK(nu_boot_attempt(&w.iface) == 0, "garbage %u in the record: the step runs\n", (unsigned)i);
    }
    w.fs.untrusted_dir = NU_P_ENGINE;
    boot_record_put(&w, "started 3 0123456789abcdef\n", 27);
    NUT_CHECK(nu_boot_attempt(&w.iface) == 0, "a record in a directory others can write in is not listened to\n");
    w.fs.untrusted_dir = NULL;
    memset(big, '9', sizeof(big));
    boot_record_put(&w, big, sizeof(big));
    NUT_CHECK(nu_boot_attempt(&w.iface) == 0, "a record too large to be one: the step runs\n");
    w_free(&w);
}

/* a new transaction takes the record of attempts away first, and one that cannot be removed stops it before anything is written */
static void t_boot_forget(void)
{
    static const char rec[] = "started 3 0123456789abcdef\n";
    world w;
    trel r1, r2;
    nu_txn_result res;
    nu_txn_blobs b;
    uint8_t *d = NULL, *before = NULL, *after = NULL;
    size_t n = 0, nb = 0, na = 0;
    int rc;

    make_s1(&w, &r1);
    build_r2(&r2);
    b.get = blob_get; b.ctx = &r2;
    NUT_CHECK(nu_txn_forget_boot_attempts(&w.env) == NU_OK, "no record: nothing to forget\n");

    boot_record_put(&w, rec, sizeof(rec) - 1);
    nufs_set_busy(&w.fs, NU_BOOT_RECORD, 1);
    w.iface.read(w.iface.ctx, NU_P_JOURNAL, &before, &nb, NU_TXN_MAX_META);
    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    w.iface.read(w.iface.ctx, NU_P_JOURNAL, &after, &na, NU_TXN_MAX_META);
    NUT_CHECK(rc == NU_E_FS && before && after && nb == na && !memcmp(before, after, na), "a record that cannot be removed: no new journal (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    free(before);
    free(after);
    nufs_set_busy(&w.fs, NU_BOOT_RECORD, 0);

    rc = nu_txn_apply(&w.env, &r2.rel, &b, &res);
    NUT_CHECK(rc == NU_OK && w.iface.read(w.iface.ctx, NU_BOOT_RECORD, &d, &n, 160) == NU_FS_NOENT, "an update that starts takes the record away (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);

    boot_record_put(&w, rec, sizeof(rec) - 1);
    rc = nu_txn_rollback(&w.env, &res);
    NUT_CHECK(rc == NU_OK && w.iface.read(w.iface.ctx, NU_BOOT_RECORD, &d, &n, 160) == NU_FS_NOENT, "so does a rollback (%s)\n", nu_code_name(rc));
    nu_txn_result_free(&res);
    free(d);
    trel_free(&r1);
    trel_free(&r2);
    w_free(&w);
}

static void nut_run(int quick)
{
    t_watch();
    t_boot_forget();
    t_progress();
    t_boot_attempts();
    t_left_out();
    t_basic();
    t_rootcache();
    t_setup_layout();
    t_plan_is_apply();
    t_outlook();
    t_rights();
    t_hostile_records();
    t_other_installation();
    t_installation_mark();
    t_stuck_journal();
    t_refusals();
    t_kept_boot();
    t_builtin_damaged();
    t_mark_dropped();
    t_other_format();
    t_format_values();
    t_busy();
    t_journal_damage();
    t_boot_rbstart();
    t_hooks();
    t_verify_repair();
    t_matrix(quick);
    t_fakefs();
    t_engine_rules();
    t_engine_first();
    t_pending_then_changed();
    t_pending_freed_same_boot();
    t_engine_checks();
    t_flush_failures();
    t_changed_after_cut(quick);
    t_rollback_cuts(quick);
}
