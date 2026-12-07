/*
 * PROJECT:     ReactOS System Control Panel Applet
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Remote tab: reading the output of "nrdpctl status" and choosing what the page shows and does
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Plain C on purpose (no window, no process, no registry): the API test compiles this file as it is.
 */

#ifndef __SYSDM_REMOTELOGIC_H
#define __SYSDM_REMOTELOGIC_H

#include <windef.h>

#define REMOTE_DEFAULT_PORT 3389
#define REMOTE_FINGERPRINT_CCH 65

typedef enum _REMOTE_SERVICE
{
    REMOTE_SERVICE_UNKNOWN = 0,
    REMOTE_SERVICE_STOPPED,
    REMOTE_SERVICE_RUNNING,
    REMOTE_SERVICE_OTHER /* start pending, stop pending, paused, ... */
} REMOTE_SERVICE;

typedef enum _REMOTE_START
{
    REMOTE_START_UNKNOWN = 0,
    REMOTE_START_AUTOMATIC,
    REMOTE_START_DEMAND,
    REMOTE_START_DISABLED,
    REMOTE_START_OTHER
} REMOTE_START;

typedef struct _REMOTE_STATUS
{
    BOOL ServiceLine;     /* a "service:" line was found (the tool ran and answered) */
    BOOL NotInstalled;    /* "service: not installed" */
    REMOTE_SERVICE Service;
    REMOTE_START Start;
    BOOL RuleLine;        /* a "firewall rule" line was found */
    BOOL RuleEnabled;
    BOOL Shadow;          /* administrators may connect while another user is signed in */
    UINT Port;            /* from the firewall rule line, REMOTE_DEFAULT_PORT when absent */
    char Fingerprint[REMOTE_FINGERPRINT_CCH]; /* certificate SHA-256, lower case hex, empty when not printed */
} REMOTE_STATUS;

typedef enum _REMOTE_PAGE
{
    REMOTE_PAGE_UNKNOWN = 0,   /* the state could not be read */
    REMOTE_PAGE_NOT_INSTALLED, /* the feature is not installed */
    REMOTE_PAGE_ON,            /* service running, starts automatically, firewall rule enabled */
    REMOTE_PAGE_OFF,           /* service stopped, disabled, firewall rule disabled */
    REMOTE_PAGE_MIXED          /* anything else: the three parts do not agree */
} REMOTE_PAGE;

/* what Apply has to run: bit flags, each is one call of the control tool */
#define REMOTE_DO_ON         0x1
#define REMOTE_DO_OFF        0x2
#define REMOTE_DO_SHADOW_ON  0x4
#define REMOTE_DO_SHADOW_OFF 0x8

/* The text the tool printed for "status" (any line ending). Returns FALSE when it holds no "service:" line. */
BOOL RemoteParseStatus(const char *Text, REMOTE_STATUS *Status);

/* ToolPresent: the control tool exists on disk. */
REMOTE_PAGE RemoteChoosePage(BOOL ToolPresent, const REMOTE_STATUS *Status);

/*
 * What the user's choices need, compared with the state that was loaded.
 * WantAllow: 1 = "allow", 0 = "do not allow", -1 = neither radio button chosen (nothing asked).
 * Nothing is asked of the tool for a choice that already is the state.
 */
UINT RemoteApplyPlan(REMOTE_PAGE Page, const REMOTE_STATUS *Loaded, int WantAllow, BOOL WantShadow);

#endif /* __SYSDM_REMOTELOGIC_H */
