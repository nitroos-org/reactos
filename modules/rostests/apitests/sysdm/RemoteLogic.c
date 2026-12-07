/*
 * PROJECT:     ReactOS sysdm.cpl API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the Remote tab logic: reading "nrdpctl status" and choosing the page state and the actions
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The status texts are those of the control tool of the optional Remote Desktop package (its "status" command).
 */

#include <apitest.h>
#include <string.h>

#include "remotelogic.h"

static const char StatusOn[] =
    "service: running\n"
    "start type: automatic\n"
    "account: NT SERVICE\\NitroRdp\n"
    "firewall rule (TCP 3389): enabled\n"
    "administrators may connect while another user is signed in at the console: no (nrdpctl shadow on to allow)\n"
    "certificate SHA-256: 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\n";

static const char StatusOff[] =
    "service: stopped\r\n"
    "start type: disabled\r\n"
    "account: NT SERVICE\\NitroRdp\r\n"
    "firewall rule (TCP 3389): disabled or absent\r\n"
    "administrators may connect while another user is signed in at the console: yes (nrdpctl shadow off to change)\r\n";

static REMOTE_PAGE
PageOf(const char *Text, REMOTE_STATUS *Status)
{
    RemoteParseStatus(Text, Status);
    return RemoteChoosePage(TRUE, Status);
}

static void
TestParse(void)
{
    REMOTE_STATUS st;
    BOOL res;

    res = RemoteParseStatus(StatusOn, &st);
    ok(res, "status of a running service not parsed\n");
    ok(st.Service == REMOTE_SERVICE_RUNNING, "service %d\n", st.Service);
    ok(st.Start == REMOTE_START_AUTOMATIC, "start %d\n", st.Start);
    ok(st.RuleEnabled && st.RuleLine, "rule %d %d\n", st.RuleLine, st.RuleEnabled);
    ok(st.Port == 3389, "port %u\n", st.Port);
    ok(!st.Shadow, "shadow\n");
    ok(!strcmp(st.Fingerprint, "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"), "fingerprint '%s'\n", st.Fingerprint);

    res = RemoteParseStatus(StatusOff, &st);
    ok(res, "status of a stopped service not parsed\n");
    ok(st.Service == REMOTE_SERVICE_STOPPED, "service %d\n", st.Service);
    ok(st.Start == REMOTE_START_DISABLED, "start %d\n", st.Start);
    ok(st.RuleLine && !st.RuleEnabled, "rule %d %d\n", st.RuleLine, st.RuleEnabled);
    ok(st.Shadow, "shadow\n");
    ok(st.Fingerprint[0] == '\0', "fingerprint '%s'\n", st.Fingerprint);

    res = RemoteParseStatus("service: not installed\n", &st);
    ok(res && st.NotInstalled, "not installed: %d %d\n", res, st.NotInstalled);

    res = RemoteParseStatus("", &st);
    ok(!res && !st.ServiceLine, "empty text\n");
    res = RemoteParseStatus(NULL, &st);
    ok(!res, "NULL text\n");
    res = RemoteParseStatus("nrdpctl: something else went wrong\n", &st);
    ok(!res, "garbage\n");

    /* odd values: another port in the rule line, a service that is still starting, an unknown start type */
    RemoteParseStatus("service: start pending\nstart type: boot\nfirewall rule (TCP 3390): enabled\n", &st);
    ok(st.Service == REMOTE_SERVICE_OTHER, "service %d\n", st.Service);
    ok(st.Start == REMOTE_START_OTHER, "start %d\n", st.Start);
    ok(st.Port == 3390, "port %u\n", st.Port);
    /* a port that is not a port keeps the default */
    RemoteParseStatus("service: running\nfirewall rule (TCP 99999): enabled\n", &st);
    ok(st.Port == 3389, "port %u\n", st.Port);
    /* a fingerprint is cut at the first character that is not a hex digit and at 64 digits */
    RemoteParseStatus("service: running\ncertificate SHA-256: abcdefXYZ\n", &st);
    ok(!strcmp(st.Fingerprint, "abcdef"), "fingerprint '%s'\n", st.Fingerprint);
    RemoteParseStatus("service: running\ncertificate SHA-256: "
                      "00000000000000000000000000000000000000000000000000000000000000001111\n", &st);
    ok(strlen(st.Fingerprint) == 64, "fingerprint length %u\n", (unsigned)strlen(st.Fingerprint));
}

static void
TestPage(void)
{
    REMOTE_STATUS st;

    ok(PageOf(StatusOn, &st) == REMOTE_PAGE_ON, "on\n");
    ok(PageOf(StatusOff, &st) == REMOTE_PAGE_OFF, "off\n");
    ok(RemoteChoosePage(FALSE, &st) == REMOTE_PAGE_NOT_INSTALLED, "no tool\n");
    ok(RemoteChoosePage(FALSE, NULL) == REMOTE_PAGE_NOT_INSTALLED, "no tool, no status\n");
    ok(PageOf("service: not installed\n", &st) == REMOTE_PAGE_NOT_INSTALLED, "service missing\n");
    ok(RemoteChoosePage(TRUE, NULL) == REMOTE_PAGE_UNKNOWN, "tool present, no status\n");
    ok(PageOf("usage: nrdpctl\n", &st) == REMOTE_PAGE_UNKNOWN, "tool present, unreadable status\n");

    /* the three parts must all agree: anything else is "mixed" */
    ok(PageOf("service: running\nstart type: automatic\nfirewall rule (TCP 3389): disabled or absent\n", &st) == REMOTE_PAGE_MIXED,
       "running, automatic, rule off\n");
    ok(PageOf("service: stopped\nstart type: automatic\nfirewall rule (TCP 3389): enabled\n", &st) == REMOTE_PAGE_MIXED,
       "stopped, automatic, rule on\n");
    ok(PageOf("service: running\nstart type: demand\nfirewall rule (TCP 3389): enabled\n", &st) == REMOTE_PAGE_MIXED,
       "running, demand\n");
    ok(PageOf("service: stopped\nstart type: disabled\nfirewall rule (TCP 3389): enabled\n", &st) == REMOTE_PAGE_MIXED,
       "stopped, disabled, rule on\n");
    ok(PageOf("service: start pending\nstart type: automatic\nfirewall rule (TCP 3389): enabled\n", &st) == REMOTE_PAGE_MIXED,
       "start pending\n");
    ok(PageOf("service: running\nstart type: automatic\n", &st) == REMOTE_PAGE_MIXED, "no rule line is not enabled\n");
}

static void
TestPlan(void)
{
    REMOTE_STATUS on, off;

    PageOf(StatusOn, &on);
    PageOf(StatusOff, &off); /* shadow allowed in this one */

    /* nothing chosen, nothing asked */
    ok(RemoteApplyPlan(REMOTE_PAGE_ON, &on, 1, FALSE) == 0, "on, allow, shadow off\n");
    ok(RemoteApplyPlan(REMOTE_PAGE_OFF, &off, 0, TRUE) == 0, "off, deny, shadow on\n");
    ok(RemoteApplyPlan(REMOTE_PAGE_MIXED, &on, -1, FALSE) == 0, "mixed, no choice\n");

    ok(RemoteApplyPlan(REMOTE_PAGE_OFF, &off, 1, TRUE) == REMOTE_DO_ON, "off to on\n");
    ok(RemoteApplyPlan(REMOTE_PAGE_ON, &on, 0, FALSE) == REMOTE_DO_OFF, "on to off\n");
    ok(RemoteApplyPlan(REMOTE_PAGE_MIXED, &on, 1, FALSE) == REMOTE_DO_ON, "mixed to on\n");
    ok(RemoteApplyPlan(REMOTE_PAGE_MIXED, &on, 0, FALSE) == REMOTE_DO_OFF, "mixed to off\n");

    ok(RemoteApplyPlan(REMOTE_PAGE_ON, &on, 1, TRUE) == REMOTE_DO_SHADOW_ON, "shadow on only\n");
    ok(RemoteApplyPlan(REMOTE_PAGE_OFF, &off, 0, FALSE) == REMOTE_DO_SHADOW_OFF, "shadow off only\n");
    ok(RemoteApplyPlan(REMOTE_PAGE_ON, &on, 0, TRUE) == (REMOTE_DO_OFF | REMOTE_DO_SHADOW_ON), "off and shadow on\n");

    /* a page without a usable state asks the tool for nothing */
    ok(RemoteApplyPlan(REMOTE_PAGE_NOT_INSTALLED, &on, 1, TRUE) == 0, "not installed\n");
    ok(RemoteApplyPlan(REMOTE_PAGE_UNKNOWN, &on, 1, TRUE) == 0, "unknown\n");
}

START_TEST(RemoteLogic)
{
    TestParse();
    TestPage();
    TestPlan();
}
