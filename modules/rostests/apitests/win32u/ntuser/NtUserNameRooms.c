/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Names that come from the atom table of win32k, asked for with every kind of room:
 *              the class name of a window (NtUserGetClassName) and the module name of a cursor
 *              (NtUserGetIconInfo). The name is cut to the room in whole characters and ends with a
 *              null character; the buffer is left alone behind what the call gives.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "../win32nt.h"

#define FILL 0xA5

static const WCHAR ClassNameText[] = L"OddRoomClassNameTest"; /* 20 characters */
#define NAME_CHARS (_countof(ClassNameText) - 1)

/* TRUE when every byte of Buffer from First on, up to Size, is still the fill byte */
static BOOL
LeftAsFilled(const BYTE *Buffer, ULONG First, ULONG Size)
{
    ULONG i;

    for (i = First; i < Size; i++)
    {
        if (Buffer[i] != FILL)
            return FALSE;
    }
    return TRUE;
}

static void
Test_ClassName(HWND hwnd)
{
    WCHAR Buffer[64];
    BYTE *Bytes = (BYTE *)Buffer;
    UNICODE_STRING Name;
    ULONG Room, Chars, Given;
    INT Ret;

    for (Room = 0; Room <= 2 * NAME_CHARS + 6; Room++)
    {
        memset(Buffer, FILL, sizeof(Buffer));
        Name.Buffer = Buffer;
        Name.Length = 0;
        Name.MaximumLength = (USHORT)Room;

        Ret = NtUserGetClassName(hwnd, FALSE, &Name);

        if (Room < 2 * sizeof(WCHAR))
        {
            /* No room for a character and the end of the name */
            ok(Ret == 0, "Room %lu: returned %d\n", Room, Ret);
            ok(LeftAsFilled(Bytes, 0, sizeof(Buffer)), "Room %lu: the buffer was written\n", Room);
            continue;
        }

        /* As many characters as fit in front of the null character */
        Chars = min(Room / sizeof(WCHAR) - 1, NAME_CHARS);
        ok(Ret == (INT)Chars, "Room %lu: returned %d, expected %lu\n", Room, Ret, Chars);
        if (Ret != (INT)Chars)
            continue;

        ok(memcmp(Buffer, ClassNameText, Chars * sizeof(WCHAR)) == 0, "Room %lu: not the start of the name\n", Room);
        ok(Buffer[Chars] == 0, "Room %lu: no null character after %lu characters\n", Room, Chars);

        /* Behind the null character nothing is given. With an odd room that is too small there is one
           more byte of room: it is 0 or it is left as it was */
        Given = (Chars + 1) * sizeof(WCHAR);
        if (Given < Room && Chars < NAME_CHARS)
        {
            ok(Bytes[Given] == 0 || Bytes[Given] == FILL, "Room %lu: byte %lu is neither 0 nor as it was\n", Room, Given);
            Given++;
        }
        ok(LeftAsFilled(Bytes, Given, sizeof(Buffer)), "Room %lu: the buffer was written behind byte %lu\n", Room, Given);
    }
}

static void
Test_ModuleName(HWND hwnd)
{
    static const ULONG Extra[] = { 0, 1, 2, 3, 9, 600 };
    WCHAR Buffer[512], Reference[512], ClassName[64];
    BYTE *Bytes = (BYTE *)Buffer;
    UNICODE_STRING Name;
    HCURSOR hCursor;
    ULONG Needed, Room, i;
    PVOID Pages;
    BOOL Ret;

    hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    ok(hCursor != NULL, "LoadCursor failed (%lu)\n", GetLastError());
    if (hCursor == NULL)
        return;

    /* Without room the call says how much is needed */
    Name.Buffer = Buffer;
    Name.Length = 0;
    Name.MaximumLength = 0;
    Ret = NtUserGetIconInfo(hCursor, NULL, &Name, NULL, NULL, FALSE);
    if (!Ret || Name.MaximumLength < 2 * sizeof(WCHAR) || Name.MaximumLength > sizeof(Reference) / 2)
    {
        skip("The arrow cursor has no module name (%d, %u)\n", Ret, Name.MaximumLength);
        return;
    }
    Needed = Name.MaximumLength;
    ok(Name.Length == 0, "Length %u\n", Name.Length);
    ok((Needed & 1) == 0, "%lu bytes needed\n", Needed);

    /* The name itself, with all the room it needs */
    memset(Reference, 0, sizeof(Reference));
    Name.Buffer = Reference;
    Name.Length = 0;
    Name.MaximumLength = (USHORT)Needed;
    Ret = NtUserGetIconInfo(hCursor, NULL, &Name, NULL, NULL, FALSE);
    ok(Ret == TRUE, "NtUserGetIconInfo failed (%lu)\n", GetLastError());
    ok(Name.Length == Needed - sizeof(WCHAR), "Length %u, %lu bytes needed\n", Name.Length, Needed);
    if (!Ret || Name.Length != Needed - sizeof(WCHAR))
        return;
    ok(Reference[Name.Length / sizeof(WCHAR)] == 0, "No null character at the end\n");
    ok(wcslen(Reference) == Name.Length / sizeof(WCHAR), "The name has %lu characters, Length %u\n",
       (ULONG)wcslen(Reference), Name.Length);
    trace("Module name of the arrow cursor: %S\n", Reference);

    /* More room than needed, odd and even: the same name, nothing behind it */
    for (i = 0; i < _countof(Extra); i++)
    {
        Room = Needed + Extra[i];
        memset(Buffer, FILL, sizeof(Buffer));
        Name.Buffer = Buffer;
        Name.Length = 0;
        Name.MaximumLength = (USHORT)Room;
        Ret = NtUserGetIconInfo(hCursor, NULL, &Name, NULL, NULL, FALSE);
        ok(Ret == TRUE, "Room %lu: NtUserGetIconInfo failed (%lu)\n", Room, GetLastError());
        ok(Name.Length == Needed - sizeof(WCHAR), "Room %lu: Length %u\n", Room, Name.Length);
        ok(Name.MaximumLength == Room, "Room %lu: MaximumLength %u\n", Room, Name.MaximumLength);
        ok(memcmp(Buffer, Reference, Needed) == 0, "Room %lu: not the name\n", Room);
        ok(LeftAsFilled(Bytes, Needed, sizeof(Buffer)), "Room %lu: the buffer was written behind the name\n", Room);
    }

    /* Less room than needed: nothing is written, the call says what is needed */
    for (Room = 1; Room < Needed; Room += (Room < 6 ? 1 : Needed - 7))
    {
        memset(Buffer, FILL, sizeof(Buffer));
        Name.Buffer = Buffer;
        Name.Length = 0x55;
        Name.MaximumLength = (USHORT)Room;
        Ret = NtUserGetIconInfo(hCursor, NULL, &Name, NULL, NULL, FALSE);
        ok(Ret == TRUE, "Room %lu: NtUserGetIconInfo failed (%lu)\n", Room, GetLastError());
        ok(Name.Length == 0, "Room %lu: Length %u\n", Room, Name.Length);
        ok(Name.MaximumLength == Needed, "Room %lu: MaximumLength %u, %lu needed\n", Room, Name.MaximumLength, Needed);
        ok(LeftAsFilled(Bytes, 0, sizeof(Buffer)), "Room %lu: the buffer was written\n", Room);
    }

    /* Room that ends in memory which cannot be written: the call fails, and names can be asked for
       afterwards as before */
    Pages = VirtualAlloc(NULL, 2 * 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(Pages != NULL, "VirtualAlloc failed (%lu)\n", GetLastError());
    if (Pages != NULL)
    {
        DWORD Old;

        ok(VirtualProtect((PBYTE)Pages + 0x1000, 0x1000, PAGE_NOACCESS, &Old), "VirtualProtect failed (%lu)\n", GetLastError());
        Name.Buffer = (PWSTR)((PBYTE)Pages + 0x1000 - sizeof(WCHAR));
        Name.Length = 0;
        Name.MaximumLength = (USHORT)Needed;
        Ret = NtUserGetIconInfo(hCursor, NULL, &Name, NULL, NULL, FALSE);
        ok(Ret == FALSE, "NtUserGetIconInfo wrote a name into memory that cannot be written\n");
        VirtualFree(Pages, 0, MEM_RELEASE);
    }

    Name.Buffer = Buffer;
    Name.Length = 0;
    Name.MaximumLength = (USHORT)Needed;
    ok(NtUserGetIconInfo(hCursor, NULL, &Name, NULL, NULL, FALSE) == TRUE, "NtUserGetIconInfo failed (%lu)\n", GetLastError());
    ok(memcmp(Buffer, Reference, Needed) == 0, "Not the name\n");
    ok(GetClassNameW(hwnd, ClassName, _countof(ClassName)) == NAME_CHARS, "GetClassName failed (%lu)\n", GetLastError());
}

START_TEST(NtUserNameRooms)
{
    WNDCLASSW Class = { 0 };
    HWND hwnd;

    Class.lpfnWndProc = DefWindowProcW;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = ClassNameText;
    ok(RegisterClassW(&Class) != 0, "RegisterClass failed (%lu)\n", GetLastError());

    hwnd = CreateWindowExW(0, ClassNameText, NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL, Class.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowEx failed (%lu)\n", GetLastError());
    if (hwnd != NULL)
    {
        Test_ClassName(hwnd);
        Test_ModuleName(hwnd);
        DestroyWindow(hwnd);
    }
    UnregisterClassW(ClassNameText, Class.hInstance);
}
