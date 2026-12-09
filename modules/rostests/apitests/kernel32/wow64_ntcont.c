/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     PE32 fixture for Wow64NtContinue.c: NtContinue of a context that names only some register groups
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The thread keeps constants in xmm0-xmm7 and continues with a context that names CONTEXT_CONTROL | CONTEXT_INTEGER
 * only, at a function on a stack of its own (no RtlCaptureContext: the continue must not depend on the stack it
 * leaves). That function reads xmm0-xmm7 first and exits with the mask of the registers that changed: the groups a
 * context does not name stay as they were. Exit code 0: nothing changed; 100 and 101: the fixture itself failed.
 */
#define WIN32_NO_STATUS
#include <windows.h>

typedef LONG (NTAPI *PNTCONTINUE)(PCONTEXT, BOOLEAN);

static unsigned char In[8][16], Out[8][16];
static unsigned char Stack[65536] __attribute__((aligned(16)));

static void __attribute__((noreturn)) Resume(void)
{
    int i, j, bad = 0;

    __asm__ __volatile__(
        "movdqu %%xmm0, 0(%0)\n\tmovdqu %%xmm1, 16(%0)\n\tmovdqu %%xmm2, 32(%0)\n\tmovdqu %%xmm3, 48(%0)\n\t"
        "movdqu %%xmm4, 64(%0)\n\tmovdqu %%xmm5, 80(%0)\n\tmovdqu %%xmm6, 96(%0)\n\tmovdqu %%xmm7, 112(%0)\n\t"
        : : "r"(Out) : "memory");
    for (i = 0; i < 8; i++)
        for (j = 0; j < 16; j++)
            if (In[i][j] != Out[i][j])
            {
                bad |= 1 << i;
                break;
            }
    ExitProcess(bad);
}

void __cdecl mainCRTStartup(void)
{
    static CONTEXT Ctx;
    PNTCONTINUE pNtContinue = (PNTCONTINUE)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtContinue");
    unsigned int cs = 0, ss = 0;
    int i, j;

    if (!pNtContinue)
        ExitProcess(100);
    for (i = 0; i < 8; i++)
        for (j = 0; j < 16; j++)
            In[i][j] = (unsigned char)(0x10 * (i + 1) + j + 1);
    Ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    Ctx.Eip = (DWORD)(ULONG_PTR)Resume;
    Ctx.Esp = (DWORD)(ULONG_PTR)(Stack + sizeof(Stack) - 64);
    Ctx.EFlags = 0x202;
    /* The control group holds the segments of the code and the stack: the ones this thread runs with (on a
     * native i386 system they are not the same as under WoW64) */
    __asm__ __volatile__("movw %%cs, %w0" : "+r"(cs));
    __asm__ __volatile__("movw %%ss, %w0" : "+r"(ss));
    Ctx.SegCs = cs;
    Ctx.SegSs = ss;
    __asm__ __volatile__(
        "movdqu 0(%0), %%xmm0\n\tmovdqu 16(%0), %%xmm1\n\tmovdqu 32(%0), %%xmm2\n\tmovdqu 48(%0), %%xmm3\n\t"
        "movdqu 64(%0), %%xmm4\n\tmovdqu 80(%0), %%xmm5\n\tmovdqu 96(%0), %%xmm6\n\tmovdqu 112(%0), %%xmm7\n\t"
        : : "r"(In));
    pNtContinue(&Ctx, FALSE);
    ExitProcess(101);
}
