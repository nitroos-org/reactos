/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     PsExitCallback test declarations
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#ifndef _KMTEST_PSEXITCALLBACK_H_
#define _KMTEST_PSEXITCALLBACK_H_

/* Call back into the threads of one process (PSEXITCB_ARM in) */
#define IOCTL_PSEXITCB_ARM    1
/* Stop calling back; the results so far (PSEXITCB_RESULTS out) */
#define IOCTL_PSEXITCB_RESULT 2

/* Index of the routine in the child's callback table (after user32's routines); its answer */
#define PSEXITCB_INDEX 255
#define PSEXITCB_XOR   0x5A5AA5A5

#define PSEXITCB_MAX_CALLS 4

typedef struct _PSEXITCB_ARM
{
    ULONG ProcessId;
    /* the thread that the parent created: its exit is not called back */
    ULONG SkipThreadId;
} PSEXITCB_ARM, *PPSEXITCB_ARM;

typedef struct _PSEXITCB_CALL
{
    ULONG ThreadId;
    LONG Status;
    /* the callback's answer, or 0 if it gave none */
    ULONG Answer;
    ULONG Argument;
} PSEXITCB_CALL, *PPSEXITCB_CALL;

typedef struct _PSEXITCB_RESULTS
{
    /* a thread of the process creates a thread: called back in the creating thread */
    ULONG CreateCalls;
    PSEXITCB_CALL Create[PSEXITCB_MAX_CALLS];
    /* a thread of the process exits: called back in the exiting thread */
    ULONG ExitCalls;
    PSEXITCB_CALL Exit[PSEXITCB_MAX_CALLS];
} PSEXITCB_RESULTS, *PPSEXITCB_RESULTS;

#endif /* _KMTEST_PSEXITCALLBACK_H_ */
