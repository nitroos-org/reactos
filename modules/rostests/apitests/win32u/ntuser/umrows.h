/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Rows of the system calls that take memory of the caller: each row runs in a process of its own
 */

#ifndef _UMROWS_H_
#define _UMROWS_H_

#include "../win32nt.h"

#define UM_ROW_TIMEOUT 50000

typedef struct _UM_ROW
{
    const char *name;
    void (*func)(void);
} UM_ROW;

/* An address of the kernel, one that is not readable or writable from a process */
static inline PVOID
um_kernel_address(void)
{
#ifdef _WIN64
    return (PVOID)(ULONG_PTR)0xFFFF800000001000ULL;
#else
    return (PVOID)(ULONG_PTR)0x80001000;
#endif
}

/* An address in the range of the process that is reserved and not accessible */
static inline PVOID
um_noaccess_page(void)
{
    return VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_NOACCESS);
}

/* With one argument that names a row: run it. Otherwise run every row in a process of its own (a row that does not
   end in UM_ROW_TIMEOUT ms is stopped and fails), and expect the exit code 0. */
static inline void
um_run_rows(const char *TestName, const UM_ROW *rows, UINT count)
{
    char **argv, cmd[MAX_PATH * 2];
    int argc = winetest_get_mainargs(&argv);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD wait, code;
    UINT i;

    if (argc >= 3)
    {
        for (i = 0; i < count; i++)
            if (!strcmp(argv[2], rows[i].name))
                rows[i].func();
        return;
    }

    for (i = 0; i < count; i++)
    {
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        /* The child reports its own checks on our output */
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        sprintf(cmd, "\"%s\" %s %s", argv[0], TestName, rows[i].name);
        if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi))
        {
            ok(0, "%s: CreateProcess failed, %lu\n", rows[i].name, GetLastError());
            continue;
        }
        wait = WaitForSingleObject(pi.hProcess, UM_ROW_TIMEOUT);
        if (wait == WAIT_TIMEOUT)
        {
            TerminateProcess(pi.hProcess, 0xdead);
            WaitForSingleObject(pi.hProcess, 10000);
        }
        code = 0xdead;
        GetExitCodeProcess(pi.hProcess, &code);
        ok(wait == WAIT_OBJECT_0, "%s: did not end in %d ms\n", rows[i].name, UM_ROW_TIMEOUT);
        ok(code == 0, "%s: exit code %#lx\n", rows[i].name, code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

#endif /* _UMROWS_H_ */
