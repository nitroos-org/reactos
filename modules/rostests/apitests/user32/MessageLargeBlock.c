/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WM_GETTEXT and WM_SETTEXT with a buffer of up to 2 MB, sent to a window of another thread of the
 *              process: the window procedure is called with the whole buffer and what it writes comes back
 *
 * A buffer over 16 KB does not fit on the stack of the receiving thread: win32k hands the window procedure a block
 * of the process. A 32-bit program on a 64-bit system gets it like a 64-bit one.
 */

#include "precomp.h"

#define LB_CLASS  L"MsgLargeBlock"
#define LB_REPLY  0x2a5a

static const SIZE_T g_Sizes[] = { 100, 8192, 8200, 100000, 1000000 };

/* written by the receiving thread while the sender waits */
static volatile LONG g_Calls;
static volatile WPARAM g_SeenWParam;
static volatile SIZE_T g_SeenChars;     /* WM_SETTEXT: the length of the text that arrived */
static volatile BOOL g_SeenPattern;     /* WM_SETTEXT: every character as the sender wrote it */

static WCHAR Pattern(SIZE_T i)
{
    return (WCHAR)(L'A' + (i % 26));
}

/* A 32-bit process of a 32-bit system, a buffer of Size characters that is 16 KB (see the rows) */
static BOOL OnStack16K(SIZE_T Size)
{
    BOOL Wow64 = FALSE;

    if (sizeof(void *) != 4 || (IsWow64Process(GetCurrentProcess(), &Wow64) && Wow64))
        return FALSE;
    return Size * sizeof(WCHAR) == 16384;
}

static LRESULT CALLBACK LbWndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_GETTEXT:
        {
            /* fills the whole buffer: wParam - 1 characters and the terminator */
            PWCHAR Text = (PWCHAR)lParam;
            SIZE_T i;

            g_Calls++;
            g_SeenWParam = wParam;
            if (!Text || !wParam)
                return 0;
            for (i = 0; i < wParam - 1; i++)
                Text[i] = Pattern(i);
            Text[wParam - 1] = 0;
            return wParam - 1;
        }
        case WM_SETTEXT:
        {
            PCWSTR Text = (PCWSTR)lParam;
            SIZE_T i;

            g_Calls++;
            g_SeenWParam = wParam;
            g_SeenChars = Text ? wcslen(Text) : 0;
            g_SeenPattern = TRUE;
            for (i = 0; i < g_SeenChars; i++)
            {
                if (Text[i] != Pattern(i))
                {
                    g_SeenPattern = FALSE;
                    break;
                }
            }
            return LB_REPLY;
        }
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static DWORD WINAPI LbThread(LPVOID Param)
{
    HWND *Window = Param;
    MSG Msg;

    *Window = CreateWindowExW(0, LB_CLASS, L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL,
                              GetModuleHandleW(NULL), NULL);
    if (!*Window)
        return 1;
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
    return 0;
}

START_TEST(MessageLargeBlock)
{
    WNDCLASSW wc = { 0 };
    volatile HWND Window = NULL;
    HANDLE Thread;
    PWCHAR Buffer;
    SIZE_T Max = g_Sizes[ARRAYSIZE(g_Sizes) - 1], i, k;

    wc.lpfnWndProc = LbWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = LB_CLASS;
    RegisterClassW(&wc);

    Buffer = VirtualAlloc(NULL, (Max + 1) * sizeof(WCHAR), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(Buffer != NULL, "VirtualAlloc failed with %lu\n", GetLastError());
    if (!Buffer)
        return;

    Thread = CreateThread(NULL, 0, LbThread, (LPVOID)&Window, 0, NULL);
    ok(Thread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (!Thread)
        return;
    while (!Window && WaitForSingleObject(Thread, 10) == WAIT_TIMEOUT)
        ;
    ok(Window != NULL, "the window of the other thread was not created\n");
    if (!Window)
        return;

    for (i = 0; i < ARRAYSIZE(g_Sizes); i++)
    {
        SIZE_T Size = g_Sizes[i];
        DWORD_PTR Result = 0;
        LRESULT Ret;

        /* WM_GETTEXT for Size characters: the procedure writes all of them */
        memset(Buffer, 0xcc, Size * sizeof(WCHAR));
        g_Calls = 0;
        g_SeenWParam = 0;
        Ret = SendMessageTimeoutW(Window, WM_GETTEXT, Size, (LPARAM)Buffer, SMTO_NORMAL, 10000, &Result);
        ok(Ret != 0, "WM_GETTEXT %Iu: SendMessageTimeout failed with %lu\n", Size, GetLastError());
        for (k = 0; k < Size - 1 && Buffer[k] == Pattern(k); k++)
            ;
        /* A 32-bit system: 16 KB copied onto the receiver's stack right after a small message does not reach the
           window procedure (with sizes growing step by step it does) */
        todo_ros_if(OnStack16K(Size))
        {
            ok(g_Calls == 1 && g_SeenWParam == Size, "WM_GETTEXT %Iu: the window procedure was called %ld times "
               "(wParam %Iu)\n", Size, g_Calls, g_SeenWParam);
            ok(Result == Size - 1, "WM_GETTEXT %Iu: the result is %Iu\n", Size, Result);
            ok(k == Size - 1 && Buffer[Size - 1] == 0, "WM_GETTEXT %Iu: the text came back up to character %Iu "
               "(0x%x)\n", Size, k, Buffer[k]);
        }

        /* WM_SETTEXT of Size - 1 characters */
        for (k = 0; k < Size - 1; k++)
            Buffer[k] = Pattern(k);
        Buffer[Size - 1] = 0;
        g_Calls = 0;
        g_SeenChars = 0;
        g_SeenPattern = FALSE;
        Result = 0;
        Ret = SendMessageTimeoutW(Window, WM_SETTEXT, 0, (LPARAM)Buffer, SMTO_NORMAL, 10000, &Result);
        ok(Ret != 0, "WM_SETTEXT %Iu: SendMessageTimeout failed with %lu\n", Size, GetLastError());
        todo_ros_if(OnStack16K(Size))
        {
            ok(g_Calls == 1, "WM_SETTEXT %Iu: the window procedure was called %ld times\n", Size, g_Calls);
            ok(Result == LB_REPLY, "WM_SETTEXT %Iu: the result is 0x%Ix\n", Size, Result);
            ok(g_SeenChars == Size - 1 && g_SeenPattern, "WM_SETTEXT %Iu: %Iu characters arrived (as sent: %d)\n",
               Size, g_SeenChars, g_SeenPattern);
        }
    }

    PostMessageW(Window, WM_QUIT, 0, 0);
    ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "the other thread did not end\n");
    CloseHandle(Thread);
    VirtualFree(Buffer, 0, MEM_RELEASE);
}
