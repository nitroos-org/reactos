/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     KeApcLost test declarations
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#ifndef _KMTEST_KEAPCLOST_H_
#define _KMTEST_KEAPCLOST_H_

/* The state of a thread (id in) and of every processor (out: KEAPCLOST_STATE) */
#define IOCTL_KEAPCLOST_STATE 1
/* Queue a kernel APC without a routine of its own to a thread (id in): it only asks for an APC interrupt */
#define IOCTL_KEAPCLOST_POKE  2

#define KEAPCLOST_MAX_CPUS 16

typedef struct _KEAPCLOST_CPU
{
    ULONG Number;
    ULONG RunsThread;           /* the thread asked about is this processor's current thread */
    ULONG IpiSummary;           /* requests not yet taken by this processor */
    ULONG ApicMode;             /* 2 x2APIC, 1 xAPIC, 0 unknown */
    ULONG Irr0, Isr0, Irr7, Isr7;   /* vectors 0x00-0x1F and 0xE0-0xFF */
    ULONG Irr1, Isr1;           /* vectors 0x20-0x3F */
    ULONG Tpr;
} KEAPCLOST_CPU, *PKEAPCLOST_CPU;

typedef struct _KEAPCLOST_STATE
{
    ULONG Found;
    ULONG State;
    ULONG NextProcessor;
    ULONG KernelApcPending;
    ULONG UserApcPending;
    ULONG KernelApcInProgress;
    ULONG KernelListEmpty;
    ULONG UserListEmpty;
    LONG KernelApcDisable;
    LONG SpecialApcDisable;
    ULONG WaitIrql;
    ULONG ContextSwitches;
    ULONG ApcQueueable;
    ULONG Cpus;
    KEAPCLOST_CPU Cpu[KEAPCLOST_MAX_CPUS];
} KEAPCLOST_STATE, *PKEAPCLOST_STATE;

#endif /* _KMTEST_KEAPCLOST_H_ */
