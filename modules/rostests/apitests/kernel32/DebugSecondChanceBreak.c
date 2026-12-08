/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     A breakpoint as a debugger sees it at the first and the second chance
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <intrin.h>

/*
 * A debugger creates a target that takes a breakpoint with no handler: an inline int3, or
 * RaiseException(EXCEPTION_BREAKPOINT). It continues the initial breakpoint(s) of the loader, passes the first
 * chance on, and reads the exception address and the thread's program counter at both chances. Windows, the
 * reference measured with the same sequence:
 *
 *   int3, any target:        first chance address = the int3, pc = the int3 + 1; second chance the same address,
 *                            pc = the int3.
 *   raise, 64-bit target:    first chance address = pc = the address of the raise; second chance the same
 *                            address, pc = the address - 1.
 *   raise, 32-bit target     first chance address = pc; second chance the same address, pc = the address (a
 *   under WoW64:             64-bit debugger of it and a 32-bit one see the same).
 *
 * Before the fix the kernel set the address of an int3 again from the context when user mode raised the exception
 * for the second chance (one byte before the int3), and the context a 32-bit target raised for the second chance
 * had been moved back for a raised breakpoint.
 */

#define EVENT_TIMEOUT   20000
#define CHILD_EXIT_CODE 0x7a

typedef BOOL (WINAPI *PWOW64GETTHREADCONTEXT)(HANDLE, PWOW64_CONTEXT);
typedef BOOL (WINAPI *PWOW64SETTHREADCONTEXT)(HANDLE, const WOW64_CONTEXT *);

/* What a 64-bit debugger gets for an int3 and for a single step in 32-bit code (the reference measured) */
#define STATUS_WX86_SINGLE_STEP_CODE 0x4000001e
#define STATUS_WX86_BREAKPOINT_CODE  0x4000001f

/* The debug strings that the debugger received from the target (the loader prints none on Windows) */
static DWORD DebugStrings;

typedef struct
{
    BOOL Seen;
    DWORD Code;
    ULONG_PTR Address;
    ULONG_PTR Pc;
    BYTE Byte;
} CHANCE;

/* The program counter of the target's thread, as the debugger reads it (the 32-bit one for a WoW64 target) */
static BOOL ReadPc(DWORD ThreadId, BOOL Wow64Target, ULONG_PTR *Pc)
{
    HANDLE Thread = OpenThread(THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, ThreadId);
    BOOL Ret = FALSE;

    if (!Thread)
        return FALSE;
#ifdef _M_AMD64
    if (Wow64Target)
    {
        PWOW64GETTHREADCONTEXT pWow64GetThreadContext =
            (PWOW64GETTHREADCONTEXT)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Wow64GetThreadContext");
        WOW64_CONTEXT Context;

        memset(&Context, 0, sizeof(Context));
        Context.ContextFlags = WOW64_CONTEXT_CONTROL;
        if (pWow64GetThreadContext && pWow64GetThreadContext(Thread, &Context))
        {
            *Pc = Context.Eip;
            Ret = TRUE;
        }
    }
    else
#endif
    {
        CONTEXT Context;

        memset(&Context, 0, sizeof(Context));
        Context.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(Thread, &Context))
        {
#ifdef _M_AMD64
            *Pc = Context.Rip;
#else
            *Pc = Context.Eip;
#endif
            Ret = TRUE;
        }
    }
    CloseHandle(Thread);
    return Ret;
}

#ifdef _M_AMD64
/* Sets the trap flag in the 32-bit context of the target's thread: its next instruction ends in a single step */
static BOOL StepWow64Thread(DWORD ThreadId)
{
    HMODULE Kernel32 = GetModuleHandleW(L"kernel32.dll");
    PWOW64GETTHREADCONTEXT pWow64GetThreadContext = (PWOW64GETTHREADCONTEXT)GetProcAddress(Kernel32, "Wow64GetThreadContext");
    PWOW64SETTHREADCONTEXT pWow64SetThreadContext = (PWOW64SETTHREADCONTEXT)GetProcAddress(Kernel32, "Wow64SetThreadContext");
    HANDLE Thread;
    WOW64_CONTEXT Context;
    BOOL Ret = FALSE;

    if (!pWow64GetThreadContext || !pWow64SetThreadContext)
        return FALSE;
    Thread = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, ThreadId);
    if (!Thread)
        return FALSE;
    memset(&Context, 0, sizeof(Context));
    Context.ContextFlags = WOW64_CONTEXT_CONTROL;
    if (pWow64GetThreadContext(Thread, &Context))
    {
        Context.EFlags |= 0x100;
        Ret = pWow64SetThreadContext(Thread, &Context);
    }
    CloseHandle(Thread);
    return Ret;
}
#endif

static void TakeChance(const DEBUG_EVENT *Event, HANDLE Process, BOOL Wow64Target, CHANCE *Chance)
{
    const EXCEPTION_RECORD *Record = &Event->u.Exception.ExceptionRecord;

    Chance->Seen = TRUE;
    Chance->Code = Record->ExceptionCode;
    Chance->Address = (ULONG_PTR)Record->ExceptionAddress;
    Chance->Byte = 0;
    ReadProcessMemory(Process, Record->ExceptionAddress, &Chance->Byte, 1, NULL);
    if (!ReadPc(Event->dwThreadId, Wow64Target, &Chance->Pc))
        Chance->Pc = 0;
}

/*
 * Target: the image; Int3: an inline int3, else the raise; Wow64Target: a 32-bit target of a 64-bit debugger;
 * Initial: the loader breakpoints to continue before the target's own; Check32: the case of a 32-bit target
 * under WoW64 (either debugger).
 */
static void TestBreak(const WCHAR *Target, BOOL Int3, BOOL Wow64Target, BOOL Check32, const char *What)
{
    WCHAR CommandLine[MAX_PATH + 64];
    PROCESS_INFORMATION ProcessInfo;
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    DEBUG_EVENT Event;
    CHANCE First = {0}, Second = {0};
    DWORD Initial = Wow64Target ? 2 : 1, Skipped = 0, ExitCode = 0, Events = 0;
    BOOL Ended = FALSE, ExpectStep = FALSE, Stepped = FALSE;

    DebugStrings = 0;
    StringCbPrintfW(CommandLine, sizeof(CommandLine), L"\"%ls\" DebugSecondChanceBreak child-%ls", Target,
                    Int3 ? L"int3" : L"raise");
    if (!CreateProcessW(Target, CommandLine, NULL, NULL, FALSE, DEBUG_ONLY_THIS_PROCESS, NULL, NULL,
                        &StartupInfo, &ProcessInfo))
    {
        ok(0, "%s: CreateProcess failed: %lu\n", What, GetLastError());
        return;
    }

    /* Debug strings of the target's startup come as events too: a generous bound for a target that never ends */
    while (Events++ < 20000 && WaitForDebugEvent(&Event, EVENT_TIMEOUT))
    {
        DWORD Continue = DBG_CONTINUE;

        switch (Event.dwDebugEventCode)
        {
        case CREATE_PROCESS_DEBUG_EVENT:
            if (Event.u.CreateProcessInfo.hFile) CloseHandle(Event.u.CreateProcessInfo.hFile);
            break;
        case LOAD_DLL_DEBUG_EVENT:
            if (Event.u.LoadDll.hFile) CloseHandle(Event.u.LoadDll.hFile);
            break;
        case EXCEPTION_DEBUG_EVENT:
        {
            DWORD Code = Event.u.Exception.ExceptionRecord.ExceptionCode;

            if (ExpectStep)
            {
                /* The step that the trap flag set after the loader's breakpoint of a 32-bit target */
                ExpectStep = FALSE;
                ok(Code == STATUS_WX86_SINGLE_STEP_CODE, "%s: step reported as %lx\n", What, Code);
                ok(Event.u.Exception.dwFirstChance, "%s: step not first chance\n", What);
            }
            else if (Code != EXCEPTION_BREAKPOINT && Code != STATUS_WX86_BREAKPOINT_CODE)
            {
                ok(0, "%s: exception %lx at %p\n", What, Code, Event.u.Exception.ExceptionRecord.ExceptionAddress);
                Continue = DBG_EXCEPTION_NOT_HANDLED;
            }
            else if (Event.u.Exception.dwFirstChance && Skipped < Initial)
            {
                /* The loader's own breakpoint(s): of a 32-bit target the native loader's (a 64-bit address, the
                   usual code), then the 32-bit loader's, which is code in 32-bit mode */
#ifdef _M_AMD64
                if (Wow64Target && Skipped == 1)
                {
                    ok(Code == STATUS_WX86_BREAKPOINT_CODE, "%s: the 32-bit loader's breakpoint reported as %lx\n",
                       What, Code);
                    if (StepWow64Thread(Event.dwThreadId))
                        ExpectStep = Stepped = TRUE;
                }
#endif
                Skipped++;
            }
            else if (Event.u.Exception.dwFirstChance)
            {
                ok(!First.Seen, "%s: a second first-chance breakpoint\n", What);
                TakeChance(&Event, ProcessInfo.hProcess, Wow64Target, &First);
                Continue = DBG_EXCEPTION_NOT_HANDLED;
            }
            else
            {
                ok(!Second.Seen, "%s: a second second-chance breakpoint\n", What);
                TakeChance(&Event, ProcessInfo.hProcess, Wow64Target, &Second);
                TerminateProcess(ProcessInfo.hProcess, CHILD_EXIT_CODE);
            }
            break;
        }
        case OUTPUT_DEBUG_STRING_EVENT:
            DebugStrings++;
            break;
        case EXIT_PROCESS_DEBUG_EVENT:
            ExitCode = Event.u.ExitProcess.dwExitCode;
            Ended = TRUE;
            break;
        default:
            break;
        }
        ContinueDebugEvent(Event.dwProcessId, Event.dwThreadId, Continue);
        if (Ended) break;
    }

    ok(Ended, "%s: no exit-process event (%lu events, last %lu, error %lu)\n", What, Events,
       Event.dwDebugEventCode, GetLastError());
    if (!Ended)
        TerminateProcess(ProcessInfo.hProcess, 1);
    ok(First.Seen, "%s: no first-chance breakpoint\n", What);
    ok(Second.Seen, "%s: no second-chance breakpoint\n", What);
    if (Wow64Target)
    {
        ok(Stepped, "%s: could not set the trap flag\n", What);
        /* The int3 of 32-bit code, as the loader's one. The code of a raised breakpoint and of the second chance
           was not measured: either is accepted */
        if (Int3 && First.Seen)
            ok(First.Code == STATUS_WX86_BREAKPOINT_CODE, "%s: int3 reported as %lx\n", What, First.Code);
    }
    ok(!Ended || ExitCode == CHILD_EXIT_CODE, "%s: exit code %lx\n", What, ExitCode);
    /* The 32-bit target's loader and the WoW64 layer print nothing to a debugger on Windows */
    if (Wow64Target)
        ok(DebugStrings == 0, "%s: %lu debug strings of the target\n", What, DebugStrings);

    if (First.Seen && Second.Seen)
    {
        trace("%s: first %p pc %p, second %p pc %p\n", What, (PVOID)First.Address, (PVOID)First.Pc,
              (PVOID)Second.Address, (PVOID)Second.Pc);
        ok(First.Pc != 0 && Second.Pc != 0, "%s: no thread context\n", What);
        ok(Second.Address == First.Address, "%s: the address changed from %p to %p\n", What,
           (PVOID)First.Address, (PVOID)Second.Address);
        if (Int3)
        {
            ok(First.Byte == 0xcc, "%s: byte %02x at the first-chance address %p\n", What, First.Byte,
               (PVOID)First.Address);
            ok(First.Pc == First.Address + 1, "%s: first-chance pc %p, address %p\n", What, (PVOID)First.Pc,
               (PVOID)First.Address);
            ok(Second.Pc == First.Address, "%s: second-chance pc %p, address %p\n", What, (PVOID)Second.Pc,
               (PVOID)First.Address);
        }
        else
        {
            ok(First.Pc == First.Address, "%s: first-chance pc %p, address %p\n", What, (PVOID)First.Pc,
               (PVOID)First.Address);
            if (Check32)
                ok(Second.Pc == First.Address, "%s: second-chance pc %p, address %p\n", What, (PVOID)Second.Pc,
                   (PVOID)First.Address);
#ifdef _M_AMD64
            else
                ok(Second.Pc == First.Address - 1, "%s: second-chance pc %p, address %p\n", What,
                   (PVOID)Second.Pc, (PVOID)First.Address);
#endif
        }
    }
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
}

START_TEST(DebugSecondChanceBreak)
{
    WCHAR FileName[MAX_PATH];
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);

    if (Argc >= 3 && !strcmp(Argv[2], "child-int3"))
    {
        __debugbreak();
        ExitProcess(0x7d);
    }
    if (Argc >= 3 && !strcmp(Argv[2], "child-raise"))
    {
        RaiseException(EXCEPTION_BREAKPOINT, 0, 0, NULL);
        ExitProcess(0x7d);
    }

    GetModuleFileNameW(NULL, FileName, _countof(FileName));
#ifdef _M_AMD64
    {
        WCHAR Fixture[MAX_PATH];

        TestBreak(FileName, TRUE, FALSE, FALSE, "64-bit int3");
        TestBreak(FileName, FALSE, FALSE, FALSE, "64-bit raise");

        /* A 32-bit target of this 64-bit debugger */
        /* The path of the i386 fixture may be given as the argument; else it is the one the i386 build installs */
        if (Argc >= 3)
        {
            MultiByteToWideChar(CP_ACP, 0, Argv[2], -1, Fixture, _countof(Fixture));
        }
        else
        {
            GetWindowsDirectoryW(Fixture, _countof(Fixture));
            wcscat(Fixture, L"\\SysWOW64\\wow64_dbgbp.exe");
        }
        if (GetFileAttributesW(Fixture) == INVALID_FILE_ATTRIBUTES)
        {
            skip("Install the i386 wow64_dbgbp.exe fixture to run the 32-bit target rows\n");
            return;
        }
        TestBreak(Fixture, TRUE, TRUE, TRUE, "32-bit int3, 64-bit debugger");
        TestBreak(Fixture, FALSE, TRUE, TRUE, "32-bit raise, 64-bit debugger");
    }
#else
    BOOL Wow64 = FALSE;

    IsWow64Process(GetCurrentProcess(), &Wow64);
    TestBreak(FileName, TRUE, FALSE, Wow64, Wow64 ? "32-bit int3 under WoW64" : "i386 int3");
    TestBreak(FileName, FALSE, FALSE, Wow64, Wow64 ? "32-bit raise under WoW64" : "i386 raise");
#endif
}
