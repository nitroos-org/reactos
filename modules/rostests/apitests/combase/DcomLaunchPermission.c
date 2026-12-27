/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The DCOM launcher starts the AppID LocalService of a class for a caller that may launch it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The caller is the administrator that runs the tests. It may launch under the machine's default (the AppID has
 * no LaunchPermission) and under a LaunchPermission that grants administrators the launch rights. So may an
 * interactive user that is not an administrator under the machine's default (the test impersonates its own token
 * with administrators deny-only). A service that runs already is reported as started.
 */

#include "dcomlaunchtest.h"

static BOOL IsInteractive(void)
{
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    PSID Interactive;
    BOOL Member = FALSE;

    if (!AllocateAndInitializeSid(&Nt, 1, SECURITY_INTERACTIVE_RID, 0, 0, 0, 0, 0, 0, 0, &Interactive))
        return FALSE;
    if (!CheckTokenMembership(NULL, Interactive, &Member))
        Member = FALSE;
    FreeSid(Interactive);
    return Member;
}

START_TEST(DcomLaunchPermission)
{
    LAUNCH_CASE Case;
    HANDLE Token;
    HRESULT hr;

    if (LaunchServiceProcess())
        return;

    /* No LaunchPermission: the machine's default lets administrators launch */
    if (LaunchSetup(&Case, "DcomLaunchPermission", NULL))
    {
        hr = LaunchStart(&Case.Clsid);
        if (hr == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) || hr == HRESULT_FROM_WIN32(RPC_S_INVALID_BINDING))
        {
            skip("the launcher is not reachable: 0x%08lx\n", hr);
            LaunchCleanup(&Case);
            return;
        }
        ok(hr == S_OK, "start under the machine default: 0x%08lx\n", hr);
        ok(LaunchState(&Case) == SERVICE_RUNNING, "the service does not run under the machine default\n");
    }
    LaunchCleanup(&Case);

    /* LaunchPermission granting administrators the local launch rights */
    if (LaunchSetup(&Case, "DcomLaunchPermission", L"O:BAG:BAD:(A;;0xb;;;BA)"))
    {
        hr = LaunchStart(&Case.Clsid);
        ok(hr == S_OK, "start under a launch permission for administrators: 0x%08lx\n", hr);
        ok(LaunchState(&Case) == SERVICE_RUNNING, "the service does not run under a launch permission for administrators\n");
    }
    LaunchCleanup(&Case);

    /* An interactive user that is not an administrator, under the machine's default */
    Token = LaunchNonAdminToken(FALSE);
    if (!Token)
    {
        skip("no restricted token: %lu\n", GetLastError());
    }
    else if (!IsInteractive())
    {
        skip("the test does not run as an interactive user\n");
    }
    else if (LaunchSetup(&Case, "DcomLaunchPermission", NULL))
    {
        hr = LaunchStartAs(Token, &Case.Clsid);
        ok(hr == S_OK, "start for an interactive user under the machine default: 0x%08lx\n", hr);
        ok(LaunchState(&Case) == SERVICE_RUNNING, "the service does not run for an interactive user\n");
    }
    LaunchCleanup(&Case);
    if (Token)
        CloseHandle(Token);

    /* A service that runs already: the launcher reports it started */
    if (LaunchSetup(&Case, "DcomLaunchPermission", L"O:BAG:BAD:(A;;0xb;;;BA)"))
    {
        ok(StartServiceW(Case.Service, 0, NULL), "StartService failed: %lu\n", GetLastError());
        ok(LaunchState(&Case) == SERVICE_RUNNING, "the service does not run after StartService\n");
        hr = LaunchStart(&Case.Clsid);
        ok(hr == S_OK, "start of a running service: 0x%08lx\n", hr);
        ok(LaunchState(&Case) == SERVICE_RUNNING, "the running service stopped\n");
    }
    LaunchCleanup(&Case);
}
