/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for many beep requests at the same time
 */

#include "precomp.h"

#include <ntddbeep.h>

#define THREAD_COUNT    4
#define REQUEST_COUNT   256

static HANDLE BeepDevice;

static NTSTATUS SetBeep(HANDLE Event, PIO_STATUS_BLOCK Iosb, ULONG Frequency, ULONG Duration)
{
    BEEP_SET_PARAMETERS Parameters = { Frequency, Duration };

    return NtDeviceIoControlFile(BeepDevice, Event, NULL, NULL, Iosb, IOCTL_BEEP_SET,
                                 &Parameters, sizeof(Parameters), NULL, 0);
}

static DWORD WINAPI RequestThread(LPVOID Context)
{
    IO_STATUS_BLOCK Iosb[REQUEST_COUNT];
    HANDLE Events[REQUEST_COUNT];
    NTSTATUS Status;
    LONG Failures = 0;
    ULONG i;

    for (i = 0; i < REQUEST_COUNT; i++)
    {
        Iosb[i].Status = STATUS_PENDING;
        Events[i] = CreateEventW(NULL, TRUE, FALSE, NULL);
    }

    for (i = 0; i < REQUEST_COUNT; i++)
    {
        /* Frequency 0 stops the sound, nothing is heard. The result comes from the
         * HAL and is not tested, every request has to be completed */
        Status = SetBeep(Events[i], &Iosb[i], 0, 0);
        if (Status != STATUS_PENDING)
            Failures++;
    }

    for (i = 0; i < REQUEST_COUNT; i++)
    {
        if (WaitForSingleObject(Events[i], 10000) != WAIT_OBJECT_0 || Iosb[i].Status == STATUS_PENDING)
            Failures++;
        CloseHandle(Events[i]);
    }

    return Failures;
}

START_TEST(BeepRequests)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(DD_BEEP_DEVICE_NAME_U);
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE Threads[THREAD_COUNT];
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    DWORD Failures;
    ULONG i;

    /* without FILE_SYNCHRONOUS_IO_*: the requests of all threads are in the queue of the device */
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&BeepDevice, FILE_READ_DATA | FILE_WRITE_DATA, &ObjectAttributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
    if (!NT_SUCCESS(Status))
    {
        skip("No beep device, status %lx\n", Status);
        return;
    }

    for (i = 0; i < THREAD_COUNT; i++)
    {
        Threads[i] = CreateThread(NULL, 0, RequestThread, NULL, 0, NULL);
        ok(Threads[i] != NULL, "Error %lu\n", GetLastError());
    }

    for (i = 0; i < THREAD_COUNT; i++)
    {
        Failures = MAXDWORD;
        ok(WaitForSingleObject(Threads[i], 30000) == WAIT_OBJECT_0, "Thread %lu does not end\n", i);
        GetExitCodeThread(Threads[i], &Failures);
        ok(Failures == 0, "Thread %lu: %lu requests were not queued or not completed\n", i, Failures);
        CloseHandle(Threads[i]);
    }

    NtClose(BeepDevice);
}
