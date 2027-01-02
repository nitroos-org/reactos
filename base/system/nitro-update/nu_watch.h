/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The time bound of the step before the logon, without a clock of its own: the caller asks once a second
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */
#ifndef NU_WATCH_H
#define NU_WATCH_H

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

#endif
