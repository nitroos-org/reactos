/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoThreadExitIrp test declarations
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#ifndef _KMTEST_IOTHREADEXITIRP_H_
#define _KMTEST_IOTHREADEXITIRP_H_

/* Forget the last round: the next cleanup of a handle of the test device issues the request */
#define IOCTL_IOTEI_ARM     1
/* What happened since the arm */
#define IOCTL_IOTEI_RESULT  2

/* How long the second device keeps the request before it completes it */
#define IOTEI_HOLD_MS 2000

typedef struct _IOTEI_RESULT
{
    /* the cleanup ran and built the request */
    ULONG Issued;
    /* the thread that ran the cleanup was terminating (the exit of the child's last thread) */
    ULONG CleanupThreadTerminating;
    /* IoCallDriver of the request */
    LONG CallStatus;
    /* the second device completed it */
    ULONG DeviceCompleted;
    /* the request's event was signalled, and the status the request's status block got */
    ULONG EventSignalled;
    LONG IosbStatus;
} IOTEI_RESULT, *PIOTEI_RESULT;

#endif /* _KMTEST_IOTHREADEXITIRP_H_ */
