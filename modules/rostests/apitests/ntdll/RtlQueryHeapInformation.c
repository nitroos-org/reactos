/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     HeapQueryInformation (RtlQueryHeapInformation) with HeapCompatibilityInformation: the errors for a buffer
 *              that is too small and for a class that is not known, and the calls that fault in the caller
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The cells are those measured on Windows 10 x64 (standard user), through HeapQueryInformation: a length of 0 or 1:
 * FALSE, error 122, ReturnLength 4; a length of 4 or 8: TRUE (the value there is 2, the heap having the low
 * fragmentation front end; ours is the front end type of the heap and is not compared); a NULL ReturnLength is fine;
 * the classes 5 and 99: error 87; a NULL buffer with a sufficient length, a NULL heap and a destroyed private heap
 * raise 0xC0000005 in the caller. The calls that fault run in a child process of this program that catches the
 * exception and ends with its code, so that the test does not end with them.
 */

#include "precomp.h"

#include <pseh/pseh2.h>

static BOOL
Query(HANDLE Heap, ULONG Class, PVOID Buffer, SIZE_T Length, PSIZE_T Size)
{
    return HeapQueryInformation(Heap, Class, Buffer, Length, Size);
}

/* The child: one call that is expected to fault; the exit code is the exception code, or 0 when the call came back */
static int
RunChild(int Cell)
{
    HANDLE Heap = HeapCreate(0, 0, 0);
    ULONG Info = 0;
    SIZE_T Size = 0;
    int Code = 0;

    if (Cell == 3)
        HeapDestroy(Heap);

    _SEH2_TRY
    {
        switch (Cell)
        {
            case 1: Query(Heap, HeapCompatibilityInformation, NULL, sizeof(Info), &Size); break;
            case 2: Query(NULL, HeapCompatibilityInformation, &Info, sizeof(Info), &Size); break;
            case 3: Query(Heap, HeapCompatibilityInformation, &Info, sizeof(Info), &Size); break;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Code = (int)_SEH2_GetExceptionCode();
    }
    _SEH2_END;
    return Code;
}

static void
CheckFaulting(int Cell, const char *Name)
{
    WCHAR Cmd[MAX_PATH + 64];
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    DWORD Exit = 0xdead;

    GetModuleFileNameW(NULL, Cmd, MAX_PATH);
    StringCbPrintfW(Cmd + wcslen(Cmd), sizeof(Cmd) - wcslen(Cmd) * sizeof(WCHAR), L" RtlQueryHeapInformation child %d", Cell);
    if (!CreateProcessW(NULL, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &Si, &Pi))
    {
        ok(0, "%s: CreateProcess failed: %lu\n", Name, GetLastError());
        return;
    }
    ok(WaitForSingleObject(Pi.hProcess, 60000) == WAIT_OBJECT_0, "%s: the child did not end\n", Name);
    GetExitCodeProcess(Pi.hProcess, &Exit);
    ok(Exit == (DWORD)STATUS_ACCESS_VIOLATION, "%s: the child ended with 0x%08lx, expected the access violation\n", Name, Exit);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
}

START_TEST(RtlQueryHeapInformation)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    HANDLE Heap;
    ULONG Info = 0xdeadbeef;
    SIZE_T Size;
    BOOL Ret;
    ULONG Class;
    static const ULONG BadClasses[] = { 5, 99 };
    unsigned i;

    if (argc > 3 && !strcmp(argv[2], "child"))
    {
        ExitProcess((UINT)RunChild(atoi(argv[3])));
        return;
    }

    Heap = HeapCreate(0, 0, 0);
    ok(Heap != NULL, "HeapCreate failed: %lu\n", GetLastError());
    if (!Heap)
        return;

    /* too small: error 122 and the needed length, the buffer untouched */
    for (i = 0; i < 2; i++)
    {
        Size = 0;
        Info = 0xdeadbeef;
        SetLastError(0xdeadbeef);
        Ret = Query(Heap, HeapCompatibilityInformation, &Info, i, &Size);
        ok(!Ret, "length %u: succeeded\n", i);
        ok(GetLastError() == ERROR_INSUFFICIENT_BUFFER, "length %u: error %lu\n", i, GetLastError());
        ok(Size == sizeof(ULONG), "length %u: size %Iu\n", i, Size);
        ok(Info == 0xdeadbeef, "length %u: the buffer changed\n", i);
    }

    /* no buffer, length 0 */
    Size = 0;
    SetLastError(0xdeadbeef);
    Ret = Query(Heap, HeapCompatibilityInformation, NULL, 0, &Size);
    ok(!Ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER && Size == sizeof(ULONG),
       "no buffer: %d, error %lu, size %Iu\n", Ret, GetLastError(), Size);

    /* sufficient: 4 and 8 bytes; the value is not compared (Windows 10: 2) */
    for (i = 4; i <= 8; i += 4)
    {
        Size = 0;
        Info = 0xdeadbeef;
        Ret = Query(Heap, HeapCompatibilityInformation, &Info, i, &Size);
        ok(Ret, "length %u: failed, error %lu\n", i, GetLastError());
        ok(Size == sizeof(ULONG), "length %u: size %Iu\n", i, Size);
        ok(Info != 0xdeadbeef, "length %u: the buffer was not written\n", i);
        trace("length %u: front end %lu\n", i, Info);
    }

    /* a NULL ReturnLength */
    Info = 0xdeadbeef;
    Ret = Query(Heap, HeapCompatibilityInformation, &Info, sizeof(Info), NULL);
    ok(Ret, "NULL ReturnLength: failed, error %lu\n", GetLastError());
    ok(Info != 0xdeadbeef, "NULL ReturnLength: the buffer was not written\n");

    /* classes that are not known: error 87, nothing written */
    for (i = 0; i < ARRAYSIZE(BadClasses); i++)
    {
        Class = BadClasses[i];
        Size = 0;
        Info = 0xdeadbeef;
        SetLastError(0xdeadbeef);
        Ret = Query(Heap, Class, &Info, sizeof(Info), &Size);
        ok(!Ret, "class %lu: succeeded\n", Class);
        ok(GetLastError() == ERROR_INVALID_PARAMETER, "class %lu: error %lu\n", Class, GetLastError());
        ok(Size == 0 && Info == 0xdeadbeef, "class %lu: the outputs changed\n", Class);
    }

    HeapDestroy(Heap);

    /* the calls that fault in the caller */
    CheckFaulting(1, "NULL buffer with a sufficient length");
    CheckFaulting(2, "NULL heap");
    CheckFaulting(3, "destroyed heap");
}
