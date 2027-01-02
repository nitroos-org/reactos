/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The limits of the step before the logon: its time bound (without a clock of its own: the caller asks once a second), the count of
 *              what got done, and the record of the attempts that never finished
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */
#ifndef NU_WATCH_H
#define NU_WATCH_H

#include <stdlib.h>
#include <string.h>
#include "nu_core.h"
#include "nu_txn.h"

/* The step before the logon is ended when nothing moved for NU_WATCH_STALL_SECONDS, and after NU_WATCH_TOTAL_SECONDS whatever moves. A large
 * update on a slow disk goes on as long as it gets somewhere; the machine boots in any case. */
#define NU_WATCH_STALL_SECONDS 30
#define NU_WATCH_TOTAL_SECONDS (15 * 60)

typedef struct nu_watch
{
    unsigned elapsed;       /* seconds asked so far */
    unsigned idle;          /* seconds since the progress count last changed */
    unsigned long last;     /* the progress count at the last change */
} nu_watch;

enum { NU_WATCH_GO = 0, NU_WATCH_STALLED, NU_WATCH_OVER };

/* One second has passed and the progress count is 'progress' (only a change counts, so the count may wrap). */
static __inline int nu_watch_second(nu_watch *w, unsigned long progress)
{
    w->elapsed++;
    if (progress != w->last)
    {
        w->last = progress;
        w->idle = 0;
    }
    else
        w->idle++;
    if (w->elapsed >= NU_WATCH_TOTAL_SECONDS)
        return NU_WATCH_OVER;
    return w->idle >= NU_WATCH_STALL_SECONDS ? NU_WATCH_STALLED : NU_WATCH_GO;
}

/* ---- what got done ---- */
#define NU_PROGRESS_BYTES (1u << 20)        /* this much read or written is one mark */
#define NU_FLUSH_STEP     (16u << 20)       /* a large file is flushed this often while it is written: one flush of all of it can take longer than the stall time */

typedef struct nu_progress
{
    volatile unsigned long count;           /* read by the watchdog thread, written by the thread that works */
    unsigned long bytes;
} nu_progress;

static __inline void nu_progress_step(nu_progress *p) { p->count++; }

static __inline void nu_progress_bytes(nu_progress *p, size_t n)
{
    p->bytes += (unsigned long)n;
    if (p->bytes >= NU_PROGRESS_BYTES)
    {
        p->bytes = 0;
        nu_progress_step(p);
    }
}

/* after a write that took the file from 'before' to 'done' bytes of 'len': is a flush due now (the last one is the caller's own) */
static __inline int nu_flush_due(size_t before, size_t done, size_t len)
{
    return done < len && before / NU_FLUSH_STEP != done / NU_FLUSH_STEP;
}

/* ---- attempts that never finished ---- */
/* The step writes "started N TAG" before it finishes anything and its result over that when it is done; TAG names the transaction. After
 * NU_BOOT_ATTEMPTS attempts at one transaction that never came to a result, it leaves that transaction alone, so that no machine waits for the
 * whole time bound at every boot for ever. The file is in the engine directory and is read as untrusted text: whatever it holds, the step only
 * runs or does not. */
#define NU_BOOT_RECORD   NU_P_ENGINE "/bootrec.last"
#define NU_BOOT_ATTEMPTS 3
#define NU_BOOT_TAG_LEN  16

/* the number of attempts in a record (1 to 999), 0 when it is not such a record; with a tag, only for that transaction */
static __inline unsigned nu_boot_record_count(const uint8_t *d, size_t n, const char *tag)
{
    size_t i = 8, k;
    unsigned v = 0;

    if (n < 8 || memcmp(d, "started ", 8))
        return 0;
    for (k = 0; i < n && k < 3 && d[i] >= '0' && d[i] <= '9'; i++, k++)
        v = v * 10 + (d[i] - '0');
    if (!k || i >= n || d[i] != ' ' || n - i - 1 < NU_BOOT_TAG_LEN)
        return 0;
    if (tag && memcmp(d + i + 1, tag, NU_BOOT_TAG_LEN))
        return 0;
    return v;
}

static __inline void nu_boot_record_write(nu_fs *fs, const char *line, size_t n)
{
    fs->remove(fs->ctx, NU_BOOT_RECORD);
    if (fs->write_new(fs->ctx, NU_BOOT_RECORD, (const uint8_t *)line, n) == NU_FS_OK)
    {
        fs->flush(fs->ctx, NU_BOOT_RECORD);
        fs->flush_dir(fs->ctx, NU_P_ENGINE);
    }
}

/* Called when the journal has work: 0 = go on (the attempt is recorded), 1 = leave this transaction alone. Anything that cannot be read or
 * written means "go on": the record only ever holds the step back after NU_BOOT_ATTEMPTS records that were really there. */
static __inline int nu_boot_attempt(nu_fs *fs)
{
    uint8_t *d = NULL, h[32];
    size_t n = 0, first = 0;
    char hex[65], line[96];
    unsigned prev = 0, count;
    int stop, len = 0;

    if (!fs->dir_trusted || fs->dir_trusted(fs->ctx, NU_P_ENGINE) != NU_FS_OK)
        return 0;
    if (fs->read(fs->ctx, NU_P_JOURNAL, &d, &n, NU_TXN_MAX_META) != NU_FS_OK)
        return 0;
    while (first < n && d[first] != '\n')                   /* the first record is the plan: it stays the same while the transaction is worked on */
        first++;
    nu_sha256_buf(d, first, h);
    nu_hex(h, 32, hex);
    free(d);
    d = NULL;
    if (fs->read(fs->ctx, NU_BOOT_RECORD, &d, &n, 160) == NU_FS_OK)
    {
        prev = nu_boot_record_count(d, n, hex);
        free(d);
    }
    stop = prev >= NU_BOOT_ATTEMPTS;
    count = stop ? prev : prev + 1;
    memcpy(line, "started ", 8);
    len = 8;
    if (count >= 100) line[len++] = (char)('0' + count / 100 % 10);
    if (count >= 10) line[len++] = (char)('0' + count / 10 % 10);
    line[len++] = (char)('0' + count % 10);
    line[len++] = ' ';
    memcpy(line + len, hex, NU_BOOT_TAG_LEN);
    len += NU_BOOT_TAG_LEN;
    if (stop)
    {
        static const char why[] = " ended 3 times, pending files wait";
        memcpy(line + len, why, sizeof(why) - 1);
        len += (int)sizeof(why) - 1;
    }
    line[len++] = '\n';
    nu_boot_record_write(fs, line, (size_t)len);
    return stop;
}

/* Called when the journal has no work: a record of unfinished attempts is of a transaction that has since been finished. */
static __inline void nu_boot_settled(nu_fs *fs)
{
    uint8_t *d = NULL;
    size_t n = 0;

    if (!fs->dir_trusted || fs->dir_trusted(fs->ctx, NU_P_ENGINE) != NU_FS_OK)
        return;
    if (fs->read(fs->ctx, NU_BOOT_RECORD, &d, &n, 160) != NU_FS_OK)
        return;
    if (nu_boot_record_count(d, n, NULL))
        fs->remove(fs->ctx, NU_BOOT_RECORD);
    free(d);
}

#endif
