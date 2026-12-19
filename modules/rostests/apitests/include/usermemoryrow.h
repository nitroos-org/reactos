/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Runs each row of a test in a child process of its own
 *
 * A test defines  static const USERMEMORY_ROW g_Rows[]  and ends with  USERMEMORY_MAIN(TestName).
 * The parent starts "<this program> TestName child <row>" for every row and reads the exit code of the child:
 * 0 is a pass, a line number is the check that failed, a fault of the child is its exception code.
 */

#ifndef _USERMEMORYROW_H_
#define _USERMEMORYROW_H_

#define UM_ROW_TIMEOUT 40000
#define UM_ROW_PASS    0
#define UM_CHECK(x)    do { if (!(x)) return __LINE__; } while (0)

typedef struct _USERMEMORY_ROW
{
    const char *Name;
    int (*Fn)(void);
} USERMEMORY_ROW;

static DWORD UmRunRow(const char *TestName, const char *Row)
{
    char Exe[MAX_PATH], Cmd[MAX_PATH + 120];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD Code = 0xFFFFFFFF;

    GetModuleFileNameA(NULL, Exe, ARRAYSIZE(Exe));
    snprintf(Cmd, sizeof(Cmd), "\"%s\" %s child %s", Exe, TestName, Row);
    if (!CreateProcessA(NULL, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        return 0xFFFFFFFE;
    if (WaitForSingleObject(pi.hProcess, UM_ROW_TIMEOUT) != WAIT_OBJECT_0)
    {
        TerminateProcess(pi.hProcess, 0xFFFFFFFD);
        WaitForSingleObject(pi.hProcess, 5000);
        Code = 0xFFFFFFFD;
    }
    else
    {
        GetExitCodeProcess(pi.hProcess, &Code);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return Code;
}

#define USERMEMORY_MAIN(TestName) \
START_TEST(TestName) \
{ \
    char **argv; \
    int argc, i; \
\
    argc = winetest_get_mainargs(&argv); \
    if (argc >= 4 && !strcmp(argv[2], "child")) \
    { \
        for (i = 0; i < (int)ARRAYSIZE(g_Rows); i++) \
        { \
            if (!strcmp(argv[3], g_Rows[i].Name)) \
                ExitProcess(g_Rows[i].Fn()); \
        } \
        ExitProcess(0xFFFFFFFC); \
    } \
\
    for (i = 0; i < (int)ARRAYSIZE(g_Rows); i++) \
    { \
        DWORD Code = UmRunRow(#TestName, g_Rows[i].Name); \
\
        ok(Code == 0, "row %s: exit code 0x%lx (a line number is the check that failed)\n", \
           g_Rows[i].Name, Code); \
    } \
}

#endif /* _USERMEMORYROW_H_ */
