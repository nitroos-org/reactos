/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The text screen device keeps every request inside its screen buffer
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Without an argument the screen stays off and only the checks that do not touch it are made. With the argument
 * "screen" the text screen is switched on: a graphical session loses its picture.
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <winioctl.h>
#include <wincon.h>
#include <blue/ntddblue.h>

static HANDLE Screen;
static ULONG Columns, Rows, Cells;

static
NTSTATUS
OpenScreen(ACCESS_MASK Access, PHANDLE Handle)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\BlueScreen");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtOpenFile(Handle, Access, &Attributes, &Iosb, 0, 0);
}

/* The driver completes every request before it returns */
static
NTSTATUS
Control(ULONG Code, PVOID In, ULONG InLength, PVOID Out, ULONG OutLength, PULONG_PTR Information)
{
    IO_STATUS_BLOCK Iosb = { { 0 } };
    NTSTATUS Status;

    Status = NtDeviceIoControlFile(Screen, NULL, NULL, NULL, &Iosb, Code, In, InLength, Out, OutLength);
    if (Information)
        *Information = Iosb.Information;
    return Status;
}

static
NTSTATUS
Write(PVOID Buffer, ULONG Length)
{
    LARGE_INTEGER Offset = { { 0 } };
    IO_STATUS_BLOCK Iosb;

    return NtWriteFile(Screen, NULL, NULL, NULL, &Iosb, Buffer, Length, &Offset, NULL);
}

static
void
SetMode(ULONG Mode)
{
    CONSOLE_MODE ConsoleMode = { Mode };
    NTSTATUS Status = Control(IOCTL_CONSOLE_SET_MODE, &ConsoleMode, sizeof(ConsoleMode), NULL, 0, NULL);

    ok(Status == STATUS_SUCCESS, "Mode %lu: 0x%lx\n", Mode, Status);
}

static
NTSTATUS
SetCursor(SHORT X, SHORT Y)
{
    CONSOLE_SCREEN_BUFFER_INFO Info;

    ZeroMemory(&Info, sizeof(Info));
    Info.dwCursorPosition.X = X;
    Info.dwCursorPosition.Y = Y;
    Info.wAttributes = 0x17;
    return Control(IOCTL_CONSOLE_SET_SCREEN_BUFFER_INFO, &Info, sizeof(Info), NULL, 0, NULL);
}

static
void
CheckCursor(SHORT X, SHORT Y, PCSTR What)
{
    CONSOLE_SCREEN_BUFFER_INFO Info;
    NTSTATUS Status = Control(IOCTL_CONSOLE_GET_SCREEN_BUFFER_INFO, NULL, 0, &Info, sizeof(Info), NULL);

    ok(Status == STATUS_SUCCESS, "%s: 0x%lx\n", What, Status);
    ok(Info.dwCursorPosition.X == X && Info.dwCursorPosition.Y == Y, "%s: cursor %d,%d, expected %d,%d\n", What,
       Info.dwCursorPosition.X, Info.dwCursorPosition.Y, X, Y);
}

/* Reads the screen as pairs of character and attribute */
/* FALSE if the display adapter stayed in a graphics mode: the text window is not readable then */
static BOOL TextVisible;

static
void
ReadScreen(PUCHAR Pairs, PCSTR What)
{
    PUCHAR Chars = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Cells + 64);
    PUSHORT Attributes = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (Cells + 64) * sizeof(USHORT));
    OUTPUT_CHARACTER Char;
    OUTPUT_ATTRIBUTE Attribute;
    ULONG_PTR Information;
    NTSTATUS Status;
    ULONG i;

    /* The buffers are longer than the screen */
    ZeroMemory(&Char, sizeof(Char));
    Status = Control(IOCTL_CONSOLE_READ_OUTPUT_CHARACTER, &Char, sizeof(Char), Chars, Cells + 64, &Information);
    ok(Status == STATUS_SUCCESS && Information == Cells, "%s: 0x%lx, %Iu characters\n", What, Status, Information);
    ZeroMemory(&Attribute, sizeof(Attribute));
    Status = Control(IOCTL_CONSOLE_READ_OUTPUT_ATTRIBUTE, &Attribute, sizeof(Attribute),
                     Attributes, (Cells + 64) * sizeof(USHORT), &Information);
    ok(Status == STATUS_SUCCESS && Information == Cells * sizeof(USHORT), "%s: 0x%lx, %Iu bytes of attributes\n",
       What, Status, Information);
    for (i = 0; i < Cells; i++)
    {
        Pairs[i * 2] = Chars[i];
        Pairs[i * 2 + 1] = (UCHAR)Attributes[i];
    }
    HeapFree(GetProcessHeap(), 0, Chars);
    HeapFree(GetProcessHeap(), 0, Attributes);
}

/* FALSE if the graphics driver took the adapter back to its mode: what is written to a cell cannot be read then */
static
BOOL
ScreenKeepsText(void)
{
    static const UCHAR Characters[] = { 'Z', '7' };
    OUTPUT_CHARACTER Char;
    UCHAR Read;
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Characters); i++)
    {
        ZeroMemory(&Char, sizeof(Char));
        Char.cCharacter = Characters[i];
        Char.nLength = 1;
        Control(IOCTL_CONSOLE_FILL_OUTPUT_CHARACTER, &Char, sizeof(Char), &Char, sizeof(Char), NULL);
        ZeroMemory(&Char, sizeof(Char));
        Read = 0;
        Control(IOCTL_CONSOLE_READ_OUTPUT_CHARACTER, &Char, sizeof(Char), &Read, sizeof(Read), NULL);
        if (Read != Characters[i])
            return FALSE;
    }
    return TRUE;
}

/* Checks the contents of the screen, as long as the adapter is in text mode */
#define text_ok(Condition, Text) \
    do { \
        if (TextVisible) \
        { \
            BOOL Good_ = (Condition); \
            if (!Good_ && !ScreenKeepsText()) \
            { \
                TextVisible = FALSE; \
                skip("The adapter left text mode, the contents of the screen are not checked any more\n"); \
            } \
            else \
            { \
                ok(Good_, Text); \
            } \
        } \
    } while (0)

static
void
TestQueries(void)
{
    static const struct { ULONG Code, Size; PCSTR Name; } Queries[] =
    {
        { IOCTL_CONSOLE_GET_SCREEN_BUFFER_INFO, sizeof(CONSOLE_SCREEN_BUFFER_INFO), "screen buffer" },
        { IOCTL_CONSOLE_GET_CURSOR_INFO, sizeof(CONSOLE_CURSOR_INFO), "cursor" },
        { IOCTL_CONSOLE_GET_MODE, sizeof(CONSOLE_MODE), "mode" },
    };
    UCHAR Buffer[64], Filled[64];
    ULONG_PTR Information;
    NTSTATUS Status;
    ULONG i;

    FillMemory(Filled, sizeof(Filled), 0xcc);
    for (i = 0; i < RTL_NUMBER_OF(Queries); i++)
    {
        FillMemory(Buffer, sizeof(Buffer), 0xcc);
        Status = Control(Queries[i].Code, NULL, 0, Buffer, Queries[i].Size - 1, NULL);
        ok(Status == STATUS_INVALID_PARAMETER, "%s, one byte short: 0x%lx\n", Queries[i].Name, Status);
        ok(!memcmp(Buffer, Filled, sizeof(Buffer)), "%s, one byte short: written\n", Queries[i].Name);

        Status = Control(Queries[i].Code, NULL, 0, Buffer, Queries[i].Size, &Information);
        ok(Status == STATUS_SUCCESS && Information == Queries[i].Size, "%s: 0x%lx, %Iu bytes\n",
           Queries[i].Name, Status, Information);
        ok(!memcmp(Buffer + Queries[i].Size, Filled, sizeof(Buffer) - Queries[i].Size), "%s: too much written\n",
           Queries[i].Name);
    }

    /* The screen is off: a write is accepted and goes nowhere */
    Status = Write(Buffer, sizeof(Buffer));
    ok(Status == STATUS_SUCCESS, "Write to the disabled screen: 0x%lx\n", Status);
    Status = Write(Buffer, 0);
    ok(Status == STATUS_SUCCESS, "Empty write: 0x%lx\n", Status);
}

static
void
TestRawWrite(void)
{
    ULONG Long = Cells * 4 + 4096, i;
    PUCHAR Data = HeapAlloc(GetProcessHeap(), 0, Long);
    PUCHAR Before = HeapAlloc(GetProcessHeap(), 0, Cells * 2);
    PUCHAR After = HeapAlloc(GetProcessHeap(), 0, Cells * 2);
    NTSTATUS Status;

    for (i = 0; i < Long; i++)
        Data[i] = (UCHAR)((i & 1) ? (i / 2) % 0x7f + 1 : (i / 2) % 95 + ' ');
    SetMode(0);

    /* Within the screen */
    ok(SetCursor(0, 0) == STATUS_SUCCESS, "Cursor\n");
    Status = Write(Data, 40);
    ok(Status == STATUS_SUCCESS, "Short write: 0x%lx\n", Status);
    CheckCursor(20, 0, "Short write");
    ReadScreen(Before, "Short write");
    TextVisible = !memcmp(Before, Data, 40);
    if (!TextVisible)
        skip("The adapter is not in text mode, the contents of the screen are not checked\n");

    /* Longer than the screen, from its middle */
    ok(SetCursor(10, 1) == STATUS_SUCCESS, "Cursor\n");
    Status = Write(Data, Long);
    ok(Status == STATUS_SUCCESS, "Long write: 0x%lx\n", Status);
    CheckCursor(0, (SHORT)(Rows - 1), "Long write");
    ReadScreen(After, "Long write");
    i = (Columns + 10) * 2;
    text_ok(!memcmp(After, Before, i), "Long write: the cells before the cursor changed\n");
    text_ok(!memcmp(After + i, Data, Cells * 2 - i), "Long write: the text is not on the screen\n");

    /* From the last cell: one cell fits */
    ok(SetCursor((SHORT)(Columns - 1), (SHORT)(Rows - 1)) == STATUS_SUCCESS, "Cursor\n");
    Status = Write(Data, Long);
    ok(Status == STATUS_SUCCESS, "Write from the last cell: 0x%lx\n", Status);
    ReadScreen(Before, "Write from the last cell");
    text_ok(!memcmp(Before, After, Cells * 2 - 2), "Write from the last cell: other cells changed\n");
    text_ok(!memcmp(Before + Cells * 2 - 2, Data, 2), "Write from the last cell: not on the screen\n");

    /* Processed: the text scrolls */
    SetMode(ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT);
    ok(SetCursor(0, 0) == STATUS_SUCCESS, "Cursor\n");
    FillMemory(Data, Long, 'x');
    Status = Write(Data, Long);
    ok(Status == STATUS_SUCCESS, "Long processed write: 0x%lx\n", Status);
    CheckCursor((SHORT)(Long % Columns), (SHORT)(Rows - 1), "Long processed write");
    FillMemory(Data, 4096, '\t');
    Status = Write(Data, 4096);
    ok(Status == STATUS_SUCCESS, "Tabs: 0x%lx\n", Status);
    FillMemory(Data, 4096, '\b');
    Status = Write(Data, 4096);
    ok(Status == STATUS_SUCCESS, "Backspaces: 0x%lx\n", Status);

    HeapFree(GetProcessHeap(), 0, Data);
    HeapFree(GetProcessHeap(), 0, Before);
    HeapFree(GetProcessHeap(), 0, After);
}

static
void
TestRequests(void)
{
    ULONG Long = sizeof(COORD) + (Cells + 64) * sizeof(USHORT), i;
    PUCHAR Data = HeapAlloc(GetProcessHeap(), 0, Long);
    PUCHAR Before = HeapAlloc(GetProcessHeap(), 0, Cells * 2);
    PUCHAR After = HeapAlloc(GetProcessHeap(), 0, Cells * 2);
    PCONSOLE_DRAW Draw = (PCONSOLE_DRAW)Data;
    CONSOLE_CURSOR_INFO CursorInfo;
    OUTPUT_CHARACTER Char;
    OUTPUT_ATTRIBUTE Attribute;
    ULONG_PTR Information;
    COORD Last;
    NTSTATUS Status;

    Last.X = (SHORT)(Columns - 1);
    Last.Y = (SHORT)(Rows - 1);

    /* Counts past the end of the screen */
    Char.cCharacter = 'a';
    Char.nLength = MAXULONG;
    Char.dwCoord.X = 0;
    Char.dwCoord.Y = 1;
    Char.dwTransfered = 0;
    Status = Control(IOCTL_CONSOLE_FILL_OUTPUT_CHARACTER, &Char, sizeof(Char), &Char, sizeof(Char), NULL);
    ok(Status == STATUS_SUCCESS && Char.dwTransfered == Cells - Columns, "Fill characters: 0x%lx, %lu\n",
       Status, Char.dwTransfered);
    Attribute.wAttribute = 0x2f;
    Attribute.nLength = MAXULONG;
    Attribute.dwCoord = Last;
    Attribute.dwTransfered = 0;
    Status = Control(IOCTL_CONSOLE_FILL_OUTPUT_ATTRIBUTE, &Attribute, sizeof(Attribute), &Attribute, sizeof(Attribute), NULL);
    ok(Status == STATUS_SUCCESS && Attribute.dwTransfered == 1, "Fill attributes: 0x%lx, %lu\n",
       Status, Attribute.dwTransfered);

    FillMemory(Data, Long, 'b');
    *(PCOORD)Data = Last;
    Status = Control(IOCTL_CONSOLE_WRITE_OUTPUT_CHARACTER, NULL, 0, Data, Long, &Information);
    ok(Status == STATUS_SUCCESS && Information == 1, "Write characters: 0x%lx, %Iu\n", Status, Information);
    Status = Control(IOCTL_CONSOLE_WRITE_OUTPUT_ATTRIBUTE, NULL, 0, Data, Long, &Information);
    ok(Status == STATUS_SUCCESS && Information == sizeof(USHORT), "Write attributes: 0x%lx, %Iu\n", Status, Information);

    /* Positions outside of the screen */
    ReadScreen(Before, "Positions");
    for (i = 0; i < 4; i++)
    {
        COORD Outside;

        Outside.X = (SHORT)(i == 0 ? Columns : i == 1 ? -1 : 0);
        Outside.Y = (SHORT)(i == 2 ? Rows : i == 3 ? -1 : 0);
        Status = SetCursor(Outside.X, Outside.Y);
        ok(Status == STATUS_INVALID_PARAMETER, "Cursor %d,%d: 0x%lx\n", Outside.X, Outside.Y, Status);
        Char.nLength = 1;
        Char.dwCoord = Outside;
        Status = Control(IOCTL_CONSOLE_FILL_OUTPUT_CHARACTER, &Char, sizeof(Char), &Char, sizeof(Char), NULL);
        ok(Status == STATUS_SUCCESS && Char.dwTransfered == 0, "Fill at %d,%d: 0x%lx, %lu\n",
           Outside.X, Outside.Y, Status, Char.dwTransfered);
        *(PCOORD)Data = Outside;
        Status = Control(IOCTL_CONSOLE_WRITE_OUTPUT_CHARACTER, NULL, 0, Data, Long, &Information);
        ok(Status == STATUS_SUCCESS && Information == 0, "Write at %d,%d: 0x%lx, %Iu\n",
           Outside.X, Outside.Y, Status, Information);
    }

    /* Rectangles that do not fit in the screen, or in the data */
    ZeroMemory(Draw, sizeof(*Draw));
    Draw->X = 1;
    Draw->SizeX = (USHORT)Columns;
    Draw->SizeY = 1;
    Status = Control(IOCTL_CONSOLE_DRAW, NULL, 0, Data, Long, NULL);
    ok(Status == STATUS_SUCCESS, "Draw past the last column: 0x%lx\n", Status);
    Draw->X = 0;
    Draw->Y = (USHORT)(Rows - 1);
    Draw->SizeY = 2;
    Status = Control(IOCTL_CONSOLE_DRAW, NULL, 0, Data, Long, NULL);
    ok(Status == STATUS_SUCCESS, "Draw past the last row: 0x%lx\n", Status);
    Draw->Y = 0;
    Draw->SizeX = Draw->SizeY = MAXUSHORT;
    Status = Control(IOCTL_CONSOLE_DRAW, NULL, 0, Data, Long, NULL);
    ok(Status == STATUS_INVALID_BUFFER_SIZE, "Draw without the data: 0x%lx\n", Status);
    ReadScreen(After, "Rectangles");
    text_ok(!memcmp(Before, After, Cells * 2), "A request outside of the screen changed it\n");
    Draw->SizeX = 2;
    Draw->SizeY = 1;
    Draw->CursorX = Draw->CursorY = MAXUSHORT;
    Status = Control(IOCTL_CONSOLE_DRAW, NULL, 0, Data, Long, NULL);
    ok(Status == STATUS_SUCCESS, "Draw: 0x%lx\n", Status);
    CheckCursor(Last.X, Last.Y, "Draw");
    ReadScreen(After, "Draw");
    text_ok(!memcmp(After, "bbbb", 4) && !memcmp(After + 4, Before + 4, Cells * 2 - 4), "Draw: wrong cells\n");

    CursorInfo.dwSize = MAXULONG;
    CursorInfo.bVisible = TRUE;
    Status = Control(IOCTL_CONSOLE_SET_CURSOR_INFO, &CursorInfo, sizeof(CursorInfo), NULL, 0, NULL);
    ok(Status == STATUS_SUCCESS, "Set cursor: 0x%lx\n", Status);
    Status = Control(IOCTL_CONSOLE_GET_CURSOR_INFO, NULL, 0, &CursorInfo, sizeof(CursorInfo), NULL);
    ok(Status == STATUS_SUCCESS && CursorInfo.dwSize <= 100, "Cursor: 0x%lx, size %lu\n", Status, CursorInfo.dwSize);

    HeapFree(GetProcessHeap(), 0, Data);
    HeapFree(GetProcessHeap(), 0, Before);
    HeapFree(GetProcessHeap(), 0, After);
}

static volatile LONG StopWriter;
static ULONG Writes, Failures;

static
DWORD
WINAPI
WriterThread(PVOID Parameter)
{
    static UCHAR Data[16384];

    while (!StopWriter)
    {
        if (Write(Data, sizeof(Data)) != STATUS_SUCCESS)
            Failures++;
        Writes++;
    }
    return 0;
}

/* The buffers are replaced while another thread writes */
static
void
TestResetWhileWriting(void)
{
    CONSOLE_MODE RawMode = { 0 };
    ULONG Enable = TRUE, i;
    NTSTATUS Status;
    HANDLE Thread;

    Thread = CreateThread(NULL, 0, WriterThread, NULL, 0, NULL);
    ok(Thread != NULL, "No thread\n");
    if (!Thread)
        return;
    for (i = 0; i < 50; i++)
    {
        Status = Control(IOCTL_CONSOLE_RESET_SCREEN, &Enable, sizeof(Enable), NULL, 0, NULL);
        if (Status != STATUS_SUCCESS)
            break;
        Control(IOCTL_CONSOLE_SET_MODE, &RawMode, sizeof(RawMode), NULL, 0, NULL);
        Sleep(1);
    }
    ok(i == 50, "Reset %lu: 0x%lx\n", i, Status);
    StopWriter = TRUE;
    WaitForSingleObject(Thread, 10000);
    CloseHandle(Thread);
    ok(!Failures, "%lu of %lu writes failed\n", Failures, Writes);
    trace("%lu writes during %lu resets\n", Writes, i);
}

/* An impersonation token of a standard user, made from the test's own; NULL if the test runs as SYSTEM */
static
HANDLE
MakeStandardToken(void)
{
    BYTE Admins[SECURITY_MAX_SID_SIZE], UserBuffer[256];
    PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
    HANDLE Self, Restricted = NULL, Token = NULL;
    SID_AND_ATTRIBUTES Disable;
    DWORD Size;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Self))
        return NULL;
    if (GetTokenInformation(Self, TokenUser, UserBuffer, sizeof(UserBuffer), &Size) &&
        !IsWellKnownSid(User->User.Sid, WinLocalSystemSid))
    {
        Size = sizeof(Admins);
        CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Admins, &Size);
        Disable.Sid = Admins;
        Disable.Attributes = 0;
        if (CreateRestrictedToken(Self, DISABLE_MAX_PRIVILEGE, 1, &Disable, 0, NULL, 0, NULL, &Restricted))
        {
            DuplicateTokenEx(Restricted, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL, SecurityImpersonation,
                             TokenImpersonation, &Token);
            CloseHandle(Restricted);
        }
    }
    CloseHandle(Self);
    return Token;
}

static
void
TestStandardUser(void)
{
    static const ACCESS_MASK Accesses[] =
    {
        GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, GENERIC_READ, GENERIC_WRITE, GENERIC_EXECUTE,
        FILE_READ_ATTRIBUTES, READ_CONTROL, SYNCHRONIZE
    };
    NTSTATUS Statuses[RTL_NUMBER_OF(Accesses)];
    HANDLE Token, Handle;
    ULONG i;
    BOOL Ret;

    Token = MakeStandardToken();
    if (!Token)
    {
        skip("No standard user token (error %lu, or the test runs as SYSTEM)\n", GetLastError());
        return;
    }
    Ret = ImpersonateLoggedOnUser(Token);
    ok(Ret, "ImpersonateLoggedOnUser failed: %lu\n", GetLastError());
    if (Ret)
    {
        for (i = 0; i < RTL_NUMBER_OF(Accesses); i++)
        {
            Statuses[i] = OpenScreen(Accesses[i], &Handle);
            if (NT_SUCCESS(Statuses[i]))
                NtClose(Handle);
        }
        RevertToSelf();
        for (i = 0; i < RTL_NUMBER_OF(Accesses); i++)
            ok(Statuses[i] == STATUS_ACCESS_DENIED, "Access 0x%lx: 0x%lx\n", Accesses[i], Statuses[i]);
    }
    CloseHandle(Token);
}

START_TEST(BlueScreen)
{
    CONSOLE_SCREEN_BUFFER_INFO Info;
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);
    ULONG Enable;
    NTSTATUS Status;

    Status = OpenScreen(FILE_READ_DATA | FILE_WRITE_DATA, &Screen);
    if (!NT_SUCCESS(Status))
    {
        skip("The text screen is not there, or in use: 0x%lx\n", Status);
        return;
    }

    /* The device is exclusive: nobody else may hold it while a standard user tries */
    NtClose(Screen);
    TestStandardUser();
    Status = OpenScreen(FILE_READ_DATA | FILE_WRITE_DATA, &Screen);
    ok(Status == STATUS_SUCCESS, "Second open: 0x%lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;

    TestQueries();

    if (Argc > 2 && !strcmp(Argv[2], "screen"))
    {
        Enable = TRUE;
        Status = Control(IOCTL_CONSOLE_RESET_SCREEN, &Enable, sizeof(Enable), NULL, 0, NULL);
        ok(Status == STATUS_SUCCESS, "Switch the screen on: 0x%lx\n", Status);
        if (NT_SUCCESS(Status))
        {
            Control(IOCTL_CONSOLE_GET_SCREEN_BUFFER_INFO, NULL, 0, &Info, sizeof(Info), NULL);
            Columns = Info.dwSize.X;
            Rows = Info.dwSize.Y;
            Cells = Columns * Rows;
            trace("%lu columns, %lu rows\n", Columns, Rows);
            ok(Cells * 2 <= 0x8000, "The screen is larger than the text window\n");
            TestRawWrite();
            TestRequests();
            TestResetWhileWriting();
            Enable = FALSE;
            Status = Control(IOCTL_CONSOLE_RESET_SCREEN, &Enable, sizeof(Enable), NULL, 0, NULL);
            ok(Status == STATUS_SUCCESS, "Switch the screen off: 0x%lx\n", Status);
        }
    }
    NtClose(Screen);
}
