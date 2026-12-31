/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for many beep requests at the same time, and on several handles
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

static HANDLE OpenBeep(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(DD_BEEP_DEVICE_NAME_U);
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Device;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Device, FILE_READ_DATA | FILE_WRITE_DATA, &ObjectAttributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
    return NT_SUCCESS(Status) ? Device : NULL;
}

static LONG StopThread;

/* requests on own handles, which are cancelled or closed at once */
static DWORD WINAPI OtherHandleThread(LPVOID Context)
{
    BEEP_SET_PARAMETERS Parameters = { 0, 0 };
    static IO_STATUS_BLOCK ThreadIosb[2][16];
    PIO_STATUS_BLOCK Iosb = ThreadIosb[PtrToUlong(Context)];
    IO_STATUS_BLOCK CancelIosb;
    ULONG i, Failures = 0;
    HANDLE Device;

    while (!StopThread)
    {
        Device = OpenBeep();
        if (!Device)
            return Failures + 1;

        for (i = 0; i < RTL_NUMBER_OF(ThreadIosb[0]); i++)
        {
            if (NtDeviceIoControlFile(Device, NULL, NULL, NULL, &Iosb[i], IOCTL_BEEP_SET, &Parameters,
                                      sizeof(Parameters), NULL, 0) != STATUS_PENDING)
                Failures++;
        }

        if (Context)
            NtCancelIoFile(Device, &CancelIosb);
        NtClose(Device);
    }

    return Failures;
}

/* Every request is completed one time. Another handle does not cancel it. */
static VOID TestHandles(BOOL Cancel)
{
    BEEP_SET_PARAMETERS Parameters = { 0, 0 };
    static IO_STATUS_BLOCK Iosb[64];
    static ULONG Completions[64];
    ULONG Round, i, Count, Wrong = 0, NotPending = 0, Cancelled = 0, Missing = 0;
    IO_STATUS_BLOCK CancelIosb;
    OVERLAPPED *Overlapped;
    HANDLE Device, Port, Threads[2];
    ULONG_PTR Key;
    DWORD Bytes, Failures;

    Device = OpenBeep();
    ok(Device != NULL, "No second handle\n");
    Port = CreateIoCompletionPort(Device, NULL, 1, 0);
    ok(Port != NULL, "Error %lu\n", GetLastError());
    if (!Device || !Port)
        return;

    StopThread = 0;
    for (i = 0; i < RTL_NUMBER_OF(Threads); i++)
        Threads[i] = CreateThread(NULL, 0, OtherHandleThread, UlongToPtr(i), 0, NULL);

    for (Round = 0; Round < 100; Round++)
    {
        ZeroMemory(Completions, sizeof(Completions));
        for (i = 0; i < RTL_NUMBER_OF(Iosb); i++)
        {
            if (NtDeviceIoControlFile(Device, NULL, NULL, &Iosb[i], &Iosb[i], IOCTL_BEEP_SET, &Parameters,
                                      sizeof(Parameters), NULL, 0) != STATUS_PENDING)
                NotPending++;
        }
        if (Cancel)
            NtCancelIoFile(Device, &CancelIosb);

        for (Count = 0; Count < RTL_NUMBER_OF(Iosb); Count++)
        {
            Overlapped = NULL;
            GetQueuedCompletionStatus(Port, &Bytes, &Key, &Overlapped, 10000);
            if (!Overlapped)
            {
                Missing++;
                break;
            }
            i = (ULONG)((PIO_STATUS_BLOCK)Overlapped - Iosb);
            if (i >= RTL_NUMBER_OF(Iosb) || Completions[i]++)
                Wrong++;
            else if (Iosb[i].Status == STATUS_CANCELLED)
                Cancelled++;
        }
    }

    InterlockedExchange(&StopThread, 1);
    for (i = 0; i < RTL_NUMBER_OF(Threads); i++)
    {
        Failures = MAXDWORD;
        ok(WaitForSingleObject(Threads[i], 30000) == WAIT_OBJECT_0, "Thread %lu does not end\n", i);
        GetExitCodeThread(Threads[i], &Failures);
        ok(Failures == 0, "Thread %lu: %lu failures\n", i, Failures);
        CloseHandle(Threads[i]);
    }

    /* nothing is completed a second time */
    Overlapped = NULL;
    ok(!GetQueuedCompletionStatus(Port, &Bytes, &Key, &Overlapped, 100) && !Overlapped, "One more completion\n");
    ok(NotPending == 0, "%lu requests were not queued\n", NotPending);
    ok(Missing == 0, "Requests are missing in %lu rounds\n", Missing);
    ok(Wrong == 0, "%lu wrong completions\n", Wrong);
    if (!Cancel)
        ok(Cancelled == 0, "%lu requests were cancelled by another handle\n", Cancelled);
    else
        trace("%lu requests were cancelled\n", Cancelled);

    CloseHandle(Port);
    NtClose(Device);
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

    TestHandles(FALSE);
    TestHandles(TRUE);
}
