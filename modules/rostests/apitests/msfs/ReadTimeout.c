/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Mailslot file system: how a read that waits for a message ends.
 *              A read on an empty mailslot waits for the read timeout of the mailslot. Checks that
 *                - it ends with STATUS_IO_TIMEOUT when the time is over, not before,
 *                - a message written meanwhile ends it with the message,
 *                - cancelling it ends it with STATUS_CANCELLED,
 *                - closing the handle of the mailslot ends it with STATUS_CANCELLED and the name of
 *                  the mailslot is free again,
 *                - a read keeps the time limit it was started with when the timeout of the mailslot
 *                  is changed while it waits,
 *              each once and then many times in a row, and with a writer running in another thread,
 *                - a read without a time limit gets the message that is written at about the time
 *                  the read starts,
 *                - the reads of a thread end when the handle is closed under them.
 *              Every read ends exactly once: its event is set and its status block is written once.
 */

#include <apitest.h>
#include <ndk/ntndk.h>

#define SLOT_NAME L"\\\\.\\mailslot\\MsfsReadTimeoutApiTest"
#define FOREVER   MAILSLOT_WAIT_FOREVER
#define ROUNDS    200

typedef struct _PENDING_READ
{
    HANDLE Event;
    IO_STATUS_BLOCK Iosb;
    ULONG Message;
    NTSTATUS Status;
} PENDING_READ, *PPENDING_READ;

static HANDLE
CreateSlot(DWORD TimeoutMs)
{
    HANDLE hSlot = CreateMailslotW(SLOT_NAME, 0, TimeoutMs, NULL);
    ok(hSlot != INVALID_HANDLE_VALUE, "CreateMailslot failed, error %lu\n", GetLastError());
    return hSlot;
}

static HANDLE
OpenClient(void)
{
    HANDLE hClient = CreateFileW(SLOT_NAME, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hClient != INVALID_HANDLE_VALUE, "Opening the client end failed, error %lu\n", GetLastError());
    return hClient;
}

static BOOL
WriteMessage(HANDLE hClient, ULONG Message)
{
    DWORD Written = 0;

    return WriteFile(hClient, &Message, sizeof(Message), &Written, NULL) && Written == sizeof(Message);
}

/* Starts a read; returns the status NtReadFile gave */
static NTSTATUS
StartRead(HANDLE hSlot, PPENDING_READ Read)
{
    ResetEvent(Read->Event);
    Read->Iosb.Status = 0x12345678;
    Read->Iosb.Information = 0x12345678;
    Read->Message = 0;
    Read->Status = NtReadFile(hSlot, Read->Event, NULL, NULL, &Read->Iosb, &Read->Message, sizeof(Read->Message), NULL, NULL);
    return Read->Status;
}

/* Waits for the end of a read that was started; returns its final status, or STATUS_PENDING
   when it has not ended after WaitMs */
static NTSTATUS
FinishRead(PPENDING_READ Read, DWORD WaitMs)
{
    if (Read->Status != STATUS_PENDING)
        return Read->Status;
    if (WaitForSingleObject(Read->Event, WaitMs) != WAIT_OBJECT_0)
        return STATUS_PENDING;
    return Read->Iosb.Status;
}

static void
TestExpire(PPENDING_READ Read)
{
    HANDLE hSlot;
    NTSTATUS Status;
    DWORD Start, Took;

    hSlot = CreateSlot(300);
    if (hSlot == INVALID_HANDLE_VALUE)
        return;

    Start = GetTickCount();
    Status = StartRead(hSlot, Read);
    ok_eq_hex(Status, STATUS_PENDING);
    Status = FinishRead(Read, 10000);
    Took = GetTickCount() - Start;
    ok_eq_hex(Status, STATUS_IO_TIMEOUT);
    ok(Read->Iosb.Information == 0, "Information %lu\n", (ULONG)Read->Iosb.Information);
    ok(Took >= 250 && Took < 5000, "A read with 300 ms to wait ended after %lu ms\n", Took);

    /* Nothing to wait for with a timeout of zero */
    ok(SetMailslotInfo(hSlot, 0), "SetMailslotInfo failed, error %lu\n", GetLastError());
    Status = StartRead(hSlot, Read);
    ok_eq_hex(Status, STATUS_IO_TIMEOUT);

    CloseHandle(hSlot);
}

static void
TestMessage(PPENDING_READ Read, DWORD TimeoutMs)
{
    HANDLE hSlot, hClient;
    NTSTATUS Status;

    hSlot = CreateSlot(TimeoutMs);
    if (hSlot == INVALID_HANDLE_VALUE)
        return;
    hClient = OpenClient();

    Status = StartRead(hSlot, Read);
    ok_eq_hex(Status, STATUS_PENDING);
    ok(FinishRead(Read, 100) == STATUS_PENDING, "The read ended with no message: 0x%08lx\n", Read->Iosb.Status);

    ok(WriteMessage(hClient, 0x50DA0001), "Write failed, error %lu\n", GetLastError());
    Status = FinishRead(Read, 10000);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS)
    {
        ok(Read->Iosb.Information == sizeof(ULONG), "Information %lu\n", (ULONG)Read->Iosb.Information);
        ok(Read->Message == 0x50DA0001, "Message 0x%08lx\n", Read->Message);
    }

    CloseHandle(hClient);
    CloseHandle(hSlot);
}

static void
TestCancel(PPENDING_READ Read, DWORD TimeoutMs)
{
    HANDLE hSlot, hClient;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    hSlot = CreateSlot(TimeoutMs);
    if (hSlot == INVALID_HANDLE_VALUE)
        return;

    Status = StartRead(hSlot, Read);
    ok_eq_hex(Status, STATUS_PENDING);
    Status = NtCancelIoFile(hSlot, &Iosb);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = FinishRead(Read, 10000);
    ok_eq_hex(Status, STATUS_CANCELLED);
    ok(Read->Iosb.Information == 0, "Information %lu\n", (ULONG)Read->Iosb.Information);

    /* The mailslot works on: a message, then a read */
    hClient = OpenClient();
    ok(WriteMessage(hClient, 0x50DA0002), "Write failed, error %lu\n", GetLastError());
    Status = StartRead(hSlot, Read);
    Status = FinishRead(Read, 10000);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS)
        ok(Read->Message == 0x50DA0002, "Message 0x%08lx\n", Read->Message);

    CloseHandle(hClient);
    CloseHandle(hSlot);
}

static void
TestClose(PPENDING_READ Read, DWORD TimeoutMs)
{
    HANDLE hSlot;
    NTSTATUS Status;

    hSlot = CreateSlot(TimeoutMs);
    if (hSlot == INVALID_HANDLE_VALUE)
        return;

    Status = StartRead(hSlot, Read);
    ok_eq_hex(Status, STATUS_PENDING);
    CloseHandle(hSlot);
    Status = FinishRead(Read, 10000);
    ok_eq_hex(Status, STATUS_CANCELLED);
    ok(Read->Iosb.Information == 0, "Information %lu\n", (ULONG)Read->Iosb.Information);

    /* The mailslot is gone with its last handle: the name can be used again */
    hSlot = CreateSlot(TimeoutMs);
    if (hSlot != INVALID_HANDLE_VALUE)
        CloseHandle(hSlot);
}

static void
TestTimeoutChange(PPENDING_READ Read)
{
    HANDLE hSlot, hClient;
    NTSTATUS Status;
    DWORD Start, Took;

    /* Started without a time limit, then the mailslot gets one */
    hSlot = CreateSlot(FOREVER);
    if (hSlot == INVALID_HANDLE_VALUE)
        return;
    hClient = OpenClient();

    Status = StartRead(hSlot, Read);
    ok_eq_hex(Status, STATUS_PENDING);
    ok(SetMailslotInfo(hSlot, 100), "SetMailslotInfo failed, error %lu\n", GetLastError());
    ok(FinishRead(Read, 500) == STATUS_PENDING, "A read without a time limit ended: 0x%08lx\n", Read->Iosb.Status);
    ok(WriteMessage(hClient, 0x50DA0003), "Write failed, error %lu\n", GetLastError());
    Status = FinishRead(Read, 10000);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS)
        ok(Read->Message == 0x50DA0003, "Message 0x%08lx\n", Read->Message);

    /* Started with a time limit, then the mailslot loses it: a message ends the read */
    ok(SetMailslotInfo(hSlot, 20000), "SetMailslotInfo failed, error %lu\n", GetLastError());
    Status = StartRead(hSlot, Read);
    ok_eq_hex(Status, STATUS_PENDING);
    ok(SetMailslotInfo(hSlot, FOREVER), "SetMailslotInfo failed, error %lu\n", GetLastError());
    ok(WriteMessage(hClient, 0x50DA0004), "Write failed, error %lu\n", GetLastError());
    Status = FinishRead(Read, 10000);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (Status == STATUS_SUCCESS)
        ok(Read->Message == 0x50DA0004, "Message 0x%08lx\n", Read->Message);

    /* The same with no message: the read ends when its own time is over */
    ok(SetMailslotInfo(hSlot, 300), "SetMailslotInfo failed, error %lu\n", GetLastError());
    Start = GetTickCount();
    Status = StartRead(hSlot, Read);
    ok_eq_hex(Status, STATUS_PENDING);
    ok(SetMailslotInfo(hSlot, FOREVER), "SetMailslotInfo failed, error %lu\n", GetLastError());
    Status = FinishRead(Read, 10000);
    Took = GetTickCount() - Start;
    ok_eq_hex(Status, STATUS_IO_TIMEOUT);
    ok(Took >= 250 && Took < 5000, "A read with 300 ms to wait ended after %lu ms\n", Took);

    CloseHandle(hClient);
    CloseHandle(hSlot);
}

/* The four ways a waiting read ends, many times in a row on one mailslot each */
static void
TestRounds(PPENDING_READ Read)
{
    HANDLE hSlot, hClient;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    ULONG i, Expired = 0, Cancelled = 0, Closed = 0, Delivered = 0, Recreated = 0;

    hSlot = CreateSlot(1);
    if (hSlot == INVALID_HANDLE_VALUE)
        return;
    for (i = 0; i < ROUNDS; i++)
    {
        StartRead(hSlot, Read);
        if (FinishRead(Read, 10000) == STATUS_IO_TIMEOUT)
            Expired++;
    }
    ok(Expired == ROUNDS, "%lu of %u reads ended with STATUS_IO_TIMEOUT\n", Expired, ROUNDS);

    /* A time limit that is over at about the time the read is cancelled */
    for (i = 0; i < ROUNDS; i++)
    {
        StartRead(hSlot, Read);
        NtCancelIoFile(hSlot, &Iosb);
        Status = FinishRead(Read, 10000);
        if (Status == STATUS_CANCELLED || Status == STATUS_IO_TIMEOUT)
            Cancelled++;
    }
    ok(Cancelled == ROUNDS, "%lu of %u reads ended with STATUS_CANCELLED or STATUS_IO_TIMEOUT\n", Cancelled, ROUNDS);

    /* A time limit that is over at about the time the message comes */
    hClient = OpenClient();
    for (i = 0; i < ROUNDS; i++)
    {
        StartRead(hSlot, Read);
        if (!WriteMessage(hClient, 0x50DB0000 + i))
            break;
        Status = FinishRead(Read, 10000);
        if (Status == STATUS_IO_TIMEOUT)
        {
            /* The message came too late for that read: it is there for the next */
            StartRead(hSlot, Read);
            Status = FinishRead(Read, 10000);
        }
        if (Status == STATUS_SUCCESS && Read->Iosb.Information == sizeof(ULONG) && Read->Message == 0x50DB0000 + i)
            Delivered++;
    }
    ok(Delivered == ROUNDS, "%lu of %u messages were read\n", Delivered, ROUNDS);
    CloseHandle(hClient);
    CloseHandle(hSlot);

    /* A time limit that is over at about the time the handle is closed, and one that is not */
    for (i = 0; i < ROUNDS; i++)
    {
        hSlot = CreateMailslotW(SLOT_NAME, 0, (i & 1) ? 1 : 20000, NULL);
        if (hSlot == INVALID_HANDLE_VALUE)
            continue;
        Recreated++;
        StartRead(hSlot, Read);
        CloseHandle(hSlot);
        Status = FinishRead(Read, 10000);
        if (Status == STATUS_CANCELLED || Status == STATUS_IO_TIMEOUT)
            Closed++;
    }
    ok(Recreated == ROUNDS, "The mailslot was created %lu of %u times\n", Recreated, ROUNDS);
    ok(Closed == ROUNDS, "%lu of %u reads ended with STATUS_CANCELLED or STATUS_IO_TIMEOUT\n", Closed, ROUNDS);
}

static volatile LONG StopWriter;
static ULONG WrittenByThread;

static DWORD WINAPI
WriterThread(PVOID Parameter)
{
    HANDLE hClient = Parameter;

    while (!StopWriter)
    {
        if (!WriteMessage(hClient, 0x50DC0000 + WrittenByThread))
            break;
        WrittenByThread++;
        if ((WrittenByThread & 7) == 0)
            Sleep(1);
    }
    return 0;
}

/* Reads with a short time limit while another thread writes: every message is read once, in order */
static void
TestWriterThread(PPENDING_READ Read)
{
    HANDLE hSlot, hClient, hThread;
    NTSTATUS Status;
    ULONG Received = 0, Other = 0, Timeouts = 0;
    DWORD Start;
    BOOL InOrder = TRUE;

    hSlot = CreateSlot(1);
    if (hSlot == INVALID_HANDLE_VALUE)
        return;
    hClient = OpenClient();

    StopWriter = 0;
    WrittenByThread = 0;
    hThread = CreateThread(NULL, 0, WriterThread, hClient, 0, NULL);
    ok(hThread != NULL, "CreateThread failed, error %lu\n", GetLastError());
    if (hThread == NULL)
    {
        CloseHandle(hClient);
        CloseHandle(hSlot);
        return;
    }

    Start = GetTickCount();
    while (GetTickCount() - Start < 3000 || !StopWriter)
    {
        if (GetTickCount() - Start >= 3000 && !StopWriter)
        {
            StopWriter = 1;
            WaitForSingleObject(hThread, 10000);
        }

        StartRead(hSlot, Read);
        Status = FinishRead(Read, 10000);
        if (Status == STATUS_SUCCESS)
        {
            if (Read->Iosb.Information != sizeof(ULONG) || Read->Message != 0x50DC0000 + Received)
                InOrder = FALSE;
            Received++;
        }
        else if (Status == STATUS_IO_TIMEOUT)
        {
            Timeouts++;
            if (StopWriter)
                break;
        }
        else
        {
            Other++;
            break;
        }
    }
    StopWriter = 1;
    WaitForSingleObject(hThread, 10000);
    CloseHandle(hThread);

    /* What the writer still wrote after the last read above */
    for (;;)
    {
        StartRead(hSlot, Read);
        if (FinishRead(Read, 10000) != STATUS_SUCCESS)
            break;
        if (Read->Message != 0x50DC0000 + Received)
            InOrder = FALSE;
        Received++;
    }

    trace("%lu messages written, %lu read, %lu reads timed out\n", WrittenByThread, Received, Timeouts);
    ok(Other == 0, "A read ended with 0x%08lx\n", Read->Iosb.Status);
    ok(WrittenByThread != 0, "The writer wrote nothing\n");
    ok(Received == WrittenByThread, "%lu messages written, %lu read\n", WrittenByThread, Received);
    ok(InOrder, "The messages were not read in the order they were written\n");

    CloseHandle(hClient);
    CloseHandle(hSlot);
}

static HANDLE WriteOne;

static DWORD WINAPI
SingleWriterThread(PVOID Parameter)
{
    HANDLE hClient = Parameter;
    ULONG i = 0;

    for (;;)
    {
        WaitForSingleObject(WriteOne, INFINITE);
        if (StopWriter)
            break;
        if (!WriteMessage(hClient, 0x50DD0000 + i))
            break;
        i++;
    }
    return 0;
}

/* A read without a time limit that starts at about the time its message is written: the message
   ends the read whichever of the two comes first */
static void
TestMessageMeetsRead(PPENDING_READ Read)
{
    HANDLE hSlot, hClient, hThread;
    NTSTATUS Status;
    ULONG i, Delivered = 0;

    hSlot = CreateSlot(FOREVER);
    if (hSlot == INVALID_HANDLE_VALUE)
        return;
    hClient = OpenClient();

    StopWriter = 0;
    WriteOne = CreateSemaphoreW(NULL, 0, MAXLONG, NULL);
    hThread = CreateThread(NULL, 0, SingleWriterThread, hClient, 0, NULL);
    ok(WriteOne != NULL && hThread != NULL, "No semaphore or no thread, error %lu\n", GetLastError());
    if (WriteOne != NULL && hThread != NULL)
    {
        for (i = 0; i < 10 * ROUNDS; i++)
        {
            ReleaseSemaphore(WriteOne, 1, NULL);
            if ((i & 3) == 1)
                SwitchToThread();
            StartRead(hSlot, Read);
            Status = FinishRead(Read, 5000);
            if (Status != STATUS_SUCCESS || Read->Iosb.Information != sizeof(ULONG) || Read->Message != 0x50DD0000 + i)
                break;
            Delivered++;
        }
        ok(Delivered == 10 * ROUNDS, "%lu of %u messages were read; the last read ended with 0x%08lx, message 0x%08lx\n",
           Delivered, 10 * ROUNDS, FinishRead(Read, 0), Read->Message);
        if (Delivered != 10 * ROUNDS)
            NtCancelIoFile(hSlot, &Read->Iosb);
    }

    StopWriter = 1;
    if (WriteOne != NULL)
        ReleaseSemaphore(WriteOne, 1, NULL);
    if (hThread != NULL)
    {
        WaitForSingleObject(hThread, 10000);
        CloseHandle(hThread);
    }
    if (WriteOne != NULL)
        CloseHandle(WriteOne);
    CloseHandle(hClient);
    CloseHandle(hSlot);
}

typedef struct _READER
{
    HANDLE hSlot;
    HANDLE Event;
    ULONG Messages;
    ULONG Cancelled;
    BOOL Stuck;
    NTSTATUS Last;
} READER, *PREADER;

/* Reads until the handle is no good any more */
static DWORD WINAPI
ReaderThread(PVOID Parameter)
{
    PREADER Reader = Parameter;
    PENDING_READ Read;
    NTSTATUS Status;

    Read.Event = Reader->Event;
    for (;;)
    {
        StartRead(Reader->hSlot, &Read);
        Status = FinishRead(&Read, 10000);
        Reader->Last = Status;
        if (Status == STATUS_SUCCESS)
        {
            Reader->Messages++;
        }
        else if (Status == STATUS_CANCELLED)
        {
            Reader->Cancelled++;
        }
        else
        {
            /* STATUS_PENDING: the read did not end. Anything else is what a closed handle gives */
            Reader->Stuck = (Status == STATUS_PENDING);
            break;
        }
    }
    return 0;
}

/* Creates the mailslot whose handle was closed under a reader before. The name is free when the
   last reference to the closed file object is gone. If the read of the other thread held it, the
   object is deleted by a system worker thread, which can be later than the end of the reader:
   a name that is still in use is tried again for 5 seconds */
static HANDLE
RecreateSlot(PDWORD Error, PULONG Retries)
{
    HANDLE hSlot;
    DWORD Start = GetTickCount();

    for (;;)
    {
        hSlot = CreateMailslotW(SLOT_NAME, 0, FOREVER, NULL);
        if (hSlot != INVALID_HANDLE_VALUE)
            return hSlot;
        *Error = GetLastError();
        if (*Error != ERROR_ALREADY_EXISTS || GetTickCount() - Start >= 5000)
            return INVALID_HANDLE_VALUE;
        (*Retries)++;
        Sleep(1);
    }
}

/* The handle of the mailslot is closed while another thread reads from it without a time limit:
   every read of that thread ends, and the name of the mailslot becomes free again */
static void
TestCloseMeetsRead(void)
{
    HANDLE hSlot, hClient, hThread;
    READER Reader;
    ULONG i, j, Ended = 0, Recreated = 0, Messages = 0, Cancelled = 0, Retries = 0;
    DWORD Error = ERROR_SUCCESS;
    NTSTATUS LastStuck = STATUS_SUCCESS;

    Reader.Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    ok(Reader.Event != NULL, "CreateEvent failed, error %lu\n", GetLastError());
    if (Reader.Event == NULL)
        return;

    for (i = 0; i < ROUNDS; i++)
    {
        hSlot = RecreateSlot(&Error, &Retries);
        if (hSlot == INVALID_HANDLE_VALUE)
        {
            ok(FALSE, "Round %lu: CreateMailslot failed, error %lu\n", i, Error);
            break;
        }
        Recreated++;
        hClient = OpenClient();

        Reader.hSlot = hSlot;
        Reader.Messages = 0;
        Reader.Cancelled = 0;
        Reader.Stuck = FALSE;
        Reader.Last = STATUS_SUCCESS;
        hThread = CreateThread(NULL, 0, ReaderThread, &Reader, 0, NULL);
        if (hThread == NULL)
        {
            CloseHandle(hClient);
            CloseHandle(hSlot);
            continue;
        }

        /* Keep the reader going in and out of its reads, then close under it */
        for (j = 0; j < 8 + (i & 31); j++)
            WriteMessage(hClient, 0x50DE0000 + j);
        CloseHandle(hSlot);

        /* The reader waits 10 seconds for a read of its own, so this is long enough for it to tell */
        if (WaitForSingleObject(hThread, 30000) == WAIT_OBJECT_0 && !Reader.Stuck)
            Ended++;
        else
            LastStuck = Reader.Last;
        CloseHandle(hThread);
        CloseHandle(hClient);
        Messages += Reader.Messages;
        Cancelled += Reader.Cancelled;
    }

    trace("%lu messages read, %lu reads cancelled by the close, %lu waits for the name\n", Messages, Cancelled, Retries);
    ok(Recreated == ROUNDS, "The mailslot was created %lu of %u times\n", Recreated, ROUNDS);
    ok(Ended == Recreated, "The reads ended in %lu of %lu rounds (0x%08lx)\n", Ended, Recreated, LastStuck);
    CloseHandle(Reader.Event);
}

START_TEST(MsfsReadTimeout)
{
    PENDING_READ Read;
    DWORD Start = GetTickCount();

    Read.Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    ok(Read.Event != NULL, "CreateEvent failed, error %lu\n", GetLastError());
    if (Read.Event == NULL)
        return;

    TestExpire(&Read);
    TestMessage(&Read, 20000);
    TestMessage(&Read, FOREVER);
    TestCancel(&Read, 20000);
    TestCancel(&Read, FOREVER);
    TestClose(&Read, 20000);
    TestClose(&Read, FOREVER);
    TestTimeoutChange(&Read);
    TestRounds(&Read);
    TestWriterThread(&Read);
    TestMessageMeetsRead(&Read);
    TestCloseMeetsRead();

    CloseHandle(Read.Event);
    trace("The test took %lu ms\n", GetTickCount() - Start);
}
