/*
 * PROJECT:     ReactOS KDBG Kernel Debugger
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Useful debugging macros
 * COPYRIGHT:   Copyright 2023 Hermès Bélusca-Maïto <hermes.belusca-maito@reactos.org>
 */

/*
 * NOTE: Define NDEBUG before including this header
 * to disable debugging macros.
 */

#pragma once

#ifndef __RELFILE__
#define __RELFILE__ __FILE__
#endif

/* Print stuff only on Debug Builds */
#if DBG

    /*
     * KdbPrintf writes to the terminal directly, which is only safe inside the
     * debugger, where the other processors are frozen. KDBG also has code that
     * runs outside of it: a processor that enters the debugger would freeze
     * that code while it holds the lock of the terminal, and then wait for
     * the lock forever. DbgPrint enters the debugger first. A processor that
     * runs sees KdEnteredDebugger set only when it is in the debugger itself.
     */
    #define KDB_DPRINT(fmt, ...) \
        do { \
            if (KdEnteredDebugger) \
                KdbPrintf("(%s:%d) " fmt, __RELFILE__, __LINE__, ##__VA_ARGS__); \
            else \
                DbgPrint("(%s:%d) " fmt, __RELFILE__, __LINE__, ##__VA_ARGS__); \
        } while (0)

    /* These are always printed */
    #define DPRINT1(fmt, ...)   KDB_DPRINT(fmt, ##__VA_ARGS__)

    /* These are printed only if NDEBUG is NOT defined */
    #ifndef NDEBUG
        #define DPRINT(fmt, ...)    KDB_DPRINT(fmt, ##__VA_ARGS__)
    #else
#if defined(_MSC_VER)
        #define DPRINT  __noop
#else
        #define DPRINT(...) do { if(0) { KdbPrintf(__VA_ARGS__); } } while(0)
#endif
    #endif

#else /* not DBG */

    /* On non-debug builds, we never show these */
#if defined(_MSC_VER)
    #define DPRINT1 __noop
    #define DPRINT  __noop
#else
    #define DPRINT1(...) do { if(0) { KdbPrintf(__VA_ARGS__); } } while(0)
    #define DPRINT(...) do { if(0) { KdbPrintf(__VA_ARGS__); } } while(0)
#endif /* _MSC_VER */

#endif /* not DBG */

/* EOF */
