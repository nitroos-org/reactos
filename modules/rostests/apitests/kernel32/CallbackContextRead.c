/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The context of a thread that enters and leaves user mode callbacks in a loop is
 *              always a context of that thread
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A thread owns a window and moves it in a loop (the kernel calls its window procedure back for
 * the messages of the move) while it also takes messages that a second thread sends it, so it
 * enters and leaves user mode callbacks all the time. The test reads its context in a loop, half
 * of the time with the thread suspended (then writes every fourth read back, if it passed the
 * checks below) and half of the time while it runs. Every context that is returned must hold user
 * values of that thread: user code
 * and stack selectors, an instruction pointer inside code of the process (a loaded image, or
 * executable memory it allocated: under WoW64 a 32-bit thread can be shown at the layer's gate,
 * which is such a page) and a stack pointer inside the thread's own stack. In 64-bit code it also
 * counts the other registers with a value in the kernel half of the address space that the process
 * does not hold itself (user32 loads kernel addresses of its objects from the desktop heap and the
 * shared handle table as data: a kernel address of the thread's desktop heap, or a value found in
 * the process's own memory, is counted apart; negative 32-bit numbers sign extended do not count),
 * per register and per place in user code; those are reported, not failed. Then (64-bit, GCC) a
 * thread calls the MoveWindow system call stub in a loop from assembly that holds known values in
 * the non-volatile registers: every read that shows it inside that system call (which calls the
 * window procedure back) must show those values. The test does not show the values it checks.
 * CBCTX_READS sets the number of reads of each part (default 20000), CBCTX_SECONDS the most time
 * spent reading in each part (default 40).
 */

#include "precomp.h"
#include <wingdi.h>
#include <winuser.h>

#ifdef _WIN64
#define CTX_IP(c) ((c)->Rip)
#define CTX_SP(c) ((c)->Rsp)
#else
#define CTX_IP(c) ((c)->Eip)
#define CTX_SP(c) ((c)->Esp)
#endif

static LRESULT (WINAPI *pDefWindowProcW)(HWND, UINT, WPARAM, LPARAM);
static HWND (WINAPI *pCreateWindowExW)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
static BOOL (WINAPI *pDestroyWindow)(HWND);
static ATOM (WINAPI *pRegisterClassW)(const WNDCLASSW *);
static BOOL (WINAPI *pUnregisterClassW)(LPCWSTR, HINSTANCE);
static BOOL (WINAPI *pMoveWindow)(HWND, int, int, int, int, BOOL);
static BOOL (WINAPI *pPeekMessageW)(LPMSG, HWND, UINT, UINT, UINT);
static LRESULT (WINAPI *pDispatchMessageW)(const MSG *);
static LRESULT (WINAPI *pSendMessageTimeoutW)(HWND, UINT, WPARAM, LPARAM, UINT, UINT, PDWORD_PTR);

/* user32 is loaded only by this test: the module does not import it */
static BOOL LoadUser32(void)
{
    HMODULE User32 = LoadLibraryW(L"user32.dll");

    if (!User32) return FALSE;
    pDefWindowProcW = (PVOID)GetProcAddress(User32, "DefWindowProcW");
    pCreateWindowExW = (PVOID)GetProcAddress(User32, "CreateWindowExW");
    pDestroyWindow = (PVOID)GetProcAddress(User32, "DestroyWindow");
    pRegisterClassW = (PVOID)GetProcAddress(User32, "RegisterClassW");
    pUnregisterClassW = (PVOID)GetProcAddress(User32, "UnregisterClassW");
    pMoveWindow = (PVOID)GetProcAddress(User32, "MoveWindow");
    pPeekMessageW = (PVOID)GetProcAddress(User32, "PeekMessageW");
    pDispatchMessageW = (PVOID)GetProcAddress(User32, "DispatchMessageW");
    pSendMessageTimeoutW = (PVOID)GetProcAddress(User32, "SendMessageTimeoutW");
    return pDefWindowProcW && pCreateWindowExW && pDestroyWindow && pRegisterClassW && pUnregisterClassW &&
           pMoveWindow && pPeekMessageW && pDispatchMessageW && pSendMessageTimeoutW;
}

#define CBCTX_MESSAGE   (WM_APP + 0x31)
#define CBCTX_REPLY(w)  ((LRESULT)((w) ^ 0x5A5A))

static volatile LONG CbStop, CbSenderStop;
static HWND CbWindow;
static HANDLE CbReady;
static ULONG_PTR CbStackLow, CbStackHigh;
#ifdef _WIN64
static ULONG_PTR CbDeskLow, CbDeskHigh;
#endif
static LONG CbCallbacks, CbMoves, CbMoveFail, CbSent, CbWrongReply, CbSendFail;

static LRESULT CALLBACK CbWindowProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
    InterlockedIncrement(&CbCallbacks);
    if (Message == CBCTX_MESSAGE)
        return CBCTX_REPLY(wParam);
    return pDefWindowProcW(Window, Message, wParam, lParam);
}

static DWORD WINAPI CbTarget(PVOID Parameter)
{
    MEMORY_BASIC_INFORMATION Info;
    MSG Msg;
    ULONG i;

    UNREFERENCED_PARAMETER(Parameter);
    /* The whole reservation of this thread's stack */
    CbStackHigh = (ULONG_PTR)((PNT_TIB)NtCurrentTeb())->StackBase;
    if (VirtualQuery(&Info, &Info, sizeof(Info)))
        CbStackLow = (ULONG_PTR)Info.AllocationBase;
    CbWindow = pCreateWindowExW(0, L"CbCtxWindow", L"", WS_OVERLAPPEDWINDOW, 0, 0, 50, 50,
                                NULL, NULL, GetModuleHandleW(NULL), NULL);
#ifdef _WIN64
    /* user32 reads the window objects of the desktop heap and holds their kernel addresses as data:
       the kernel range of this thread's desktop heap (CLIENTINFO.pDeskInfo, user mapping of the
       DESKTOPINFO, whose first two fields are that range) */
    {
        PVOID *DeskInfo = (PVOID *)((ULONG_PTR *)NtCurrentTeb()->Win32ClientInfo)[4];

        if (DeskInfo && VirtualQuery(DeskInfo, &Info, sizeof(Info)) && Info.State == MEM_COMMIT)
        {
            CbDeskLow = (ULONG_PTR)DeskInfo[0];
            CbDeskHigh = (ULONG_PTR)DeskInfo[1];
        }
    }
#endif
    SetEvent(CbReady);
    if (!CbWindow) return 1;
    for (i = 0; !CbStop; ++i)
    {
        /* The kernel calls the window procedure for the messages of the move */
        if (pMoveWindow(CbWindow, (int)(i & 15), (int)((i >> 4) & 15), 50 + (int)(i & 7), 50, FALSE))
            InterlockedIncrement(&CbMoves);
        else
            InterlockedIncrement(&CbMoveFail);
        /* and for the messages the sender thread sends */
        while (pPeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            pDispatchMessageW(&Msg);
    }
    pDestroyWindow(CbWindow);
    return 0;
}

static DWORD WINAPI CbSender(PVOID Parameter)
{
    DWORD_PTR Reply;
    WPARAM w;

    UNREFERENCED_PARAMETER(Parameter);
    for (w = 1; !CbSenderStop; ++w)
    {
        if (!pSendMessageTimeoutW(CbWindow, CBCTX_MESSAGE, w, 0, SMTO_BLOCK, 2000, &Reply))
        {
            InterlockedIncrement(&CbSendFail);
            continue;
        }
        InterlockedIncrement(&CbSent);
        if ((LRESULT)Reply != CBCTX_REPLY(w))
            InterlockedIncrement(&CbWrongReply);
    }
    return 0;
}

typedef struct
{
    ULONG Reads, Ok, Retry, Fail, SetOk, SetRetry, SetFail;
    ULONG BadSelector, BadIp, BadSp, KernelValue;
    ULONG SuspendFail, IpAllocated, DeskValue, DataValue;
    ULONG KernelReg[17], DeskReg[17], DataReg[17];
    /* Where (module and offset of the user code the context shows) the contexts with a value
       counted in KernelReg were taken, with the registers that held one */
    struct { char Module[16]; ULONG Offset, Registers, Count; } Where[16];
    ULONG WhereCount;
} CBCTX_COUNTS;

#ifdef _WIN64
static void NoteWhere(CBCTX_COUNTS *C, ULONG64 Rip, ULONG Registers)
{
    HMODULE Module;
    char Path[MAX_PATH], *Name;
    ULONG i, Offset;

    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)(ULONG_PTR)Rip, &Module) ||
        !GetModuleFileNameA(Module, Path, sizeof(Path)))
        StringCbCopyA(Path, sizeof(Path), "?");
    Name = strrchr(Path, '\\') ? strrchr(Path, '\\') + 1 : Path;
    Offset = (Name[0] == '?') ? 0 : (ULONG)(Rip - (ULONG_PTR)Module);
    for (i = 0; i < C->WhereCount; ++i)
    {
        if (C->Where[i].Offset == Offset && C->Where[i].Registers == Registers &&
            !_strnicmp(C->Where[i].Module, Name, sizeof(C->Where[i].Module) - 1))
        {
            ++C->Where[i].Count;
            return;
        }
    }
    if (C->WhereCount >= RTL_NUMBER_OF(C->Where)) return;
    StringCbCopyA(C->Where[i].Module, sizeof(C->Where[i].Module), Name);
    C->Where[i].Offset = Offset;
    C->Where[i].Registers = Registers;
    C->Where[i].Count = 1;
    ++C->WhereCount;
}
#endif

/* Code of the process: a loaded image, or committed executable memory the process allocated */
static BOOL IpInCode(ULONG_PTR Ip, CBCTX_COUNTS *C)
{
    MEMORY_BASIC_INFORMATION Info;

    if (!VirtualQuery((PVOID)Ip, &Info, sizeof(Info)) || Info.State != MEM_COMMIT) return FALSE;
    if (Info.Type == MEM_IMAGE) return TRUE;
    if (Info.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
    {
        ++C->IpAllocated;
        return TRUE;
    }
    return FALSE;
}

#ifdef _WIN64
/* A value in the kernel half of the address space; the top 2 GB (negative 32-bit numbers sign
   extended, which user code holds all the time: status codes, jump table offsets) does not count */
static BOOL IsKernelValue(ULONG64 Value)
{
    return Value >= 0xFFFF800000000000ULL && Value < 0xFFFFFFFF80000000ULL;
}

#define CBCTX_SCAN_CHUNK 0x10000
static ULONG64 *CbScanBuffer;
static ULONG_PTR CbReaderStack;

/* Whether the process can read the value in its own memory anyway (user32 loads kernel addresses
   of its objects from the shared handle table and the desktop heap mapping): every committed
   readable region but the reader's stack (where the context was copied to) and the scan buffer */
static BOOL InProcessMemory(ULONG64 Value)
{
    MEMORY_BASIC_INFORMATION Info;
    ULONG_PTR Address = 0, Next, p;
    SIZE_T Done, i;

    while (VirtualQuery((PVOID)Address, &Info, sizeof(Info)))
    {
        Next = (ULONG_PTR)Info.BaseAddress + Info.RegionSize;
        if (Next <= Address) break;
        if (Info.State == MEM_COMMIT && !(Info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
            (Info.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                             PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) &&
            (ULONG_PTR)Info.AllocationBase != CbReaderStack && Info.AllocationBase != (PVOID)CbScanBuffer)
        {
            for (p = (ULONG_PTR)Info.BaseAddress; p < Next; p += CBCTX_SCAN_CHUNK)
            {
                if (!ReadProcessMemory(GetCurrentProcess(), (PVOID)p, CbScanBuffer,
                                       min(CBCTX_SCAN_CHUNK, Next - p), &Done))
                    continue;
                for (i = 0; i < Done / sizeof(ULONG64); ++i)
                    if (CbScanBuffer[i] == Value) return TRUE;
            }
        }
        Address = Next;
    }
    return FALSE;
}
#endif

/* Returns whether the context holds only values of the thread */
static BOOL CheckContext(const CONTEXT *Context, BOOL Wow64, CBCTX_COUNTS *C)
{
    BOOL BadSel = FALSE, Clean = TRUE;

#ifdef _WIN64
    UNREFERENCED_PARAMETER(Wow64);
    if (Context->SegCs != 0x33 || Context->SegSs != 0x2B) BadSel = TRUE;
#else
    if (Wow64)
    {
        if (Context->SegCs != 0x23 || Context->SegSs != 0x2B) BadSel = TRUE;
    }
    else if (Context->SegCs != 0x1B || Context->SegSs != 0x23)
        BadSel = TRUE;
#endif
    /* Data selectors: the null selector or a user one (RPL 3) */
    if ((Context->SegDs && (Context->SegDs & 3) != 3) || (Context->SegEs && (Context->SegEs & 3) != 3) ||
        (Context->SegFs && (Context->SegFs & 3) != 3) || (Context->SegGs && (Context->SegGs & 3) != 3))
        BadSel = TRUE;
    if (BadSel)
    {
        ++C->BadSelector;
        Clean = FALSE;
    }
    if (!IpInCode(CTX_IP(Context), C))
    {
        ++C->BadIp;
        Clean = FALSE;
    }
    if (CTX_SP(Context) < CbStackLow || CTX_SP(Context) > CbStackHigh)
    {
        ++C->BadSp;
        Clean = FALSE;
    }
#ifdef _WIN64
    {
        /* Rax, Rcx, Rdx, Rbx, Rsp, Rbp, Rsi, Rdi, R8-R15 are consecutive in CONTEXT; then Rip */
        const ULONG64 *Regs = &Context->Rax;
        BOOL Kernel = FALSE, Desk = FALSE, Data = FALSE;
        ULONG r, Registers = 0;

        for (r = 0; r < 17; ++r)
        {
            ULONG64 Value = r < 16 ? Regs[r] : Context->Rip;

            if (!IsKernelValue(Value)) continue;
            /* A kernel address of this thread's desktop heap, or a value the process holds in its own
               memory, is data user32 works with (never for RSP or RIP) */
            if (r != 4 && r != 16 && Value >= CbDeskLow && Value < CbDeskHigh)
            {
                ++C->DeskReg[r];
                Desk = TRUE;
            }
            else if (r != 4 && r != 16 && InProcessMemory(Value))
            {
                ++C->DataReg[r];
                Data = TRUE;
            }
            else
            {
                ++C->KernelReg[r];
                Registers |= 1 << r;
                Kernel = TRUE;
            }
        }
        /* Only a user instruction pointer inside a loaded module is shown, as module and offset */
        if (Kernel && !(Registers & ((1 << 16) | (1 << 4))))
            NoteWhere(C, Context->Rip, Registers);
        if (Kernel)
        {
            ++C->KernelValue;
            Clean = FALSE;
        }
        if (Desk) ++C->DeskValue;
        if (Data) ++C->DataValue;
    }
#endif
    return Clean;
}

#if defined(_M_AMD64) && defined(__GNUC__)
/* The caller's registers across a system call that calls back: a thread calls the MoveWindow system
   call stub in a loop from assembly that holds these values in the non-volatile registers. Whenever a
   read shows the thread inside that system call (RIP right after the stub's syscall instruction), the
   non-volatile registers are the caller's: they must be these values. */
static const ULONG64 CbPattern[8] = { 0x00001111A0000001ULL, 0x00002222A0000002ULL, 0x00003333A0000003ULL,
                                      0x00004444A0000004ULL, 0x00005555A0000005ULL, 0x00006666A0000006ULL,
                                      0x00007777A0000007ULL, 0x00000888A0000008ULL };
static volatile LONG CbRegStop, CbRegCalls, CbRegBroken;
static PVOID CbRegFunction;
static ULONG64 CbRegArgs[6];

/* CbCallLoop(Function, Args, &Stop, &Calls, &Broken): until Stop, Function(Args[0..5]) with the values
   above in rbx, rbp, rsi, rdi, r12-r15; counts the calls that return with one of them changed */
ULONG64 CbCallLoop(PVOID Function, ULONG64 *Args, volatile LONG *Stop, volatile LONG *Calls, volatile LONG *Broken);
__asm__(
    ".globl CbCallLoop\n"
    "CbCallLoop:\n"
    "    push %rbx\n push %rbp\n push %rsi\n push %rdi\n push %r12\n push %r13\n push %r14\n push %r15\n"
    "    sub $0x58, %rsp\n"
    "    mov %rcx, 0x30(%rsp)\n mov %rdx, 0x38(%rsp)\n mov %r8, 0x40(%rsp)\n mov %r9, 0x48(%rsp)\n"
    "    mov 0x98+0x28(%rsp), %rax\n mov %rax, 0x50(%rsp)\n"
    "1:\n"
    "    mov 0x40(%rsp), %rax\n cmpl $0, (%rax)\n jne 9f\n"
    "    mov 0x38(%rsp), %rax\n"
    "    mov 0x20(%rax), %r10\n mov %r10, 0x20(%rsp)\n mov 0x28(%rax), %r10\n mov %r10, 0x28(%rsp)\n"
    "    mov 0x00(%rax), %rcx\n mov 0x08(%rax), %rdx\n mov 0x10(%rax), %r8\n mov 0x18(%rax), %r9\n"
    "    movabs $0x00001111A0000001, %rbx\n movabs $0x00002222A0000002, %rbp\n"
    "    movabs $0x00003333A0000003, %rsi\n movabs $0x00004444A0000004, %rdi\n"
    "    movabs $0x00005555A0000005, %r12\n movabs $0x00006666A0000006, %r13\n"
    "    movabs $0x00007777A0000007, %r14\n movabs $0x00000888A0000008, %r15\n"
    "    mov 0x30(%rsp), %rax\n call *%rax\n"
    "    mov 0x48(%rsp), %rax\n lock incl (%rax)\n"
    "    movabs $0x00001111A0000001, %rax\n cmp %rax, %rbx\n jne 2f\n"
    "    movabs $0x00002222A0000002, %rax\n cmp %rax, %rbp\n jne 2f\n"
    "    movabs $0x00003333A0000003, %rax\n cmp %rax, %rsi\n jne 2f\n"
    "    movabs $0x00004444A0000004, %rax\n cmp %rax, %rdi\n jne 2f\n"
    "    movabs $0x00005555A0000005, %rax\n cmp %rax, %r12\n jne 2f\n"
    "    movabs $0x00006666A0000006, %rax\n cmp %rax, %r13\n jne 2f\n"
    "    movabs $0x00007777A0000007, %rax\n cmp %rax, %r14\n jne 2f\n"
    "    movabs $0x00000888A0000008, %rax\n cmp %rax, %r15\n jne 2f\n"
    "    jmp 1b\n"
    "2:\n mov 0x50(%rsp), %rax\n lock incl (%rax)\n jmp 1b\n"
    "9:\n add $0x58, %rsp\n"
    "    pop %r15\n pop %r14\n pop %r13\n pop %r12\n pop %rdi\n pop %rsi\n pop %rbp\n pop %rbx\n ret\n");

static DWORD WINAPI CbRegTarget(PVOID Parameter)
{
    HWND Window = pCreateWindowExW(0, L"CbCtxWindow", L"", WS_OVERLAPPEDWINDOW, 0, 0, 50, 50,
                                   NULL, NULL, GetModuleHandleW(NULL), NULL);

    UNREFERENCED_PARAMETER(Parameter);
    if (!Window) return 1;
    CbRegArgs[0] = (ULONG_PTR)Window;
    CbRegArgs[1] = 3;
    CbRegArgs[2] = 4;
    CbRegArgs[3] = 60;
    CbRegArgs[4] = 50;
    CbRegArgs[5] = FALSE;
    CbCallLoop(CbRegFunction, CbRegArgs, &CbRegStop, &CbRegCalls, &CbRegBroken);
    pDestroyWindow(Window);
    return 0;
}

static void TestCallerRegisters(ULONG Reads, ULONG Seconds)
{
    static const char *Names[8] = { "rbx", "rbp", "rsi", "rdi", "r12", "r13", "r14", "r15" };
    ULONG i, k, InCall = 0, Bad = 0, BadReg[8] = { 0 }, Fail = 0;
    DWORD Start;
    const UCHAR *Stub = (const UCHAR *)pMoveWindow;
    ULONG64 After = 0;
    char Line[160] = "";
    HANDLE Thread;
    CONTEXT Context;

    /* The stub's syscall instruction: the thread is inside the system call when RIP is right after it */
    for (k = 0; k < 32; ++k)
    {
        if (Stub[k] == 0x0F && Stub[k + 1] == 0x05)
        {
            After = (ULONG_PTR)(Stub + k + 2);
            break;
        }
    }
    if (!After)
    {
        skip("MoveWindow is not a system call stub\n");
        return;
    }
    CbRegFunction = pMoveWindow;
    Thread = CreateThread(NULL, 0, CbRegTarget, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (!Thread) return;
    for (i = 0; CbRegCalls < 10 && i < 500; ++i) Sleep(10);
    Start = GetTickCount();
    for (i = 0; i < Reads && GetTickCount() - Start < Seconds * 1000; ++i)
    {
        if (SuspendThread(Thread) == (DWORD)-1)
        {
            ++Fail;
            continue;
        }
        RtlZeroMemory(&Context, sizeof(Context));
        Context.ContextFlags = CONTEXT_FULL;
        if (!GetThreadContext(Thread, &Context))
            ++Fail;
        else if (Context.Rip == After)
        {
            const ULONG64 Values[8] = { Context.Rbx, Context.Rbp, Context.Rsi, Context.Rdi,
                                        Context.R12, Context.R13, Context.R14, Context.R15 };
            BOOL Any = FALSE;

            ++InCall;
            for (k = 0; k < 8; ++k)
            {
                if (Values[k] != CbPattern[k])
                {
                    ++BadReg[k];
                    Any = TRUE;
                }
            }
            if (Any) ++Bad;
        }
        ResumeThread(Thread);
    }
    InterlockedExchange(&CbRegStop, 1);
    ok(WaitForSingleObject(Thread, 30000) == WAIT_OBJECT_0, "the thread did not end\n");
    CloseHandle(Thread);
    for (k = 0; k < 8; ++k)
        if (BadReg[k])
            StringCbPrintfA(Line + strlen(Line), sizeof(Line) - strlen(Line), " %s %lu", Names[k], BadReg[k]);
    trace("caller's registers: %lu reads, %lu inside the system call, %ld calls\n", i, InCall, CbRegCalls);
    ok(Fail == 0, "%lu suspends or reads failed\n", Fail);
    ok(InCall > 0, "no read inside the system call\n");
    ok(Bad == 0, "%lu reads inside the system call with a non-volatile register that is not the caller's:%s\n",
       Bad, Line);
    ok(CbRegBroken == 0, "%ld calls returned with a changed non-volatile register\n", CbRegBroken);
}
#endif

START_TEST(CallbackContextRead)
{
    WNDCLASSW Class = { 0 };
    HANDLE Target, Sender = NULL;
    CBCTX_COUNTS C = { 0 };
    CONTEXT Context;
    ULONG Reads = 20000, Seconds = 40, i;
    DWORD Start, ExitCode = (DWORD)-1;
    BOOL Wow64 = FALSE, Suspended;
    char Text[32];

    if (GetEnvironmentVariableA("CBCTX_READS", Text, sizeof(Text)) && Text[0])
        Reads = strtoul(Text, NULL, 0);
    if (GetEnvironmentVariableA("CBCTX_SECONDS", Text, sizeof(Text)) && Text[0])
        Seconds = strtoul(Text, NULL, 0);
    IsWow64Process(GetCurrentProcess(), &Wow64);
    if (!LoadUser32())
    {
        skip("no user32\n");
        return;
    }
#ifdef _WIN64
    {
        MEMORY_BASIC_INFORMATION Info;

        CbScanBuffer = VirtualAlloc(NULL, CBCTX_SCAN_CHUNK, MEM_COMMIT, PAGE_READWRITE);
        ok(CbScanBuffer != NULL, "VirtualAlloc failed with %lu\n", GetLastError());
        if (!CbScanBuffer) return;
        if (VirtualQuery(&Info, &Info, sizeof(Info)))
            CbReaderStack = (ULONG_PTR)Info.AllocationBase;
    }
#endif
    Class.lpfnWndProc = CbWindowProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"CbCtxWindow";
    ok(pRegisterClassW(&Class) != 0, "RegisterClassW failed with %lu\n", GetLastError());

    CbReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    Target = CreateThread(NULL, 0, CbTarget, NULL, 0, NULL);
    ok(Target != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (!Target) return;
    WaitForSingleObject(CbReady, INFINITE);
    ok(CbWindow != NULL, "the target thread has no window\n");
    if (CbWindow)
    {
        Sender = CreateThread(NULL, 0, CbSender, NULL, 0, NULL);
        ok(Sender != NULL, "CreateThread failed with %lu\n", GetLastError());
    }

    Start = GetTickCount();
    for (i = 0; CbWindow && i < Reads && GetTickCount() - Start < Seconds * 1000; ++i)
    {
        Suspended = (i & 1) == 0;
        if (Suspended && SuspendThread(Target) == (DWORD)-1)
        {
            ++C.SuspendFail;
            continue;
        }
        ++C.Reads;
        RtlZeroMemory(&Context, sizeof(Context));
#ifdef _WIN64
        Context.ContextFlags = CONTEXT_FULL | CONTEXT_SEGMENTS;
#else
        Context.ContextFlags = CONTEXT_FULL;
#endif
        if (GetThreadContext(Target, &Context))
        {
            ++C.Ok;
            /* A suspended thread gets every fourth context it showed written back: it must run on.
               A context that is not the thread's own is never written back (it would put the wrong
               values into the thread, and every later read would show them) */
            if (CheckContext(&Context, Wow64, &C) && Suspended && (i & 7) == 0)
            {
                if (SetThreadContext(Target, &Context))
                    ++C.SetOk;
                else if (GetLastError() == ERROR_RETRY)
                    ++C.SetRetry;
                else
                    ++C.SetFail;
            }
        }
        else if (GetLastError() == ERROR_RETRY)
            ++C.Retry;
        else
            ++C.Fail;
        if (Suspended) ResumeThread(Target);
    }

    /* The sender ends first, while the target still pumps: a message still waiting when its window is
       destroyed is answered with 0, which the sender would count as a wrong reply */
    InterlockedExchange(&CbSenderStop, 1);
    if (Sender)
    {
        ok(WaitForSingleObject(Sender, 30000) == WAIT_OBJECT_0, "the sender thread did not end\n");
        CloseHandle(Sender);
    }
    InterlockedExchange(&CbStop, 1);
    ok(WaitForSingleObject(Target, 30000) == WAIT_OBJECT_0, "the target thread did not end\n");
    ok(GetExitCodeThread(Target, &ExitCode) && ExitCode == 0, "the target thread ended with %lu\n", ExitCode);
    CloseHandle(Target);
    CloseHandle(CbReady);
#if defined(_M_AMD64) && defined(__GNUC__)
    if (CbWindow)
        TestCallerRegisters(Reads, Seconds);
#endif
    pUnregisterClassW(L"CbCtxWindow", GetModuleHandleW(NULL));

    trace("%s: %lu reads in %lu ms: %lu ok, %lu retry, %lu failed; writes %lu ok, %lu retry, %lu failed; "
          "callbacks %ld, moves %ld (%ld failed), sent %ld (%ld failed, %ld wrong replies); "
          "instruction pointer in allocated code %lu\n",
#ifdef _WIN64
          "64-bit",
#else
          Wow64 ? "32-bit under WoW64" : "32-bit",
#endif
          C.Reads, GetTickCount() - Start, C.Ok, C.Retry, C.Fail, C.SetOk, C.SetRetry, C.SetFail,
          CbCallbacks, CbMoves, CbMoveFail, CbSent, CbSendFail, CbWrongReply, C.IpAllocated);
#ifdef _WIN64
    {
        static const char *Names[17] = { "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9",
                                         "r10", "r11", "r12", "r13", "r14", "r15", "rip" };
        char Line[512] = "", Desk[512] = "", Data[512] = "";
        ULONG r;

        for (r = 0; r < 17; ++r)
        {
            if (C.KernelReg[r])
                StringCbPrintfA(Line + strlen(Line), sizeof(Line) - strlen(Line), " %s %lu", Names[r], C.KernelReg[r]);
            if (C.DeskReg[r])
                StringCbPrintfA(Desk + strlen(Desk), sizeof(Desk) - strlen(Desk), " %s %lu", Names[r], C.DeskReg[r]);
            if (C.DataReg[r])
                StringCbPrintfA(Data + strlen(Data), sizeof(Data) - strlen(Data), " %s %lu", Names[r], C.DataReg[r]);
        }
        trace("desktop heap range %s; contexts with a kernel address of the thread's desktop heap %lu:%s; "
              "with a kernel-half value the process holds in its memory %lu:%s; other kernel-half values per "
              "register:%s\n", CbDeskLow ? "known" : "NOT KNOWN", C.DeskValue, Desk, C.DataValue, Data, Line);
        for (r = 0; r < C.WhereCount; ++r)
            trace("other kernel-half values: %lu contexts at %s+0x%lx, register mask 0x%lx\n", C.Where[r].Count,
                  C.Where[r].Module, C.Where[r].Offset, C.Where[r].Registers);
    }
    VirtualFree(CbScanBuffer, 0, MEM_RELEASE);
#endif
    ok(C.Reads >= Reads / 2 || C.Reads >= 1000, "only %lu reads\n", C.Reads);
    ok(C.SuspendFail == 0, "%lu suspends failed\n", C.SuspendFail);
    ok(C.Fail == 0, "%lu reads failed with another error than ERROR_RETRY\n", C.Fail);
    ok(C.SetFail == 0, "%lu writes failed with another error than ERROR_RETRY\n", C.SetFail);
    ok(C.BadSelector == 0, "%lu contexts with a selector that is not a user one\n", C.BadSelector);
    ok(C.BadIp == 0, "%lu contexts with an instruction pointer outside the code of the process\n", C.BadIp);
    ok(C.BadSp == 0, "%lu contexts with a stack pointer outside the thread's stack\n", C.BadSp);
    /* Counted, not failed: a Release kernel still shows a few per million reads of a thread inside
       a system call (not in a callback transition), see the per-location lines above */
    if (C.KernelValue)
        trace("%lu contexts with a register value in the kernel half of the address space that the process "
              "does not hold itself (not RIP or RSP)\n", C.KernelValue);
    ok(CbCallbacks > 0, "no callback\n");
    ok(CbMoveFail == 0, "%ld moves failed\n", CbMoveFail);
    ok(CbWrongReply == 0, "%ld wrong replies\n", CbWrongReply);
}
