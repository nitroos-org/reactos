/*
 * PROJECT:     ReactOS System Control Panel Applet
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Remote tab: reading the output of "nrdpctl status" and choosing what the page shows and does
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <string.h>
#include <stdlib.h>

#include "remotelogic.h"

/* TRUE when Line (Len chars, not terminated) starts with Prefix; Rest is set to the text after it, blanks skipped */
static BOOL
LineStarts(const char *Line, size_t Len, const char *Prefix, const char **Rest)
{
    size_t n = strlen(Prefix);

    if (Len < n || strncmp(Line, Prefix, n) != 0)
        return FALSE;
    Line += n;
    Len -= n;
    while (Len && (*Line == ' ' || *Line == '\t'))
    {
        Line++;
        Len--;
    }
    *Rest = Line;
    return TRUE;
}

static BOOL
WordIs(const char *Text, const char *End, const char *Word)
{
    size_t n = strlen(Word);

    return (size_t)(End - Text) >= n && strncmp(Text, Word, n) == 0;
}

BOOL
RemoteParseStatus(const char *Text, REMOTE_STATUS *Status)
{
    const char *p = Text;

    memset(Status, 0, sizeof(*Status));
    Status->Port = REMOTE_DEFAULT_PORT;
    if (!Text)
        return FALSE;

    while (*p)
    {
        const char *eol = p, *rest;
        size_t len;

        while (*eol && *eol != '\r' && *eol != '\n')
            eol++;
        len = (size_t)(eol - p);

        if (LineStarts(p, len, "service:", &rest))
        {
            Status->ServiceLine = TRUE;
            if (WordIs(rest, eol, "not installed"))
                Status->NotInstalled = TRUE;
            else if (WordIs(rest, eol, "running"))
                Status->Service = REMOTE_SERVICE_RUNNING;
            else if (WordIs(rest, eol, "stopped"))
                Status->Service = REMOTE_SERVICE_STOPPED;
            else
                Status->Service = REMOTE_SERVICE_OTHER;
        }
        else if (LineStarts(p, len, "start type:", &rest))
        {
            if (WordIs(rest, eol, "automatic"))
                Status->Start = REMOTE_START_AUTOMATIC;
            else if (WordIs(rest, eol, "demand"))
                Status->Start = REMOTE_START_DEMAND;
            else if (WordIs(rest, eol, "disabled"))
                Status->Start = REMOTE_START_DISABLED;
            else
                Status->Start = REMOTE_START_OTHER;
        }
        else if (LineStarts(p, len, "firewall rule (TCP", &rest))
        {
            /* "firewall rule (TCP 3389): enabled" / "disabled or absent" */
            const char *q = rest;
            UINT port = 0;

            while (q < eol && *q >= '0' && *q <= '9' && port < 65536)
                port = port * 10 + (UINT)(*q++ - '0');
            if (q > rest && port > 0 && port < 65536)
                Status->Port = port;
            while (q < eol && *q != ':')
                q++;
            if (q < eol)
                q++;
            while (q < eol && *q == ' ')
                q++;
            Status->RuleLine = TRUE;
            Status->RuleEnabled = WordIs(q, eol, "enabled");
        }
        else if (LineStarts(p, len, "administrators may connect while another user is signed in at the console:", &rest))
        {
            Status->Shadow = WordIs(rest, eol, "yes");
        }
        else if (LineStarts(p, len, "certificate SHA-256:", &rest))
        {
            size_t n = 0;

            while (rest + n < eol && n < REMOTE_FINGERPRINT_CCH - 1 &&
                   ((rest[n] >= '0' && rest[n] <= '9') || (rest[n] >= 'a' && rest[n] <= 'f') ||
                    (rest[n] >= 'A' && rest[n] <= 'F')))
                n++;
            memcpy(Status->Fingerprint, rest, n);
            Status->Fingerprint[n] = '\0';
        }

        p = eol;
        while (*p == '\r' || *p == '\n')
            p++;
    }

    return Status->ServiceLine;
}

REMOTE_PAGE
RemoteChoosePage(BOOL ToolPresent, const REMOTE_STATUS *Status)
{
    if (!ToolPresent)
        return REMOTE_PAGE_NOT_INSTALLED;
    if (!Status || !Status->ServiceLine)
        return REMOTE_PAGE_UNKNOWN;
    if (Status->NotInstalled)
        return REMOTE_PAGE_NOT_INSTALLED;

    if (Status->Service == REMOTE_SERVICE_RUNNING && Status->Start == REMOTE_START_AUTOMATIC && Status->RuleEnabled)
        return REMOTE_PAGE_ON;
    if (Status->Service == REMOTE_SERVICE_STOPPED && Status->Start == REMOTE_START_DISABLED && !Status->RuleEnabled)
        return REMOTE_PAGE_OFF;
    return REMOTE_PAGE_MIXED;
}

UINT
RemoteApplyPlan(REMOTE_PAGE Page, const REMOTE_STATUS *Loaded, int WantAllow, BOOL WantShadow)
{
    UINT plan = 0;

    if (Page != REMOTE_PAGE_ON && Page != REMOTE_PAGE_OFF && Page != REMOTE_PAGE_MIXED)
        return 0;

    if (WantAllow == 1 && Page != REMOTE_PAGE_ON)
        plan |= REMOTE_DO_ON;
    else if (WantAllow == 0 && Page != REMOTE_PAGE_OFF)
        plan |= REMOTE_DO_OFF;

    if (Loaded)
    {
        if (WantShadow && !Loaded->Shadow)
            plan |= REMOTE_DO_SHADOW_ON;
        else if (!WantShadow && Loaded->Shadow)
            plan |= REMOTE_DO_SHADOW_OFF;
    }
    return plan;
}
