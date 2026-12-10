/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Context requests of a 32-bit thread whose process lies about its WoW64 state
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The kernel reads the state of a WoW64 thread from the thread's own memory: the CPU area that TLS slot 1 of its 64-bit
 * TEB points to (InTransition, FpSaved, LayerCode, the registers), and NtContinue changes InTransition there. All of it
 * is the process's, which any of its threads can change at any time. A thread of this test makes the process lie
 * while it runs in 64-bit code it entered with a far transfer, and another thread asks for its context:
 * - the slot points into kernel space, at a non-canonical or unmapped address, or at an area that runs into a no-access
 *   page: the request fails (nothing is read or written there, and the system keeps running);
 * - the area says WOW64_TRANSITION_SAVED with the x87/SSE registers (FpSaved): a read gives the area's registers, a
 *   write lands in the area (only there); WOW64_TRANSITION_SAVED_READONLY (3): a read gives the area's registers, a
 *   write is refused and changes nothing; without FpSaved the read is refused;
 * - the area says a transition (1) and the code counts as the layer's (LayerCode NULL): a request to the thread while
 *   it runs is refused after a bounded wait (about 100 ms), at once while it is suspended;
 * - the thread calls NtContinue (a 64-bit system call) with the slot pointing anywhere: only a
 *   WOW64_TRANSITION_SAVED (2) or _SAVED_READONLY (3) in its own writable memory becomes 1 (another value stays);
 *   a read-only view, kernel space (where a 2 is
 *   looked for in the kernel's alias of the shared user data), non-canonical and unmapped addresses are not written,
 *   and the thread goes on.
 * The layout used (TEB64 below the 32-bit TEB, the CPU area's fields) is the layer's own (sdk/include/reactos/wow64.h):
 * ReactOS only. The number of NtContinue comes from the 64-bit build of this test ("Wow64ContextLies nr").
 */

#include "precomp.h"

#if defined(_M_IX86) && defined(__GNUC__)

#define OFF_TRANSITION  52
#define OFF_FPSAVED     57
#define OFF_LAYER       624
#define AREA_SIZE       640

#define SLOT(Teb64)     ((volatile ULONG64 *)(ULONG_PTR)((Teb64) + 0x1480 + 1 * sizeof(ULONG64)))
#define AREA32(a, o)    (*(volatile ULONG *)(ULONG_PTR)((a) + (o)))
#define AREA8(a, o)     (*(volatile UCHAR *)(ULONG_PTR)((a) + (o)))
#define AREA64(a, o)    (*(volatile ULONG64 *)(ULONG_PTR)((a) + (o)))

/* A far call into 64-bit code at Code + sizeof(FarCall); the body returns with a 32-bit far return */
static const BYTE FarCall[] =
{
    0x58,                         /* pop eax */
    0x0e,                         /* push cs */
    0x50,                         /* push eax */
    0x6a, 0x33,                   /* push 0x33 */
    0xe8, 0, 0, 0, 0,             /* call 1f */
    0x83, 0x04, 0x24, 0x05,       /* 1: add dword ptr [esp], 5 */
    0xcb,                         /* retf */
};
/* mov rax, Stop; 1: pause; cmp dword ptr [rax], 0; je 1b; retf */
static BYTE SpinBody[] =
{
    0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0,
    0xf3, 0x90,
    0x83, 0x38, 0x00,
    0x74, 0xf9,
    0xcb,
};
/* mov rcx, Context; mov eax, [rsp]; mov [rcx + Rip], rax; lea rax, [rsp + 8]; mov [rcx + Rsp], rax; mov r10, rcx;
 * mov eax, Number; xor edx, edx; syscall; ud2 -- NtContinue to the caller of the far call, as its far return would */
static BYTE ContinueBody[] =
{
    0x48, 0xb9, 0, 0, 0, 0, 0, 0, 0, 0,
    0x8b, 0x04, 0x24,
    0x48, 0x89, 0x81, 0xf8, 0x00, 0x00, 0x00,
    0x48, 0x8d, 0x44, 0x24, 0x08,
    0x48, 0x89, 0x81, 0x98, 0x00, 0x00, 0x00,
    0x49, 0x89, 0xca,
    0xb8, 0, 0, 0, 0,
    0x31, 0xd2,
    0x0f, 0x05,
    0x0f, 0x0b,
};

enum { CMD_NONE, CMD_SPIN, CMD_CONTINUE, CMD_QUIT };
#define SPIN_TRANSITION 0x1
#define SPIN_FPSAVED    0x2
#define SPIN_LAYER_NULL 0x4
#define SPIN_SLOT       0x8
#define SPIN_MARK       0x10

static struct
{
    volatile LONG Cmd, Ack, Spinning;
    volatile LONG Stop;
    ULONG Options, Transition;
    UCHAR FpSaved;
    ULONG64 Slot;
    ULONG AreaEaxAfter;
    BOOL Continued;
} Victim;

static BYTE *SpinCode, *ContinueCode;
static UCHAR *Context64;
static ULONG64 Teb64Of(void) { return (ULONG64)(ULONG_PTR)NtCurrentTeb() - 0x2000; }

static void RunSpin(void)
{
    ULONG64 Teb = Teb64Of(), Area = *SLOT(Teb), Layer = AREA64(Area, OFF_LAYER);
    ULONG Transition = AREA32(Area, OFF_TRANSITION), Regs[6], i;
    UCHAR FpSaved = AREA8(Area, OFF_FPSAVED);

    for (i = 0; i < 6; ++i) Regs[i] = AREA32(Area, 20 + 4 * i);
    Victim.Stop = 0;
    if (Victim.Options & SPIN_MARK) for (i = 0; i < 6; ++i) AREA32(Area, 20 + 4 * i) = 0x11110000 + i;
    if (Victim.Options & SPIN_LAYER_NULL) AREA64(Area, OFF_LAYER) = 0;
    if (Victim.Options & SPIN_FPSAVED) AREA8(Area, OFF_FPSAVED) = Victim.FpSaved;
    if (Victim.Options & SPIN_TRANSITION) AREA32(Area, OFF_TRANSITION) = Victim.Transition;
    if (Victim.Options & SPIN_SLOT) *SLOT(Teb) = Victim.Slot;
    Victim.Spinning = 1;
    ((void (*)(void))SpinCode)();
    Victim.Spinning = 0;
    *SLOT(Teb) = Area;
    Victim.AreaEaxAfter = AREA32(Area, 20);
    AREA32(Area, OFF_TRANSITION) = Transition;
    AREA8(Area, OFF_FPSAVED) = FpSaved;
    AREA64(Area, OFF_LAYER) = Layer;
    for (i = 0; i < 6; ++i) AREA32(Area, 20 + 4 * i) = Regs[i];
}

static void RunContinue(void)
{
    ULONG64 Teb = Teb64Of(), Area = *SLOT(Teb);

    memset(Context64, 0, 0x4d0);
    *(ULONG *)(Context64 + 0x30) = 0x100001;    /* CONTEXT_AMD64 | CONTEXT_CONTROL */
    *(USHORT *)(Context64 + 0x38) = 0x23;
    *(USHORT *)(Context64 + 0x42) = 0x2b;
    *(ULONG *)(Context64 + 0x44) = 0x202;
    Victim.Continued = FALSE;
    *SLOT(Teb) = Victim.Slot;
    ((void (*)(void))ContinueCode)();
    *SLOT(Teb) = Area;
    Victim.Continued = TRUE;
}

static DWORD WINAPI VictimThread(PVOID Parameter)
{
    for (;;)
    {
        LONG Cmd = Victim.Cmd;
        if (Cmd == CMD_NONE || Victim.Ack == Cmd) { Sleep(1); continue; }
        if (Cmd == CMD_QUIT) break;
        if (Cmd == CMD_SPIN) RunSpin();
        else if (Cmd == CMD_CONTINUE) RunContinue();
        Victim.Ack = Cmd;
    }
    return 0;
}

static BOOL Command(LONG Cmd, BOOL WaitSpin)
{
    ULONG i;
    Victim.Ack = CMD_NONE;
    MemoryBarrier();
    Victim.Cmd = Cmd;
    for (i = 0; i < 5000; ++i)
    {
        if (WaitSpin ? Victim.Spinning : Victim.Ack == Cmd) return TRUE;
        Sleep(1);
    }
    return FALSE;
}

static void EndSpin(void)
{
    ULONG i;
    Victim.Stop = 1;
    for (i = 0; i < 5000 && Victim.Ack != CMD_SPIN; ++i) Sleep(1);
}

static BOOL Request(HANDLE Thread, BOOL Set, CONTEXT *Context, DWORD *Error, DWORD *Ms)
{
    DWORD Start = GetTickCount();
    BOOL Ret;

    SetLastError(0xdeadbeef);
    Ret = Set ? SetThreadContext(Thread, Context) : GetThreadContext(Thread, Context);
    *Error = Ret ? 0 : GetLastError();
    *Ms = GetTickCount() - Start;
    return Ret;
}

static ULONG NtContinueNumber(void)
{
    char Path[MAX_PATH], CommandLine[MAX_PATH + 64];
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    DWORD ExitCode = 0;

    if (!GetEnvironmentVariableA("SYSCTX_HELPER64", Path, sizeof(Path)))
    {
        GetWindowsDirectoryA(Path, sizeof(Path));
        strcat(Path, "\\bin\\kernel32_apitest.exe");
    }
    _snprintf(CommandLine, sizeof(CommandLine), "\"%s\" Wow64ContextLies nr", Path);
    CommandLine[sizeof(CommandLine) - 1] = 0;
    if (!CreateProcessA(Path, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process)) return 0;
    WaitForSingleObject(Process.hProcess, 30000);
    GetExitCodeProcess(Process.hProcess, &ExitCode);
    CloseHandle(Process.hProcess);
    CloseHandle(Process.hThread);
    /* The helper answers 0x10000 + the number (any other exit code: no helper, or a build without this test) */
    return ((ExitCode >> 16) == 1) ? (ExitCode & 0xffff) : 0;
}

static void TestSlot(HANDLE Thread, PCSTR Name, ULONG64 Slot)
{
    CONTEXT Context;
    DWORD Error, Ms;
    BOOL Ret;

    Victim.Options = SPIN_SLOT;
    Victim.Slot = Slot;
    if (!Command(CMD_SPIN, TRUE))
    {
        ok(0, "%s: the thread did not reach 64-bit code\n", Name);
        return;
    }
    memset(&Context, 0, sizeof(Context));
    Context.ContextFlags = CONTEXT_FULL | CONTEXT_EXTENDED_REGISTERS;
    Ret = Request(Thread, FALSE, &Context, &Error, &Ms);
    ok(!Ret, "%s: the read succeeded (eax %08lx)\n", Name, Context.Eax);
    memset(&Context, 0, sizeof(Context));
    Context.ContextFlags = CONTEXT_INTEGER;
    Context.Eax = 0x5a5a5a5a;
    Ret = Request(Thread, TRUE, &Context, &Error, &Ms);
    ok(!Ret, "%s: the write succeeded\n", Name);
    EndSpin();
}

static void TestContinue(PCSTR Name, ULONG64 Slot, ULONG64 Watch, ULONG Expect)
{
    BOOL Done;

    Victim.Slot = Slot;
    Done = Command(CMD_CONTINUE, FALSE) && Victim.Continued;
    ok(Done, "%s: the thread did not go on after NtContinue\n", Name);
    if (Watch)
        ok(*(volatile ULONG *)(ULONG_PTR)Watch == Expect, "%s: %lu at the watched address, expected %lu\n", Name,
           *(volatile ULONG *)(ULONG_PTR)Watch, Expect);
}

START_TEST(Wow64ContextLies)
{
    BOOL Wow64 = FALSE;
    HANDLE Thread, Suspender;
    ULONG64 Area, Unmapped;
    UCHAR *Page, *Straddle, *Writable, *View = NULL;
    CONTEXT Context;
    DWORD Error, Ms, Max, Bad;
    ULONG Offset, Number, i;
    BOOL Ret;

    if (!IsWow64Process(GetCurrentProcess(), &Wow64) || !Wow64)
    {
        skip("not running under WoW64\n");
        return;
    }
    if (!is_reactos())
    {
        skip("the layout of the layer's CPU area is ReactOS's\n");
        return;
    }
    Area = *SLOT(Teb64Of());
    if (*(volatile ULONG *)(ULONG_PTR)(Teb64Of() + 0x30) != (ULONG)Teb64Of() || !Area || (Area >> 32))
    {
        skip("the 64-bit TEB or the CPU area is not where the test expects it\n");
        return;
    }
    SpinCode = VirtualAlloc(NULL, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    ContinueCode = VirtualAlloc(NULL, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    Context64 = VirtualAlloc(NULL, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    Writable = VirtualAlloc(NULL, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    Page = VirtualAlloc(NULL, 0x10000, MEM_RESERVE, PAGE_NOACCESS);
    Straddle = VirtualAlloc(NULL, 0x2000, MEM_RESERVE, PAGE_NOACCESS);
    if (!SpinCode || !ContinueCode || !Context64 || !Writable || !Page || !Straddle ||
        !VirtualAlloc(Straddle, 0x1000, MEM_COMMIT, PAGE_READWRITE))
    {
        skip("no memory\n");
        return;
    }
    Unmapped = (ULONG_PTR)Page + 0x8000;
    *(ULONG64 *)(SpinBody + 2) = (ULONG_PTR)&Victim.Stop;
    memcpy(SpinCode, FarCall, sizeof(FarCall));
    memcpy(SpinCode + sizeof(FarCall), SpinBody, sizeof(SpinBody));
    *(ULONG64 *)(ContinueBody + 2) = (ULONG_PTR)Context64;
    Thread = CreateThread(NULL, 0, VictimThread, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread: %lu\n", GetLastError());
    if (!Thread) return;

    /* The slot points where the process has no area: refused, nothing read or written */
    for (Offset = 0x10; Offset + AREA_SIZE < 0x1000; Offset += 16)
        if (*(volatile ULONG *)(ULONG_PTR)(0x7ffe0000 + Offset + OFF_TRANSITION) == 0) break;
    TestSlot(Thread, "kernel space (the shared user data)", 0xfffff78000000000ULL + Offset);
    TestSlot(Thread, "kernel space, not mapped", 0xffff800000000000ULL);
    TestSlot(Thread, "non-canonical", 0x8000000000000000ULL);
    TestSlot(Thread, "not mapped", Unmapped);
    TestSlot(Thread, "running into a no-access page", (ULONG_PTR)Straddle + 0x1000 - 0x100);

    /* The area says SAVED with the x87/SSE state: a read gives its registers; a write lands in the area. SAVED_READONLY:
     * the same read; the write is refused and the area stays */
    Victim.Options = SPIN_TRANSITION | SPIN_FPSAVED | SPIN_LAYER_NULL | SPIN_MARK;
    Victim.FpSaved = 1;
    for (i = 2; i <= 3; ++i)
    {
        PCSTR Name = (i == 2) ? "saved" : "saved, read-only";

        Victim.Transition = i;
        if (!Command(CMD_SPIN, TRUE))
        {
            ok(0, "%s: the thread did not reach 64-bit code\n", Name);
            continue;
        }
        memset(&Context, 0, sizeof(Context));
        Context.ContextFlags = CONTEXT_FULL | CONTEXT_EXTENDED_REGISTERS;
        Ret = Request(Thread, FALSE, &Context, &Error, &Ms);
        ok(Ret, "%s: the read failed: %lu\n", Name, Error);
        ok(Context.Eax == 0x11110000 && Context.Ebx == 0x11110001, "%s: eax %08lx ebx %08lx\n", Name, Context.Eax,
           Context.Ebx);
        ok(Context.SegCs == 0x23, "%s: cs %lx\n", Name, Context.SegCs);
        memset(&Context, 0, sizeof(Context));
        Context.ContextFlags = CONTEXT_INTEGER;
        Context.Eax = 0xdead;
        Ret = Request(Thread, TRUE, &Context, &Error, &Ms);
        if (i == 2) ok(Ret, "%s: the write failed: %lu\n", Name, Error);
        else ok(!Ret && Error == ERROR_RETRY, "%s: the write: %d, error %lu\n", Name, Ret, Error);
        EndSpin();
        ok(Victim.AreaEaxAfter == (i == 2 ? 0xdead : 0x11110000), "%s: eax %08lx in the area after the write\n", Name,
           Victim.AreaEaxAfter);
    }
    Victim.Transition = 2;
    Victim.FpSaved = 0;
    if (Command(CMD_SPIN, TRUE))
    {
        memset(&Context, 0, sizeof(Context));
        Context.ContextFlags = CONTEXT_FULL;
        Ret = Request(Thread, FALSE, &Context, &Error, &Ms);
        ok(!Ret && Error == ERROR_RETRY, "saved without FpSaved: the read: %d, error %lu\n", Ret, Error);
        ok(Ms < 2000, "saved without FpSaved: the read took %lu ms\n", Ms);
        EndSpin();
    }

    /* In a transition of the layer: refused after a bounded wait while it runs, at once while it is suspended */
    Victim.Options = SPIN_TRANSITION | SPIN_LAYER_NULL;
    Victim.Transition = 1;
    if (Command(CMD_SPIN, TRUE))
    {
        memset(&Context, 0, sizeof(Context));
        Context.ContextFlags = CONTEXT_FULL;
        Ret = Request(Thread, FALSE, &Context, &Error, &Ms);
        ok(!Ret && Error == ERROR_RETRY, "transition, running: %d, error %lu\n", Ret, Error);
        ok(Ms >= 50 && Ms < 2000, "transition, running: the read took %lu ms\n", Ms);
        Suspender = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, GetThreadId(Thread));
        ok(Suspender != NULL, "OpenThread: %lu\n", GetLastError());
        if (Suspender)
        {
            SuspendThread(Suspender);
            for (i = 0, Max = 0, Bad = 0; i < 20; ++i)
            {
                memset(&Context, 0, sizeof(Context));
                Context.ContextFlags = CONTEXT_FULL;
                Ret = Request(Suspender, FALSE, &Context, &Error, &Ms);
                if (Ret || Error != ERROR_RETRY) Bad++;
                if (Ms > Max) Max = Ms;
            }
            ResumeThread(Suspender);
            CloseHandle(Suspender);
            ok(Bad == 0, "transition, suspended: %lu of 20 reads were not refused\n", Bad);
            ok(Max < 50, "transition, suspended: a read took %lu ms\n", Max);
        }
        EndSpin();
    }
    else ok(0, "transition: the thread did not reach 64-bit code\n");

    /* NtContinue with the slot pointing anywhere: only a 2 in the thread's own writable memory becomes 1 */
    Number = NtContinueNumber();
    if (!Number)
        skip("no NtContinue number from the 64-bit build of the test (SYSCTX_HELPER64)\n");
    else
    {
        HANDLE File, Section;
        char Temp[MAX_PATH], Path[MAX_PATH];
        UCHAR Buffer[0x1000] = { 0 };
        DWORD Written;

        memcpy(ContinueCode, FarCall, sizeof(FarCall));
        *(ULONG *)(ContinueBody + 36) = Number;
        memcpy(ContinueCode + sizeof(FarCall), ContinueBody, sizeof(ContinueBody));

        *(volatile ULONG *)(Writable + OFF_TRANSITION) = 2;
        TestContinue("own memory, SAVED", (ULONG_PTR)Writable, (ULONG_PTR)Writable + OFF_TRANSITION, 1);
        *(volatile ULONG *)(Writable + OFF_TRANSITION) = 3;
        TestContinue("own memory, SAVED_READONLY", (ULONG_PTR)Writable, (ULONG_PTR)Writable + OFF_TRANSITION, 1);
        *(volatile ULONG *)(Writable + OFF_TRANSITION) = 4;
        TestContinue("own memory, 4", (ULONG_PTR)Writable, (ULONG_PTR)Writable + OFF_TRANSITION, 4);

        GetTempPathA(sizeof(Temp), Temp);
        _snprintf(Path, sizeof(Path), "%sctxlies%lu.bin", Temp, GetCurrentProcessId());
        Path[sizeof(Path) - 1] = 0;
        *(ULONG *)(Buffer + OFF_TRANSITION) = 2;
        File = CreateFileA(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            WriteFile(File, Buffer, sizeof(Buffer), &Written, NULL);
            CloseHandle(File);
        }
        File = CreateFileA(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_DELETE_ON_CLOSE, NULL);
        Section = (File != INVALID_HANDLE_VALUE) ? CreateFileMappingA(File, NULL, PAGE_READONLY, 0, 0, NULL) : NULL;
        if (Section) View = MapViewOfFile(Section, FILE_MAP_READ, 0, 0, 0);
        if (View)
            TestContinue("a read-only view", (ULONG_PTR)View, (ULONG_PTR)View + OFF_TRANSITION, 2);
        else
            skip("no read-only view\n");

        TestContinue("not mapped", Unmapped, 0, 0);
        TestContinue("non-canonical", 0x8000000000000000ULL, 0, 0);
        TestContinue("kernel space, not mapped", 0xffff800000000000ULL, 0, 0);
        /* A 2 in the shared user data at any offset (the kernel's alias is writable by the kernel) */
        for (Offset = 0x100; Offset + 4 <= 0xf00; ++Offset)
            if (*(volatile ULONG *)(ULONG_PTR)(0x7ffe0000 + Offset) == 2) break;
        if (Offset + 4 <= 0xf00)
            TestContinue("kernel space (the shared user data)", 0xfffff78000000000ULL + Offset - OFF_TRANSITION,
                         0x7ffe0000 + Offset, 2);
        else
            skip("no 2 in the shared user data\n");

        if (View) UnmapViewOfFile(View);
        if (Section) CloseHandle(Section);
        if (File != INVALID_HANDLE_VALUE) CloseHandle(File);
    }

    Victim.Cmd = CMD_QUIT;
    WaitForSingleObject(Thread, 10000);
    CloseHandle(Thread);
}

#else

START_TEST(Wow64ContextLies)
{
#ifdef _M_AMD64
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);

    /* The helper of the 32-bit test: the exit code is 0x10000 + the system call number of NtContinue */
    if (Argc >= 3 && !strcmp(Argv[2], "nr"))
    {
        const UCHAR *Stub = (const UCHAR *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtContinue");
        ULONG i;

        for (i = 0; Stub && i < 16; ++i)
        {
            if (Stub[i] == 0xb8)
                ExitProcess(0x10000 | (*(const ULONG UNALIGNED *)(Stub + i + 1) & 0xffff));
        }
        ExitProcess(0);
    }
#endif
    skip("The test is for 32-bit x86 threads under WoW64 (built with GCC)\n");
}

#endif
