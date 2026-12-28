/*
 * PROJECT:     NitroOS update engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The text of the persisted state (what nu_state_parse reads back). Its own file: it needs the C library's formatting, which the
 *              boot-time program (no C library) must not pull in with the verification code.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdio.h>
#include <string.h>
#include "nu_core.h"

/* "YYYY-MM-DDTHH:MM:SSZ" for an epoch time */
static void fmt_ts(int64_t t, char *out, size_t cap)
{
    int64_t days = t / 86400, rem = t % 86400, z, era, doe, yoe, y, doy, mp, d, m;

    if (rem < 0) { rem += 86400; days--; }
    z = days + 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2)
        y++;
    snprintf(out, cap, "%04lld-%02lld-%02lldT%02lld:%02lld:%02lldZ", (long long)y, (long long)m, (long long)d, (long long)(rem / 3600),
             (long long)(rem % 3600 / 60), (long long)(rem % 60));
}

/* state.json, the text nu_state_parse reads back; NU_E_TOO_BIG when it does not fit */
int nu_state_format(const nu_state *st, char *out, size_t cap)
{
    size_t len = 0;
    char ts[32];
    int n;

#define PUT(...) do { n = snprintf(out + len, cap - len, __VA_ARGS__); if (n < 0 || (size_t)n >= cap - len) return NU_E_TOO_BIG; len += (size_t)n; } while (0)
    if (cap < 2)
        return NU_E_TOO_BIG;
    PUT("{\"last_root_version\": %lld, \"installed_seq\": %lld", (long long)st->last_root_version, (long long)st->installed_seq);
    if (st->last_channel_seq || st->has_last_signed_at)
        PUT(", \"last_channel_seq\": %lld", (long long)st->last_channel_seq);
    if (st->has_last_signed_at)
    {
        fmt_ts(st->last_signed_at, ts, sizeof(ts));
        PUT(", \"last_signed_at\": \"%s\"", ts);
    }
    if (st->nch)
    {
        PUT(", \"channels\": {");
        for (unsigned i = 0; i < st->nch; i++)
        {
            PUT("%s\"%s\": {\"seq\": %lld", i ? ", " : "", st->ch[i].name, (long long)st->ch[i].seq);
            if (st->ch[i].has_signed_at)
            {
                fmt_ts(st->ch[i].signed_at, ts, sizeof(ts));
                PUT(", \"signed_at\": \"%s\"", ts);
            }
            PUT("}");
        }
        PUT("}");
    }
    PUT("}\n");
#undef PUT
    return NU_OK;
}
