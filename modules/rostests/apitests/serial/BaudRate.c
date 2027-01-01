/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Serial port driver: which baud rates the set request serves and which it refuses.
 *              A 16550 divides a clock of 115200 by a 16-bit divisor. Checks that
 *                - the rates from 2 to 115200 are set and read back, and bytes are written at 9600 and above,
 *                - a rate above 115200, rate 0 and rate 1 (its divisor does not fit the divisor latch)
 *                  are refused with STATUS_INVALID_PARAMETER and leave the rate of the port as it was,
 *                - the properties of the port offer no rate the set request refuses,
 *                - a queue size request with a short input is completed with an error,
 *                - a longer input queue holds as many bytes as the short one held (the port is put
 *                  into its internal loopback for this; skipped when the port does not loop back).
 *              Uses the first of COM1 to COM4 that opens; passes with no port.
 */

#include <apitest.h>
#include <ndk/ntndk.h>
/* winioctl.h also defines these serial constants (same values); ntddser.h redefines them */
#undef IOCTL_SERIAL_LSRMST_INSERT
#undef SERIAL_LSRMST_LSR_DATA
#undef SERIAL_LSRMST_LSR_NODATA
#undef SERIAL_LSRMST_MST
#undef SERIAL_LSRMST_ESCAPE
#include <ntddser.h>
#include <strsafe.h>

#ifndef SERIAL_MCR_LOOP
#define SERIAL_MCR_LOOP 0x10
#endif

static
NTSTATUS
Control(HANDLE hPort, ULONG Code, PVOID In, ULONG InLength, PVOID Out, ULONG OutLength)
{
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    Status = NtDeviceIoControlFile(hPort, NULL, NULL, NULL, &Iosb, Code, In, InLength, Out, OutLength);
    if (Status == STATUS_PENDING)
    {
        NtWaitForSingleObject(hPort, FALSE, NULL);
        Status = Iosb.Status;
    }
    return Status;
}

static
NTSTATUS
SetRate(HANDLE hPort, ULONG Rate)
{
    SERIAL_BAUD_RATE BaudRate;

    BaudRate.BaudRate = Rate;
    return Control(hPort, IOCTL_SERIAL_SET_BAUD_RATE, &BaudRate, sizeof(BaudRate), NULL, 0);
}

static
ULONG
GetRate(HANDLE hPort)
{
    SERIAL_BAUD_RATE BaudRate;
    NTSTATUS Status;

    BaudRate.BaudRate = 0;
    Status = Control(hPort, IOCTL_SERIAL_GET_BAUD_RATE, NULL, 0, &BaudRate, sizeof(BaudRate));
    ok_eq_hex(Status, STATUS_SUCCESS);
    return BaudRate.BaudRate;
}

static
ULONG
InputCount(HANDLE hPort)
{
    SERIAL_STATUS SerialStatus;
    NTSTATUS Status;

    RtlZeroMemory(&SerialStatus, sizeof(SerialStatus));
    Status = Control(hPort, IOCTL_SERIAL_GET_COMMSTATUS, NULL, 0, &SerialStatus, sizeof(SerialStatus));
    ok_eq_hex(Status, STATUS_SUCCESS);
    return SerialStatus.AmountInInQueue;
}

/* Writes Count bytes and waits until the port has received them through its loopback */
static
BOOL
LoopBytes(HANDLE hPort, ULONG Count)
{
    static const CHAR Bytes[] = "0123456789";
    DWORD Written = 0;
    ULONG i;

    if (!WriteFile(hPort, Bytes, Count, &Written, NULL) || Written != Count)
        return FALSE;
    for (i = 0; i < 100; i++)
    {
        if (InputCount(hPort) == Count)
            return TRUE;
        Sleep(20);
    }
    return FALSE;
}

static
void
TestServedRate(HANDLE hPort, ULONG Rate, ULONG Expected, BOOL Write)
{
    CHAR Line[64];
    DWORD Length, Written = 0;
    NTSTATUS Status;
    ULONG Now;

    Status = SetRate(hPort, Rate);
    ok(Status == STATUS_SUCCESS, "Rate %lu: status 0x%08lx\n", Rate, Status);
    Now = GetRate(hPort);
    ok(Now == Expected, "Rate %lu: the port reports %lu, expected %lu\n", Rate, Now, Expected);

    /* Not at the slow rates: on a real port the line would take minutes */
    if (!Write)
        return;

    Length = sprintf(Line, "serial_apitest at %lu baud\r\n", Rate);
    ok(WriteFile(hPort, Line, Length, &Written, NULL), "Rate %lu: write failed, error %lu\n", Rate, GetLastError());
    ok(Written == Length, "Rate %lu: %lu of %lu bytes written\n", Rate, Written, Length);
}

static
void
TestRefusedRate(HANDLE hPort, ULONG Rate, ULONG Kept)
{
    NTSTATUS Status;
    ULONG Now;

    Status = SetRate(hPort, Rate);
    ok(Status == STATUS_INVALID_PARAMETER, "Rate %lu: status 0x%08lx\n", Rate, Status);
    Now = GetRate(hPort);
    ok(Now == Kept, "Rate %lu was refused and the port reports %lu, expected %lu\n", Rate, Now, Kept);
}

static
void
TestQueueSize(HANDLE hPort)
{
    SERIAL_QUEUE_SIZE QueueSize;
    SERIAL_TIMEOUTS Timeouts, OldTimeouts;
    ULONG Short = 64, Mcr = 0, Purge = SERIAL_PURGE_RXCLEAR, Loop;
    CHAR Discard[16];
    DWORD Read = 0;
    NTSTATUS Status;

    /* Half a structure: an error, and the request comes back */
    Status = Control(hPort, IOCTL_SERIAL_SET_QUEUE_SIZE, &Short, sizeof(Short), NULL, 0);
    ok_eq_hex(Status, STATUS_BUFFER_TOO_SMALL);

    Status = Control(hPort, IOCTL_SERIAL_GET_MODEM_CONTROL, NULL, 0, &Mcr, sizeof(Mcr));
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = Control(hPort, IOCTL_SERIAL_GET_TIMEOUTS, NULL, 0, &OldTimeouts, sizeof(OldTimeouts));
    ok_eq_hex(Status, STATUS_SUCCESS);

    /* A read returns what the queue holds and does not wait */
    RtlZeroMemory(&Timeouts, sizeof(Timeouts));
    Timeouts.ReadIntervalTimeout = MAXULONG;
    Status = Control(hPort, IOCTL_SERIAL_SET_TIMEOUTS, &Timeouts, sizeof(Timeouts), NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);

    Loop = Mcr | SERIAL_MCR_LOOP;
    Status = Control(hPort, IOCTL_SERIAL_SET_MODEM_CONTROL, &Loop, sizeof(Loop), NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Control(hPort, IOCTL_SERIAL_PURGE, &Purge, sizeof(Purge), NULL, 0);

    if (!LoopBytes(hPort, 10))
    {
        skip("The port does not receive what it sends in loopback (%lu bytes in the queue)\n", InputCount(hPort));
    }
    else
    {
        /* Take the ten bytes out, put ten more in: in a queue of 16 they now wrap around its end */
        ok(ReadFile(hPort, Discard, 10, &Read, NULL), "Read failed, error %lu\n", GetLastError());
        ok(Read == 10, "Read %lu bytes\n", Read);
        ok(InputCount(hPort) == 0, "%lu bytes in the queue after the read\n", InputCount(hPort));

        ok(LoopBytes(hPort, 10), "%lu bytes in the queue, expected 10\n", InputCount(hPort));

        QueueSize.InSize = 64;
        QueueSize.OutSize = 64;
        Status = Control(hPort, IOCTL_SERIAL_SET_QUEUE_SIZE, &QueueSize, sizeof(QueueSize), NULL, 0);
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok(InputCount(hPort) == 10, "%lu bytes in the longer queue, expected the 10 of the short one\n", InputCount(hPort));

        Read = 0;
        ok(ReadFile(hPort, Discard, sizeof(Discard), &Read, NULL), "Read failed, error %lu\n", GetLastError());
        ok(Read == 10, "Read %lu bytes from the longer queue\n", Read);
    }

    Control(hPort, IOCTL_SERIAL_PURGE, &Purge, sizeof(Purge), NULL, 0);
    Status = Control(hPort, IOCTL_SERIAL_SET_MODEM_CONTROL, &Mcr, sizeof(Mcr), NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = Control(hPort, IOCTL_SERIAL_SET_TIMEOUTS, &OldTimeouts, sizeof(OldTimeouts), NULL, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

START_TEST(SerialBaudRate)
{
    static const ULONG Served[] = { 2, 300, 1200, 2400, 9600, 19200, 38400, 57600, 115200 };
    static const ULONG Refused[] = { 115201, 128000, 230400, 460800, 921600, 0x0FFFFFFF, 0x10000000,
                                     0x10000001, 0x80000000, 0xFFFFFFFF, 0, 1 };
    SERIAL_COMMPROP Properties;
    HANDLE hPort = INVALID_HANDLE_VALUE;
    WCHAR Path[16];
    ULONG i, Original;
    NTSTATUS Status;

    for (i = 1; i <= 4 && hPort == INVALID_HANDLE_VALUE; i++)
    {
        StringCbPrintfW(Path, sizeof(Path), L"\\\\.\\COM%lu", i);
        hPort = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    }
    if (hPort == INVALID_HANDLE_VALUE)
    {
        skip("None of COM1 to COM4 opens (error %lu)\n", GetLastError());
        return;
    }
    trace("Testing %ls\n", Path + 4);

    Original = GetRate(hPort);

    for (i = 0; i < RTL_NUMBER_OF(Served); i++)
        TestServedRate(hPort, Served[i], Served[i], Served[i] >= 9600);

    /* Between two rates of the divisor: the port gets the next one above and says so */
    TestServedRate(hPort, 56000, 57600, FALSE);
    TestServedRate(hPort, 115200, 115200, TRUE);

    for (i = 0; i < RTL_NUMBER_OF(Refused); i++)
        TestRefusedRate(hPort, Refused[i], 115200);

    TestServedRate(hPort, 9600, 9600, TRUE);

    RtlZeroMemory(&Properties, sizeof(Properties));
    Status = Control(hPort, IOCTL_SERIAL_GET_PROPERTIES, NULL, 0, &Properties, sizeof(Properties));
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok(!(Properties.SettableBaud & SERIAL_BAUD_128K), "The port offers 128000 baud (SettableBaud 0x%lx)\n", Properties.SettableBaud);

    TestQueueSize(hPort);

    Status = SetRate(hPort, Original);
    ok(Status == STATUS_SUCCESS, "Rate %lu (the one found) is refused: 0x%08lx\n", Original, Status);

    CloseHandle(hPort);
}
