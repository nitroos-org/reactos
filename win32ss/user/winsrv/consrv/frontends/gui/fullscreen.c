/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/frontends/gui/fullscreen.c
 * PURPOSE:         GUI Terminal Full-screen Mode
 * PROGRAMMERS:     Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *******************************************************************/

#include <consrv.h>

#define NDEBUG
#include <debug.h>

#include "guiterm.h"

/* FUNCTIONS ******************************************************************/

/*
 * A console that goes full screen keeps the display mode: its window covers the screen, and the screen
 * buffer and the window follow the size of the screen (see SwitchFullScreen).
 */
BOOL
EnterFullScreen(PGUI_CONSOLE_DATA GuiData)
{
    return TRUE;
}

VOID
LeaveFullScreen(PGUI_CONSOLE_DATA GuiData)
{
}

/*
 * The console window is as big as its text grid, which does not cover the screen to the last pixel. A black
 * window behind the console covers the rest, and the console window is centred on it (see ResizeConWnd).
 */
#define GUI_BACKDROP_CLASS  L"ConsoleFullScreenBackdrop"

static VOID
ShowBackdrop(PGUI_CONSOLE_DATA GuiData)
{
    static BOOL ClassRegistered = FALSE;

    if (!ClassRegistered)
    {
        WNDCLASSEXW WndClass;

        RtlZeroMemory(&WndClass, sizeof(WndClass));
        WndClass.cbSize = sizeof(WndClass);
        WndClass.lpszClassName = GUI_BACKDROP_CLASS;
        WndClass.lpfnWndProc = DefWindowProcW;
        WndClass.hInstance = ConSrvDllInstance;
        WndClass.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        ClassRegistered = (RegisterClassExW(&WndClass) != 0);
    }

    if (GuiData->hBackdrop)
        DestroyWindow(GuiData->hBackdrop);
    /* Not owned by the console window: an owned window stays above its owner */
    GuiData->hBackdrop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                         GUI_BACKDROP_CLASS, NULL,
                                         WS_POPUP,
                                         0, 0,
                                         GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                                         NULL, NULL, ConSrvDllInstance, NULL);
    if (GuiData->hBackdrop)
        ShowWindow(GuiData->hBackdrop, SW_SHOWNA);
}

static VOID
HideBackdrop(PGUI_CONSOLE_DATA GuiData)
{
    if (GuiData->hBackdrop)
    {
        DestroyWindow(GuiData->hBackdrop);
        GuiData->hBackdrop = NULL;
    }
}


/*
 * The text screen buffer takes the width of the window that covers the screen when that is wider than
 * the buffer (the buffer is never made narrower; Windows 10 re-wraps the text into a narrower buffer, here nothing is re-wrapped), and
 * keeps its height. The window is as large as the screen allows. A program is told with one
 * WINDOW_BUFFER_SIZE_EVENT and finds the window and the buffer the same width. What each buffer was is
 * kept in the buffer itself: a program that switches buffers in full screen has them all restored.
 * The console is locked.
 */
VOID
FullScreenFit(PGUI_CONSOLE_DATA GuiData, PCONSOLE_SCREEN_BUFFER Buff)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    UINT WidthUnit, HeightUnit;
    COORD View, NewSize;
    BOOLEAN Resized = FALSE;

    if (!Buff || GetType(Buff) != TEXTMODE_BUFFER || Buff->FullScreenFitted)
        return;

    Buff->FullScreenSavedSize = Buff->ScreenBufferSize;
    Buff->FullScreenSavedView = Buff->ViewSize;

    GetScreenBufferSizeUnits(Buff, GuiData, &WidthUnit, &HeightUnit);
    /* The window has a vertical scroll bar when the buffer has more rows than the window */
    View.X = (SHORT)((GetSystemMetrics(SM_CXSCREEN) - GetSystemMetrics(SM_CXVSCROLL)) / (int)WidthUnit);
    View.Y = (SHORT)(GetSystemMetrics(SM_CYSCREEN) / (int)HeightUnit);
    if (View.X < 1) View.X = 1;
    if (View.Y < 1) View.Y = 1;

    NewSize.X = max(View.X, Buff->ScreenBufferSize.X);
    /* ... and a horizontal one when the buffer is wider than the screen */
    if (NewSize.X > View.X)
        View.Y = (SHORT)max(1, (GetSystemMetrics(SM_CYSCREEN) - GetSystemMetrics(SM_CYHSCROLL)) / (int)HeightUnit);
    NewSize.Y = max(View.Y, Buff->ScreenBufferSize.Y);

    if (NewSize.X != Buff->ScreenBufferSize.X || NewSize.Y != Buff->ScreenBufferSize.Y)
    {
        /* Not narrower than the buffer, so the view fits in it already */
        if (NT_SUCCESS(ConioResizeBuffer((PCONSOLE)Console, (PTEXTMODE_SCREEN_BUFFER)Buff, NewSize)))
            Resized = TRUE;
    }
    View.X = min(View.X, Buff->ScreenBufferSize.X);
    View.Y = min(View.Y, Buff->ScreenBufferSize.Y);
    Buff->ViewSize = View;
    Buff->ViewOrigin.X = 0;
    if (Buff->ViewOrigin.Y > Buff->ScreenBufferSize.Y - View.Y)
        Buff->ViewOrigin.Y = Buff->ScreenBufferSize.Y - View.Y;
    if (Buff->CursorPosition.Y >= Buff->ViewOrigin.Y + View.Y)
        Buff->ViewOrigin.Y = Buff->CursorPosition.Y - View.Y + 1;

    /* The window changed even where the buffer did not */
    if (!Resized)
        ConioNotifyBufferSize((PCONSOLE)Console, (PTEXTMODE_SCREEN_BUFFER)Buff);

    Buff->FullScreenFitted = TRUE;
}

/*
 * One buffer as it was before the switch to full screen. A size the program asked for in full screen is
 * dropped: the saved size comes back (as on Windows 10). The console is locked.
 */
static VOID
FullScreenRestoreBuffer(PGUI_CONSOLE_DATA GuiData, PCONSOLE_SCREEN_BUFFER Buff)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    COORD Target = Buff->FullScreenSavedSize;
    COORD View = Buff->FullScreenSavedView;
    BOOLEAN Resized = FALSE;

    Buff->FullScreenFitted = FALSE;

    if (Target.X <= 0 || Target.Y <= 0)
        return;
    /* The saved view is at least one cell and inside the saved buffer */
    View.X = max(min(View.X, Target.X), 1);
    View.Y = max(min(View.Y, Target.Y), 1);
    Buff->ViewSize = View;
    if (Target.X != Buff->ScreenBufferSize.X || Target.Y != Buff->ScreenBufferSize.Y)
    {
        if (NT_SUCCESS(ConioResizeBuffer((PCONSOLE)Console, (PTEXTMODE_SCREEN_BUFFER)Buff, Target)))
            Resized = TRUE;
    }
    Buff->ViewSize.X = min(View.X, Buff->ScreenBufferSize.X);
    Buff->ViewSize.Y = min(View.Y, Buff->ScreenBufferSize.Y);
    if (Buff->ViewOrigin.X > Buff->ScreenBufferSize.X - Buff->ViewSize.X)
        Buff->ViewOrigin.X = Buff->ScreenBufferSize.X - Buff->ViewSize.X;
    if (Buff->ViewOrigin.Y > Buff->ScreenBufferSize.Y - Buff->ViewSize.Y)
        Buff->ViewOrigin.Y = Buff->ScreenBufferSize.Y - Buff->ViewSize.Y;
    if (Buff->CursorPosition.Y >= Buff->ViewOrigin.Y + Buff->ViewSize.Y)
        Buff->ViewOrigin.Y = Buff->CursorPosition.Y - Buff->ViewSize.Y + 1;
    if (!Resized)
        ConioNotifyBufferSize((PCONSOLE)Console, (PTEXTMODE_SCREEN_BUFFER)Buff);
}

/* Every buffer that was fitted, the active one or not. The console is locked. */
static VOID
FullScreenRestore(PGUI_CONSOLE_DATA GuiData)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    PLIST_ENTRY Entry;

    for (Entry = Console->BufferList.Flink; Entry != &Console->BufferList; Entry = Entry->Flink)
    {
        PCONSOLE_SCREEN_BUFFER Buff = CONTAINING_RECORD(Entry, CONSOLE_SCREEN_BUFFER, ListEntry);
        if (GetType(Buff) == TEXTMODE_BUFFER && Buff->FullScreenFitted)
            FullScreenRestoreBuffer(GuiData, Buff);
    }
}

// static VOID
// GuiConsoleResize(PGUI_CONSOLE_DATA GuiData, WPARAM wParam, LPARAM lParam);

VOID
SwitchFullScreen(PGUI_CONSOLE_DATA GuiData, BOOL FullScreen)
{
    PCONSRV_CONSOLE Console = GuiData->Console;

    /*
     * See:
     * http://stackoverflow.com/questions/2382464/win32-full-screen-and-hiding-taskbar
     * http://stackoverflow.com/questions/3549148/fullscreen-management-with-winapi
     * https://devblogs.microsoft.com/oldnewthing/20100412-00/?p=14353
     * https://devblogs.microsoft.com/oldnewthing/20050505-04/?p=35703
     * http://stackoverflow.com/questions/1400654/how-do-i-put-my-opengl-app-into-fullscreen-mode
     * https://web.archive.org/web/20180210071518/http://nehe.gamedev.net/tutorial/creating_an_opengl_window_win32/13001/
     * https://web.archive.org/web/20121001015230/http://www.reocities.com/pcgpe/dibs.html
     */

    /* If we are already in the given state, just bail out */
    if (FullScreen == GuiData->GuiInfo.FullScreen) return;

    /* Save the current window state if we are not already full-screen */
    if (!GuiData->GuiInfo.FullScreen)
    {
        GuiData->IsWndMax = IsZoomed(GuiData->hWindow);
        if (GuiData->IsWndMax)
            SendMessageW(GuiData->hWindow, WM_SYSCOMMAND, SC_RESTORE, 0);

        /* Save its old position and size and show state */
        GuiData->WndPl.length = sizeof(WINDOWPLACEMENT);
        GetWindowPlacement(GuiData->hWindow, &GuiData->WndPl);

        /* Save the old window styles */
        GuiData->WndStyle   = GetWindowLongPtr(GuiData->hWindow, GWL_STYLE  );
        GuiData->WndStyleEx = GetWindowLongPtr(GuiData->hWindow, GWL_EXSTYLE);
    }

    if (FullScreen)
    {
        SendMessageW(GuiData->hWindow, WM_SYSCOMMAND, SC_MINIMIZE, 0);

        /* Switch to full screen */
        if (EnterFullScreen(GuiData))
        {
            /* Save the new state (the largest window is the screen once the console is full screen) */
            GuiData->GuiInfo.FullScreen = TRUE;
            GuiData->LastWindowChars = 0;

            GuiData->ActiveBuffer->OldViewSize = GuiData->ActiveBuffer->ViewSize;
            // GuiData->ActiveBuffer->OldScreenBufferSize = GuiData->ActiveBuffer->ScreenBufferSize;

            /* The buffer and the window follow the screen; a program may still ask for another buffer size */
            FullScreenFit(GuiData, GuiData->ActiveBuffer);

            /* Cover what the console window does not (created before the window goes topmost, so below it) */
            ShowBackdrop(GuiData);

            /* Change the window styles */
            SetWindowLongPtr(GuiData->hWindow, GWL_STYLE,
                             WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
            SetWindowLongPtr(GuiData->hWindow, GWL_EXSTYLE,
                             WS_EX_APPWINDOW);
            // SetWindowPos(GuiData->hWindow, NULL, 0, 0, 0, 0,
                         // SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                         // SWP_FRAMECHANGED | SWP_SHOWWINDOW);

            /* Reposition the window to the upper-left corner */
            SetWindowPos(GuiData->hWindow, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOSIZE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);

            /* Make it the foreground window */
            SetForegroundWindow(GuiData->hWindow);

            /* Resize it */
            // // GuiConsoleResizeWindow(GuiData);
            // GuiConsoleResize(GuiData, SIZE_RESTORED, MAKELPARAM(640, 480));

            PostMessageW(GuiData->hWindow, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
            // SendMessageW(GuiData->hWindow, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
        }

        PostMessageW(GuiData->hWindow, WM_SYSCOMMAND,
                     GuiData->GuiInfo.FullScreen || GuiData->IsWndMax
                        ? SC_MAXIMIZE : SC_RESTORE,
                     0);
        // ShowWindowAsync(GuiData->hWindow, SW_RESTORE);
    }
    else
    {
        SendMessageW(GuiData->hWindow, WM_SYSCOMMAND, SC_MINIMIZE, 0);

        /* Restore windowing mode */
        HideBackdrop(GuiData);
        LeaveFullScreen(GuiData);

        /* Save the new state */
        GuiData->GuiInfo.FullScreen = FALSE;
        GuiData->LastWindowChars = 0;
        Console->FixedSize = FALSE;

        /*
         * Restore the saved dimensions of the screen buffer
         * and of its view (the console is not fixed any more).
         */
        FullScreenRestore(GuiData);

        /* Restore the window styles */
        SetWindowLongPtr(GuiData->hWindow, GWL_STYLE,
                         GuiData->WndStyle);
        SetWindowLongPtr(GuiData->hWindow, GWL_EXSTYLE,
                         GuiData->WndStyleEx);
        SetWindowPos(GuiData->hWindow, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                     SWP_FRAMECHANGED /*| SWP_SHOWWINDOW*/);


        /* Restore the window to its original position */
        SetWindowPlacement(GuiData->hWindow, &GuiData->WndPl);

        PostMessageW(GuiData->hWindow, WM_SYSCOMMAND,
                     GuiData->IsWndMax ? SC_MAXIMIZE : SC_RESTORE,
                     0);
        // ShowWindowAsync(GuiData->hWindow, SW_RESTORE);

        /* Make it the foreground window */
        SetForegroundWindow(GuiData->hWindow);

        /* Resize it */
        // GuiConsoleResizeWindow(GuiData);

        // PostMessageW(GuiData->hWindow, WM_SYSCOMMAND, SC_RESTORE, 0);
        // // ShowWindowAsync(GuiData->hWindow, SW_RESTORE);
    }
}

/* SetConsoleDisplayMode, run by the window thread (GUI_WORK_DISPLAY_MODE) */
VOID
GuiConsoleSetFullScreen(PGUI_CONSOLE_DATA GuiData, BOOL FullScreen)
{
    PCONSRV_CONSOLE Console = GuiData->Console;

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) return;

    SwitchFullScreen(GuiData, FullScreen);

    LeaveCriticalSection(&Console->Lock);
}

VOID
GuiConsoleSwitchFullScreen(PGUI_CONSOLE_DATA GuiData)
{
    PCONSRV_CONSOLE Console = GuiData->Console;
    BOOL FullScreen;

    if (!ConDrvValidateConsoleUnsafe((PCONSOLE)Console, CONSOLE_RUNNING, TRUE)) return;

    /* Switch to full-screen or to windowed mode */
    FullScreen = !GuiData->GuiInfo.FullScreen;
    DPRINT("GuiConsoleSwitchFullScreen - Switch to %s ...\n",
            (FullScreen ? "full-screen" : "windowed mode"));

    SwitchFullScreen(GuiData, FullScreen);

    LeaveCriticalSection(&Console->Lock);
}

/* EOF */
