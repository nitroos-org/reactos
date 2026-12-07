/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CreateEnvironmentBlock without a token and without inheritance: a block of the system variables
 *              that names SYSTEM as the user, as Windows Server 2022 does
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <userenv.h>

/* The value of a variable in an environment block, NULL if there is none */
static PCWSTR FindVariable(PCWSTR Env, PCWSTR Name)
{
    SIZE_T Length = wcslen(Name);

    for (; *Env; Env += wcslen(Env) + 1)
    {
        if (!_wcsnicmp(Env, Name, Length) && Env[Length] == L'=')
            return Env + Length + 1;
    }
    return NULL;
}

START_TEST(CreateEnvironmentBlockNull)
{
    LPVOID Env = NULL;
    PCWSTR Value;
    BOOL Ok;

    SetEnvironmentVariableW(L"NITRO_ENV_TEST_INHERIT", L"1");

    Ok = CreateEnvironmentBlock(&Env, NULL, FALSE);
    ok(Ok, "CreateEnvironmentBlock failed: %lu\n", GetLastError());
    if (Ok && Env)
    {
        Value = FindVariable(Env, L"USERNAME");
        ok(Value && !wcscmp(Value, L"SYSTEM"), "USERNAME is %ls\n", Value ? Value : L"(none)");
        ok(FindVariable(Env, L"SystemRoot") != NULL, "no SystemRoot\n");
        ok(FindVariable(Env, L"COMPUTERNAME") != NULL, "no COMPUTERNAME\n");
        ok(FindVariable(Env, L"NITRO_ENV_TEST_INHERIT") == NULL, "the block inherited a variable of the process\n");
        DestroyEnvironmentBlock(Env);
    }

    /* Inheriting keeps the variables of the process, and does not name a user */
    Env = NULL;
    Ok = CreateEnvironmentBlock(&Env, NULL, TRUE);
    ok(Ok, "CreateEnvironmentBlock(inherit) failed: %lu\n", GetLastError());
    if (Ok && Env)
    {
        ok(FindVariable(Env, L"NITRO_ENV_TEST_INHERIT") != NULL, "the inheriting block lost a variable of the process\n");
        DestroyEnvironmentBlock(Env);
    }

    SetEnvironmentVariableW(L"NITRO_ENV_TEST_INHERIT", NULL);
}
