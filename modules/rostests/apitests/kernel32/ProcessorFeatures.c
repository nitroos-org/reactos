/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The vector instruction sets IsProcessorFeaturePresent reports can be used by a program
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A program takes AVX, AVX2 and AVX-512 code paths on the word of IsProcessorFeaturePresent. The processor
 * can only run them when the system has enabled the matching extended state, so a feature is not reported
 * without it. Each reported feature is checked against the enabled state and by executing one instruction
 * of it. The C runtime of the system (ucrtbase.dll) selects its string functions this way.
 */

#include "precomp.h"

#ifndef PF_XSAVE_ENABLED
#define PF_XSAVE_ENABLED 17
#endif
#ifndef PF_AVX_INSTRUCTIONS_AVAILABLE
#define PF_AVX_INSTRUCTIONS_AVAILABLE 39
#endif
#ifndef PF_AVX2_INSTRUCTIONS_AVAILABLE
#define PF_AVX2_INSTRUCTIONS_AVAILABLE 40
#endif
#ifndef PF_AVX512F_INSTRUCTIONS_AVAILABLE
#define PF_AVX512F_INSTRUCTIONS_AVAILABLE 41
#endif

#define XS_AVX     0x04ULL
#define XS_AVX512  0xE0ULL

typedef DWORD64 (WINAPI *PFN_GetEnabledXStateFeatures)(void);

#if defined(__GNUC__) && (defined(_M_IX86) || defined(_M_AMD64))

/* the 32-bit build does not allow the compiler the XMM registers, so it has none to be told about */
#ifdef _M_AMD64
#define XMM0 "xmm0"
#define XMM1 "xmm1"
#else
#define XMM0 "memory"
#define XMM1 "memory"
#endif

/* TRUE when the instruction ran, FALSE when it raised an exception */
static BOOL RunAvx(void)
{
    BOOL Ran = TRUE;

    _SEH2_TRY
    {
        __asm__ __volatile__("vxorps %%ymm0, %%ymm0, %%ymm0\n\tvzeroupper" : : : XMM0);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Ran = FALSE;
    }
    _SEH2_END;
    return Ran;
}

static BOOL RunAvx2(void)
{
    BOOL Ran = TRUE;

    _SEH2_TRY
    {
        __asm__ __volatile__("vpxor %%ymm0, %%ymm0, %%ymm0\n\tvpcmpeqw %%ymm0, %%ymm0, %%ymm1\n\tvzeroupper" : : : XMM0, XMM1);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Ran = FALSE;
    }
    _SEH2_END;
    return Ran;
}

static BOOL RunAvx512(void)
{
    BOOL Ran = TRUE;

    _SEH2_TRY
    {
        __asm__ __volatile__("vpxord %%zmm0, %%zmm0, %%zmm0\n\tvzeroupper" : : : XMM0);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Ran = FALSE;
    }
    _SEH2_END;
    return Ran;
}

#else

static BOOL RunAvx(void) { return TRUE; }
static BOOL RunAvx2(void) { return TRUE; }
static BOOL RunAvx512(void) { return TRUE; }

#endif

/* wcsnlen and strnlen over strings longer than a vector, which is where the AVX2 path of the C runtime starts */
static void TestCRuntime(void)
{
    typedef size_t (__cdecl *PFN_wcsnlen)(const WCHAR *, size_t);
    typedef size_t (__cdecl *PFN_strnlen)(const char *, size_t);
    HMODULE Ucrt;
    PFN_wcsnlen pwcsnlen;
    PFN_strnlen pstrnlen;
    WCHAR Wide[200];
    char Narrow[200];
    ULONG i;

    Ucrt = LoadLibraryW(L"ucrtbase.dll");
    if (!Ucrt)
    {
        skip("ucrtbase.dll is not available\n");
        return;
    }
    pwcsnlen = (PVOID)GetProcAddress(Ucrt, "wcsnlen");
    pstrnlen = (PVOID)GetProcAddress(Ucrt, "strnlen");
    ok(pwcsnlen && pstrnlen, "wcsnlen or strnlen is missing\n");
    if (pwcsnlen && pstrnlen)
    {
        for (i = 0; i < 199; i++)
        {
            Wide[i] = L'a';
            Narrow[i] = 'a';
        }
        Wide[199] = 0;
        Narrow[199] = 0;
        for (i = 0; i < 128; i++)
        {
            ok(pwcsnlen(Wide + i, 1000) == 199 - i, "wcsnlen at %lu: %lu\n", i, (ULONG)pwcsnlen(Wide + i, 1000));
            ok(pstrnlen(Narrow + i, 1000) == 199 - i, "strnlen at %lu: %lu\n", i, (ULONG)pstrnlen(Narrow + i, 1000));
        }
        ok(pwcsnlen(Wide, 100) == 100, "wcsnlen with a count: %lu\n", (ULONG)pwcsnlen(Wide, 100));
    }
    FreeLibrary(Ucrt);
}

/* The math functions of the C runtimes have FMA3 versions. They are used when the processor reports FMA, and are
   valid only with AVX state enabled. Each call is guarded, an invalid opcode fault is a failure of the test. */
static void TestMath(const WCHAR *Name)
{
    typedef double (__cdecl *PFN_double1)(double);
    typedef double (__cdecl *PFN_double2)(double, double);
    static const char *const Functions1[] = { "exp", "log", "log10", "sin", "cos", "tan", "atan" };
    HMODULE Module = LoadLibraryW(Name);
    PFN_double1 p1;
    PFN_double2 pPow;
    double Result = 0;
    BOOL Ran;
    ULONG i;

    if (!Module)
    {
        skip("%ls is not available\n", Name);
        return;
    }
    pPow = (PVOID)GetProcAddress(Module, "pow");
    if (pPow)
    {
        Ran = TRUE;
        _SEH2_TRY
        {
            Result = pPow(2.0, 10.0);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Ran = FALSE;
        }
        _SEH2_END;
        ok(Ran, "%ls pow raised an exception\n", Name);
        ok(!Ran || (Result > 1023.99 && Result < 1024.01), "%ls pow(2, 10) is %f\n", Name, Result);
    }
    for (i = 0; i < ARRAYSIZE(Functions1); i++)
    {
        p1 = (PVOID)GetProcAddress(Module, Functions1[i]);
        if (!p1)
            continue;
        Ran = TRUE;
        _SEH2_TRY
        {
            Result = p1(0.5);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Ran = FALSE;
        }
        _SEH2_END;
        ok(Ran, "%ls %s raised an exception\n", Name, Functions1[i]);
    }
    FreeLibrary(Module);
}

START_TEST(ProcessorFeatures)
{
    PFN_GetEnabledXStateFeatures pGetEnabledXStateFeatures;
    BOOL Xsave, Avx, Avx2, Avx512;
    DWORD64 Enabled = 0;

    pGetEnabledXStateFeatures = (PVOID)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetEnabledXStateFeatures");
    if (pGetEnabledXStateFeatures)
        Enabled = pGetEnabledXStateFeatures();

    Xsave = IsProcessorFeaturePresent(PF_XSAVE_ENABLED);
    Avx = IsProcessorFeaturePresent(PF_AVX_INSTRUCTIONS_AVAILABLE);
    Avx2 = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE);
    Avx512 = IsProcessorFeaturePresent(PF_AVX512F_INSTRUCTIONS_AVAILABLE);
    trace("xsave %d avx %d avx2 %d avx512f %d, enabled state 0x%I64x\n", Xsave, Avx, Avx2, Avx512, Enabled);

    ok(!Avx2 || Avx, "AVX2 is reported without AVX\n");
    ok(!Avx512 || Avx2, "AVX-512 is reported without AVX2\n");
    ok(!Avx || Xsave, "AVX is reported on a system with no XSAVE\n");
    ok(!Avx || (Enabled & XS_AVX) == XS_AVX, "AVX is reported, the enabled state is 0x%I64x\n", Enabled);
    ok(!Avx512 || (Enabled & XS_AVX512) == XS_AVX512, "AVX-512 is reported, the enabled state is 0x%I64x\n", Enabled);

    if (Avx)
        ok(RunAvx(), "an AVX instruction raised an exception although AVX is reported\n");
    if (Avx2)
        ok(RunAvx2(), "an AVX2 instruction raised an exception although AVX2 is reported\n");
    if (Avx512)
        ok(RunAvx512(), "an AVX-512 instruction raised an exception although AVX-512 is reported\n");

    TestMath(L"msvcrt.dll");
    TestCRuntime();
    TestMath(L"ucrtbase.dll");
}
